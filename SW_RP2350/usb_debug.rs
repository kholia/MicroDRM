//! A second CDC port for live diagnostics and the last fault record.
use core::{
    fmt::Write,
    mem::size_of,
    sync::atomic::{AtomicBool, AtomicU32, AtomicUsize, Ordering},
};
use cortex_m_rt::ExceptionFrame;
use embassy_rp::{pac, peripherals::USB, usb};
use embassy_time::{Duration, Instant, Timer, with_timeout};
use embassy_usb::class::cdc_acm::CdcAcmClass;
use heapless::String;

const CRASH_MAGIC: u32 = 0x4d44_0000;
const LEGACY_CRASH_MAGIC: u32 = 0x4452_4d00;
const HARD_FAULT: u32 = 1;
const PANIC: u32 = 2;
const PACKET_BYTES: usize = 64;
static CRASHING: AtomicBool = AtomicBool::new(false);
static CORE1_STACK_TOP: AtomicUsize = AtomicUsize::new(0);
static CORE1_STACK_BOTTOM: AtomicUsize = AtomicUsize::new(0);
static TIMER_BACKSTEPS: AtomicU32 = AtomicU32::new(0);
static LARGEST_BACKSTEP_US: AtomicU32 = AtomicU32::new(0);
static BOOT_CHIP_RESET: AtomicU32 = AtomicU32::new(0);
static BOOT_WATCHDOG: AtomicU32 = AtomicU32::new(0);
#[cfg(feature = "audio")]
static XHE_STEP: AtomicU32 = AtomicU32::new(0);
#[cfg(feature = "audio")]
static CODEC_STAGE: AtomicU32 = AtomicU32::new(0);

#[cfg(feature = "audio")]
#[derive(Clone, Copy)]
#[repr(u32)]
pub enum CodecStage {
    Idle = 0,
    Opening,
    Ready,
    Decoding,
    OpenFailed,
    BufferFailed,
}

#[cfg(feature = "audio")]
pub fn set_codec_stage(stage: CodecStage) {
    XHE_STEP.store(0, Ordering::Relaxed);
    CODEC_STAGE.store(stage as u32, Ordering::Relaxed);
}

#[cfg(feature = "audio")]
#[unsafe(no_mangle)]
extern "C" fn mw_xhe_debug_step(step: u32) {
    XHE_STEP.store(step, Ordering::Relaxed);
}

fn codec_stage() -> (u32, u32) {
    #[cfg(feature = "audio")]
    return (
        CODEC_STAGE.load(Ordering::Relaxed),
        XHE_STEP.load(Ordering::Relaxed),
    );
    #[cfg(not(feature = "audio"))]
    (0, 0)
}

fn codec_stage_name(stage: u32, step: u32) -> &'static str {
    match (stage, step) {
        (1, 6) => "opening/config",
        (1, 7) => "opening/alloc",
        (1, 8) => "opening/ffmpeg",
        (1, 9) => "opening/fdk",
        (1, _) => "opening",
        (2, _) => "ready",
        (3, 1) => "decoding/packet",
        (3, 2) => "decoding/send",
        (3, 3) => "decoding/receive",
        (3, 4) => "decoding/pcm",
        (3, 5) => "decoding/fdk",
        (3, _) => "decoding",
        (4, _) => "open-failed",
        (5, _) => "buffer-failed",
        _ => "idle",
    }
}

pub fn save_boot_reason() {
    BOOT_CHIP_RESET.store(pac::POWMAN.chip_reset().read().0, Ordering::Relaxed);
    BOOT_WATCHDOG.store(pac::WATCHDOG.reason().read().0, Ordering::Relaxed);
}

unsafe extern "C" {
    static _stack_start: u8;
    static _stack_end: u8;
    static __stext: u8;
    static __etext: u8;
    static __sdata: u8;
    static __edata: u8;
}

pub fn set_worker_stack<const SIZE: usize>(stack: &embassy_rp::multicore::Stack<SIZE>) {
    let bottom = stack.mem.as_ptr().addr();
    CORE1_STACK_BOTTOM.store(bottom, Ordering::Relaxed);
    CORE1_STACK_TOP.store(bottom + SIZE, Ordering::Release);
}

#[cfg(feature = "audio")]
pub fn elapsed_us(start: Instant) -> u64 {
    let now = Instant::now();
    if let Some(elapsed) = now.checked_duration_since(start) {
        return elapsed.as_micros();
    }
    // A profiling sample must never stop reception. Retain the size of the
    // reversal to distinguish a near miss from a corrupt timestamp.
    let backstep = start.saturating_duration_since(now).as_micros();
    LARGEST_BACKSTEP_US.fetch_max(backstep.min(u64::from(u32::MAX)) as u32, Ordering::Relaxed);
    TIMER_BACKSTEPS.fetch_add(1, Ordering::Relaxed);
    0
}

fn stack_candidates(sp: usize, core: u32) -> [u32; 4] {
    let (bottom, top) = if core == 0 {
        (
            (&raw const _stack_end).addr(),
            (&raw const _stack_start).addr(),
        )
    } else {
        let top = CORE1_STACK_TOP.load(Ordering::Acquire);
        (CORE1_STACK_BOTTOM.load(Ordering::Relaxed), top)
    };
    let mut found = [0; 4];
    if !(bottom..top).contains(&sp) || sp % 4 != 0 {
        return found;
    }
    let text = (&raw const __stext).addr()..(&raw const __etext).addr();
    let ram_code = (&raw const __sdata).addr()..(&raw const __edata).addr();
    let mut count = 0;
    for address in (sp..top.min(sp + 4096)).step_by(4) {
        // Stack slots can contain arbitrary bits, including uninitialized
        // padding. Inspect them as machine words without a Rust memory read.
        let word: u32;
        unsafe {
            core::arch::asm!("ldr {word}, [{address}]", word = out(reg) word,
                             address = in(reg) address, options(readonly, nostack, preserves_flags));
        }
        let pc = (word & !1) as usize;
        if word & 1 != 0 && (text.contains(&pc) || ram_code.contains(&pc)) && !found.contains(&word)
        {
            found[count] = word;
            count += 1;
            if count == found.len() {
                break;
            }
        }
    }
    found
}

fn record_and_reboot(kind: u32, detail: [u32; 3], sp: usize) -> ! {
    cortex_m::interrupt::disable();
    if CRASHING
        .compare_exchange(false, true, Ordering::AcqRel, Ordering::Relaxed)
        .is_ok()
    {
        let core = pac::SIO.cpuid().read();
        let scratch = pac::POWMAN;
        scratch.scratch(0).write_value(0);
        for (index, word) in detail
            .into_iter()
            .chain(stack_candidates(sp, core))
            .enumerate()
        {
            scratch.scratch(index + 1).write_value(word);
        }
        // Publish the header last. POWMAN scratch survives a watchdog reset
        // and leaves the ROM's watchdog boot-vector scratch registers free.
        let (stage, step) = codec_stage();
        scratch
            .scratch(0)
            .write_value(CRASH_MAGIC | (stage & 15) << 12 | (step & 15) << 8 | core << 4 | kind);
        cortex_m::asm::dsb();
        // Use the RP2350 Pico SDK's reset mask, which includes both cores.
        pac::PSM
            .wdsel()
            .write_value(pac::psm::regs::Wdsel(0x01ff_fff3));
        pac::WATCHDOG.scratch4().write_value(0);
        pac::WATCHDOG.ctrl().write(|w| w.set_trigger(true));
    }
    loop {
        cortex_m::asm::wfi();
    }
}

#[cortex_m_rt::exception]
unsafe fn HardFault(frame: &ExceptionFrame) -> ! {
    let cfsr = unsafe { (*cortex_m::peripheral::SCB::PTR).cfsr.read() };
    record_and_reboot(
        HARD_FAULT,
        [frame.pc(), frame.lr(), cfsr],
        core::ptr::from_ref(frame).addr() + size_of::<ExceptionFrame>(),
    );
}

pub fn panic(info: &core::panic::PanicInfo<'_>) -> ! {
    let (line, column, file_id) = info.location().map_or((0, 0, 0), |loc| {
        let id = loc.file().bytes().fold(0x811c_9dc5u32, |id, byte| {
            (id ^ u32::from(byte)).wrapping_mul(0x0100_0193)
        });
        (loc.line(), loc.column(), id)
    });
    record_and_reboot(
        PANIC,
        [line, column, file_id],
        cortex_m::register::msp::read() as usize,
    );
}

fn crash_record() -> Option<[u32; 8]> {
    let scratch = pac::POWMAN;
    let record = core::array::from_fn(|i| scratch.scratch(i).read());
    (record[0] & !0xffff == CRASH_MAGIC || record[0] & !0xff == LEGACY_CRASH_MAGIC)
        .then_some(record)
}

type DebugSerial<'a> = CdcAcmClass<'a, usb::Driver<'a, USB>>;

async fn send(serial: &mut DebugSerial<'_>, text: &str) {
    for packet in text.as_bytes().chunks(PACKET_BYTES) {
        if !matches!(
            with_timeout(Duration::from_millis(100), serial.write_packet(packet)).await,
            Ok(Ok(()))
        ) {
            return;
        }
    }
    if text.len().is_multiple_of(PACKET_BYTES) {
        let _ = with_timeout(Duration::from_millis(100), serial.write_packet(&[])).await;
    }
}

async fn print_crash(serial: &mut DebugSerial<'_>) {
    let Some([header, a, b, c, s0, s1, s2, s3]) = crash_record() else {
        return;
    };
    let core = (header >> 4) & 15;
    let mut line = String::<256>::new();
    match header & 15 {
        HARD_FAULT => {
            let _ = writeln!(
                line,
                "Last crash core={core} HardFault PC=0x{a:08x} LR=0x{b:08x} CFSR=0x{c:08x}\r"
            );
        }
        PANIC => {
            let _ = writeln!(
                line,
                "Last crash core={core} panic line={a} column={b} file-id={c:08x}\r"
            );
        }
        _ => return,
    }
    if header & !0xffff == CRASH_MAGIC {
        let stage = codec_stage_name((header >> 12) & 15, (header >> 8) & 15);
        let _ = writeln!(line, "Crash audio stage={stage}\r");
    }
    let _ = writeln!(
        line,
        "Stack return candidates 0x{s0:08x} 0x{s1:08x} 0x{s2:08x} 0x{s3:08x}\r"
    );
    send(serial, &line).await;
}

pub async fn run(mut serial: DebugSerial<'_>) {
    let mut open = false;
    let mut epoch = 0;
    let mut cpu_load = super::cpu_load::Sampler::default();
    loop {
        serial.wait_connection().await;
        if serial.dtr() {
            let connection = super::USB_EPOCH.load(Ordering::Relaxed);
            if !open || epoch != connection {
                cpu_load = super::cpu_load::Sampler::default();
                send(&mut serial, "MicroDRM USB diagnostics\r\n").await;
                let mut reset = String::<176>::new();
                let uptime = Instant::now().as_millis();
                let chip = BOOT_CHIP_RESET.load(Ordering::Relaxed);
                let watchdog = BOOT_WATCHDOG.load(Ordering::Relaxed);
                let (recovery, previous_stage) = super::boot::state();
                let _ = writeln!(
                    reset,
                    "Boot reset chip=0x{chip:08x} watchdog=0x{watchdog:08x} uptime-ms={uptime} usb-epoch={connection} recovery={} previous-stage={previous_stage}\r",
                    u8::from(recovery)
                );
                send(&mut serial, &reset).await;
                let mut clocks = String::<224>::new();
                let sys = embassy_rp::clocks::clk_sys_freq();
                let adc = embassy_rp::clocks::clk_adc_freq();
                let flash = pac::QMI.mem(0);
                let jedec = super::boot::FLASH_JEDEC_ID.load(Ordering::Relaxed);
                let command = flash.rcmd().read().prefix();
                let delay = flash.timing().read().rxdelay();
                let _ = writeln!(
                    clocks,
                    "Clocks sys={} MHz adc={} MHz psram-qmi={} kHz flash-qmi={} kHz core-mV={} requested={} MHz flash-id={jedec:06x} flash-cmd={command:02x} flash-rxdelay={delay}\r",
                    sys / 1_000_000,
                    adc / 1_000_000,
                    super::usb_clocks::qmi_khz(1),
                    super::usb_clocks::qmi_khz(0),
                    super::usb_clocks::core_millivolts(),
                    option_env!("MW_CLOCK_MHZ").unwrap_or("288"),
                );
                send(&mut serial, &clocks).await;
                print_crash(&mut serial).await;
                epoch = connection;
            }
            let mut line = String::<384>::new();
            let load = cpu_load.read().await;
            let _ = write!(line, "CPU work");
            for (core, load) in load.into_iter().enumerate() {
                match load {
                    Some(load) => {
                        let _ = write!(line, " core{core}={}.{}%", load / 10, load % 10);
                    }
                    None => {
                        let _ = write!(line, " core{core}=n/a");
                    }
                }
            }
            let _ = writeln!(line, "\r");
            if let Some(stats) = super::drm_runtime::usb_psram_stats() {
                let _ = writeln!(
                    line,
                    "PSRAM bytes used={} peak={} total={} heap-free={} reserved={} tables={}\r",
                    stats.used, stats.peak, stats.total, stats.free, stats.reserved, stats.tables,
                );
            } else {
                let _ = writeln!(line, "PSRAM unavailable\r");
            }
            send(&mut serial, &line).await;
            line.clear();
            let wanted = super::DECODER_COMMAND.load(Ordering::Relaxed);
            let [ready, queued, processed, fac, sdc, msc] = super::drm_runtime::usb_rx_stats();
            let [rate, conversions, fifo, dma, ring, stalls] = super::capture::diagnostics();
            let [ring_late, ring_full, ring_bad_pos] = super::capture::ring_diagnostics();
            #[cfg(feature = "audio")]
            let counters = super::drm_runtime::usb_audio_stats();
            #[cfg(feature = "audio")]
            let stage = {
                let (stage, step) = codec_stage();
                codec_stage_name(stage, step)
            };
            #[cfg(not(feature = "audio"))]
            let (stage, counters) = ("disabled", [0; 9]);
            let [
                decoded,
                errors,
                sent,
                pending,
                underruns,
                drops,
                decode_us,
                peak_us,
                preplay_errors,
            ] = counters;
            let active = u8::from(super::ACTIVE.load(Ordering::Relaxed));
            let ms = Instant::now().as_millis();
            let backsteps = TIMER_BACKSTEPS.load(Ordering::Relaxed);
            let largest = LARGEST_BACKSTEP_US.load(Ordering::Relaxed);
            let mode = super::drm_runtime::status(wanted)
                .mode
                .map_or('-', |mode| "ABCD".as_bytes()[mode as usize] as char);
            let _ = writeln!(
                line,
                "{ms}ms I/Q cmd={wanted:x} ready={ready:x} queued={queued} decoded-blocks={processed} adc={rate} fifo={fifo} dma={dma} ring={ring} adc-errors={conversions} stalls={stalls}\r"
            );
            let _ = writeln!(
                line,
                "DRM FAC={fac} SDC={sdc} MSC={msc} timer-backsteps={backsteps} max-backstep-us={largest} mode={mode}\r"
            );
            send(&mut serial, &line).await;
            line.clear();
            if ring != 0 {
                let _ = writeln!(
                    line,
                    "ADC ring late-polls={ring_late} full={ring_full} bad-position={ring_bad_pos}\r"
                );
                send(&mut serial, &line).await;
                line.clear();
            }
            let _ = write!(
                line,
                "Audio stage={stage} ok={decoded} errors={errors} preplay-errors={preplay_errors} PCM-queued={pending} USB-samples={sent} host-open={active} underruns={underruns} unit-drops={drops} decode-us={decode_us} peak-us={peak_us}"
            );
            #[cfg(feature = "audio")]
            {
                let divisor = super::drm_runtime::usb_synthesis_divisor();
                let _ = write!(
                    line,
                    " sbr-div={divisor} sbr-core-limit={}",
                    u8::from(divisor == 4)
                );
            }
            #[cfg(feature = "split-sbr")]
            {
                let (c0, c1, local_us, remote_us, claim_us) = super::qmf_worker::stats();
                let _ = write!(
                    line,
                    " qmf-c0={c0} qmf-c1={c1} qmf-c0-us={local_us} qmf-c1-us={remote_us} qmf-claim-us={claim_us}"
                );
            }
            let _ = writeln!(line, "\r");
            send(&mut serial, &line).await;
            open = true;
        } else {
            open = false;
        }
        Timer::after_millis(if open { 1000 } else { 100 }).await;
    }
}
