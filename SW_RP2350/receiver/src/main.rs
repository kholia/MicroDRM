#![no_std]
#![no_main]

extern crate alloc;

mod am;
mod audio_queue;
mod boot;
mod capture_cursor;
mod capture_ring;
mod cat;
mod cat_line;
#[cfg(feature = "audio")]
mod codec_audio;
mod demod;
mod drm_runtime;
mod memory;
mod serial_id;
mod usb_audio;
mod usb_memcpy;

#[path = "../../mw_capture.rs"]
mod capture;
#[path = "../../cpu_load.rs"]
mod cpu_load;
#[path = "../../mw_ddc.rs"]
mod mw_ddc;
#[cfg(feature = "split-sbr")]
#[path = "../../qmf_worker.rs"]
mod qmf_worker;
#[path = "../../usb_clocks.rs"]
mod usb_clocks;
#[path = "../../usb_debug.rs"]
mod usb_debug;

use audio_queue::{AudioQueue, MAX_PACKET_BYTES};
use core::{
    cell::RefCell,
    mem::MaybeUninit,
    sync::atomic::{AtomicBool, AtomicU32, Ordering},
};
use defmt_rtt as _;
use embassy_executor::Spawner;
use embassy_futures::{
    join::{join, join4},
    select::{Either, select},
};
use embassy_rp::{
    adc, bind_interrupts,
    gpio::Pull,
    interrupt::{self, InterruptExt},
    peripherals::USB,
    usb,
};
use embassy_sync::{
    blocking_mutex::{Mutex, raw::CriticalSectionRawMutex},
    channel::Channel,
    signal::Signal,
};
use embassy_time::{Duration, Timer, with_timeout};
use embassy_usb::{
    Builder, Config,
    class::cdc_acm::{CdcAcmClass, State},
    driver::Endpoint,
};
use static_cell::{ConstStaticCell, StaticCell};

const BOOT_HZ: u32 = 792_000;
const ADC_ON_GPIO46: bool = matches!(env!("MW_USB_BOARD").as_bytes(), b"Core2350B2");
const AM_RATE: u32 = 24_000;
const CLOCK_HZ: u32 = match env!("MW_CLOCK_MHZ").as_bytes() {
    b"150" => 150_000_000,
    b"240" => 240_000_000,
    b"288" => 288_000_000,
    b"336" => 336_000_000,
    b"384" => 384_000_000,
    _ => panic!("Unsupported MW_CLOCK_MHZ"),
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum CaptureError {
    Capture,
    Profile,
}

#[derive(Clone, Copy, PartialEq, Eq)]
#[repr(u32)]
enum DecoderKind {
    DrmHf = 1,
    DrmA = 2,
}

impl DecoderKind {
    fn from_command(command: u32) -> Option<Self> {
        match command & DECODER_MASK {
            1 => Some(Self::DrmHf),
            2 => Some(Self::DrmA),
            _ => None,
        }
    }

    fn rate(self) -> u32 {
        match self {
            Self::DrmHf => drm_runtime::HF_CAPTURE_RATE,
            Self::DrmA => drm_runtime::HF_WIDE_CAPTURE_RATE,
        }
    }
}

const DECODER_MASK: u32 = 0xff;
static DECODER_COMMAND: AtomicU32 = AtomicU32::new(0);
static USB_EPOCH: AtomicU32 = AtomicU32::new(0);
static CAT_EPOCH: AtomicU32 = AtomicU32::new(0);
static READY: AtomicBool = AtomicBool::new(false);
static ACTIVE: AtomicBool = AtomicBool::new(false);
static HAS_PSRAM: AtomicBool = AtomicBool::new(false);
static IQ_BLOCKS: AtomicU32 = AtomicU32::new(0);
static IQ_FAULTS: AtomicU32 = AtomicU32::new(0);
static IQ_BACKLOG_MAX: AtomicU32 = AtomicU32::new(0);
static DECODER_DROPPED: AtomicU32 = AtomicU32::new(0);
static AUDIO: Mutex<CriticalSectionRawMutex, RefCell<AudioQueue>> =
    Mutex::new(RefCell::new(AudioQueue::new()));
static AUDIO_CHANGED: Signal<CriticalSectionRawMutex, ()> = Signal::new();
static CAT_SESSION_ENDED: Signal<CriticalSectionRawMutex, ()> = Signal::new();
static USB_BOOT: Signal<CriticalSectionRawMutex, ()> = Signal::new();
static TUNING: Channel<CriticalSectionRawMutex, Tune, 1> = Channel::new();
static TUNED: Signal<CriticalSectionRawMutex, Result<(), CaptureError>> = Signal::new();
static REALTIME: embassy_executor::InterruptExecutor = embassy_executor::InterruptExecutor::new();
static USB_EXECUTOR: embassy_executor::InterruptExecutor =
    embassy_executor::InterruptExecutor::new();
static CORE1_STACK: ConstStaticCell<embassy_rp::multicore::Stack<49152>> =
    ConstStaticCell::new(embassy_rp::multicore::Stack::new());

unsafe extern "C" {
    static __decoder_workspace_start: u8;
    static __decoder_workspace_end: u8;
    static mut __mw_codec_psram_start: u8;
    static __mw_codec_psram_end: u8;
    static __mw_codec_psram_limit: u8;
}

#[unsafe(link_section = ".start_block")]
#[used]
static IMAGE_DEF: embassy_rp::block::ImageDef = embassy_rp::block::ImageDef::secure_exe();

bind_interrupts!(struct Irqs {
    USBCTRL_IRQ => usb::InterruptHandler<USB>;
    SWI_IRQ_0 => CaptureInterrupt;
    SWI_IRQ_1 => UsbInterrupt;
    SIO_IRQ_BELL => WorkerDoorbell;
});

struct CaptureInterrupt;
impl interrupt::typelevel::Handler<interrupt::typelevel::SWI_IRQ_0> for CaptureInterrupt {
    unsafe fn on_interrupt() {
        // SAFETY: REALTIME.start() enables this IRQ after initializing its executor.
        unsafe { REALTIME.on_interrupt() };
    }
}

struct UsbInterrupt;
impl interrupt::typelevel::Handler<interrupt::typelevel::SWI_IRQ_1> for UsbInterrupt {
    unsafe fn on_interrupt() {
        // SAFETY: USB_EXECUTOR.start() enables this IRQ after initializing its executor.
        unsafe { USB_EXECUTOR.on_interrupt() };
    }
}

struct WorkerDoorbell;
impl interrupt::typelevel::Handler<interrupt::typelevel::SIO_IRQ_BELL> for WorkerDoorbell {
    unsafe fn on_interrupt() {
        let flags = embassy_rp::pac::SIO.doorbell_in_clr();
        if flags.read().doorbell_in_clr() & cpu_load::WORKER_DOORBELL != 0 {
            flags.write(|w| w.set_doorbell_in_clr(cpu_load::WORKER_DOORBELL));
            cpu_load::sample_worker();
        }
    }
}

#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    usb_debug::panic(info)
}

fn drm_capture() -> Option<DecoderKind> {
    DecoderKind::from_command(DECODER_COMMAND.load(Ordering::Acquire))
}

fn advance_generation(kind: Option<DecoderKind>) {
    let previous = DECODER_COMMAND.load(Ordering::Relaxed);
    let generation = (previous & !DECODER_MASK).wrapping_add(DECODER_MASK + 1);
    DECODER_COMMAND.store(
        generation | kind.map_or(0, |kind| kind as u32),
        Ordering::Release,
    );
    cortex_m::asm::sev();
}

fn decoder_core() -> ! {
    cpu_load::start_worker();
    embassy_rp::pac::SIO
        .doorbell_in_clr()
        .write(|w| w.set_doorbell_in_clr(cpu_load::WORKER_DOORBELL));
    unsafe { interrupt::SIO_IRQ_BELL.enable() };
    let mut handled = 0;
    loop {
        let command = DECODER_COMMAND.load(Ordering::Acquire);
        if command == handled || DecoderKind::from_command(command).is_none() {
            cpu_load::worker_wait();
            continue;
        }
        handled = command;
        let start = (&raw const __decoder_workspace_start)
            .cast_mut()
            .cast::<MaybeUninit<u64>>();
        let end = drm_runtime::workspace_end();
        // SAFETY: Core 1 exclusively borrows the linker workspace until this
        // generation ends. The permanent audio heap starts at end.
        let workspace = unsafe { core::slice::from_raw_parts_mut(start, (end - start.addr()) / 8) };
        drm_runtime::run(command, workspace);
    }
}

#[derive(Clone, Copy)]
struct Tune {
    hz: u32,
    drm: Option<DecoderKind>,
}

impl Tune {
    const BOOT: Self = Self {
        hz: BOOT_HZ,
        drm: None,
    };
}

#[embassy_executor::task]
async fn capture_task(mut adc: capture::Capture) {
    let mut current = Tune::BOOT;
    let mut am = am::Am::new();
    let mut wide = drm_runtime::HfInput::new();
    let mut pending = false;
    loop {
        let command = if !READY.load(Ordering::Acquire) {
            Some(TUNING.receive().await)
        } else if pending {
            TUNING.try_receive().ok()
        } else {
            let period = if current.drm.is_some() { 1000 } else { 100 };
            match select(TUNING.receive(), Timer::after_micros(period)).await {
                Either::First(tune) => Some(tune),
                Either::Second(()) => None,
            }
        };
        if let Some(tune) = command {
            READY.store(false, Ordering::Release);
            advance_generation(None);
            AUDIO.lock(|queue| queue.borrow_mut().clear());
            AUDIO_CHANGED.signal(());
            pending = false;
            let rate = tune.drm.map_or(AM_RATE, DecoderKind::rate);
            let offset = if tune.drm == Some(DecoderKind::DrmA) {
                demod::WIDE_OFFSET_HZ
            } else {
                0
            };
            let result = adc
                .stop()
                .and_then(|()| adc.configure(tune.hz, rate, offset))
                .and_then(|()| adc.start_with_limit(rate + rate / 4));
            if result.is_ok() {
                current = tune;
                am = am::Am::new();
                wide = drm_runtime::HfInput::new();
                advance_generation(tune.drm);
                READY.store(true, Ordering::Release);
            }
            TUNED.signal(result);
            continue;
        }
        let result = if let Some(mode) = current.drm {
            drm_runtime::capture_iq::<1>(
                &mut adc,
                DECODER_COMMAND.load(Ordering::Acquire),
                true,
                (mode == DecoderKind::DrmA).then_some(&mut wide),
            )
        } else {
            let mut iq = [(0, 0); 64];
            adc.read_samples(&mut iq).map(|index| {
                index.map(|_| {
                    let mut pcm = [0; 32];
                    for (dst, sample) in pcm
                        .iter_mut()
                        .zip(iq.into_iter().filter_map(|(i, q)| am.sample(i, q)))
                    {
                        *dst = sample;
                    }
                    if ACTIVE.load(Ordering::Acquire) {
                        AUDIO.lock(|queue| queue.borrow_mut().push(&pcm));
                    }
                    true
                })
            })
        };
        match result {
            Ok(Some(accepted)) => {
                pending = true;
                IQ_BLOCKS.fetch_add(1, Ordering::Relaxed);
                if accepted {
                    if current.drm.is_some() {
                        cortex_m::asm::sev();
                    }
                } else {
                    DECODER_DROPPED.fetch_add(1, Ordering::Relaxed);
                }
            }
            Ok(None) => pending = false,
            Err(_) => {
                IQ_FAULTS.fetch_add(1, Ordering::Relaxed);
                READY.store(false, Ordering::Release);
                advance_generation(None);
                let _ = adc.stop();
            }
        }
    }
}

async fn tune(request: Tune) -> Result<(), CaptureError> {
    TUNING.send(request).await;
    TUNED.wait().await
}

fn end_cat_session() {
    CAT_EPOCH.fetch_add(1, Ordering::AcqRel);
    CAT_SESSION_ENDED.signal(());
}

fn request_usb_boot() {
    USB_BOOT.signal(());
}

#[embassy_executor::task]
async fn usb_boot_task() {
    USB_BOOT.wait().await;
    Timer::after_millis(150).await;
    embassy_rp::rom_data::reset_to_usb_boot(0, 0);
}

fn audio_active(active: bool) {
    ACTIVE.store(active, Ordering::Release);
    AUDIO.lock(|queue| queue.borrow_mut().clear());
    AUDIO_CHANGED.signal(());
}

#[embassy_executor::main]
async fn main(spawner: Spawner) {
    usb_debug::save_boot_reason();
    let recovery = boot::begin(cfg!(feature = "usb-recovery"));
    embassy_rp::install_core0_stack_guard().expect("core 0 stack guard");
    let mut config = embassy_rp::config::Config::default();
    config.clocks = usb_clocks::system_clock(if recovery { 150_000_000 } else { CLOCK_HZ });
    config.clocks.adc_clk = Some(embassy_rp::clocks::AdcClkConfig {
        src: embassy_rp::clocks::AdcClkSrc::PllUsb,
        div: 1,
        phase: 0,
    });
    let p = embassy_rp::init(config);
    cpu_load::start_core0();
    interrupt::SWI_IRQ_1.set_priority(interrupt::Priority::P2);
    let usb = USB_EXECUTOR.start(interrupt::SWI_IRQ_1);
    spawner.spawn(usb_boot_task().unwrap());
    if recovery {
        usb.spawn(usb_task(p.USB, usb_serial(), false).unwrap());
        return;
    }

    boot::stage(boot::Stage::Memory);
    let (_, psram, _, diagnostic) = memory::memory_sizes();
    // The shared-bus PSRAM check already read the flash JEDEC ID. Keep XIP
    // running here instead of entering flash direct mode a second time.
    let jedec = diagnostic[0] & 0x00ff_ffff;
    boot::FLASH_JEDEC_ID.store(jedec, Ordering::Relaxed);
    let psram = psram.filter(|&bytes| bytes >= drm_runtime::MIN_PSRAM_BYTES);
    boot::stage(boot::Stage::FlashTiming);
    usb_clocks::qualify_flash_clock(psram.is_some(), jedec);
    boot::stage(boot::Stage::Allocator);
    if let Some(bytes) = psram {
        let (reserved, tables) = if cfg!(feature = "ffmpeg") {
            let start = &raw mut __mw_codec_psram_start;
            let length = (&raw const __mw_codec_psram_end).addr() - start.addr();
            // SAFETY: The PSRAM probe validated the region and no allocator owns it.
            unsafe { core::ptr::write_bytes(start, 0, length) };
            let reserved = (&raw const __mw_codec_psram_limit).addr() - start.addr();
            (reserved, length)
        } else {
            (0, 0)
        };
        let base = memory::psram_mapped_base(
            bytes,
            matches!(jedec, 0x852018 | 0xef4018 | 0xef7018 | memory::XMC_FLASH_ID),
        );
        drm_runtime::init(base, bytes as usize, reserved, tables);
        HAS_PSRAM.store(true, Ordering::Release);
        if let Some(queue) = AudioQueue::with_audio_reserve() {
            AUDIO.lock(|audio| *audio.borrow_mut() = queue);
        }
    }
    boot::stage(boot::Stage::Worker);
    let stack = CORE1_STACK.take();
    usb_debug::set_worker_stack(stack);
    embassy_rp::multicore::spawn_core1(p.CORE1, stack, decoder_core);
    #[cfg(feature = "audio")]
    if psram.is_some() {
        spawner.spawn(drm_runtime::audio_task().unwrap());
    }
    interrupt::SWI_IRQ_0.set_priority(interrupt::Priority::P3);
    let realtime = REALTIME.start(interrupt::SWI_IRQ_0);
    let adc_pin = if ADC_ON_GPIO46 {
        adc::Channel::new_pin(p.PIN_46, Pull::None)
    } else {
        adc::Channel::new_pin(p.PIN_42, Pull::None)
    };
    realtime.spawn(capture_task(capture::Capture::new(p.ADC, adc_pin, p.DMA_CH0)).unwrap());
    boot::stage(boot::Stage::Usb);
    usb.spawn(usb_task(p.USB, usb_serial(), true).unwrap());
}

fn usb_serial() -> Option<&'static str> {
    let mut chip = [0u32; 4];
    // SAFETY: four writable words are available for SYS_INFO_CHIP_INFO.
    let count = unsafe { embassy_rp::rom_data::get_sys_info(chip.as_mut_ptr(), chip.len(), 1) };
    static SERIAL: StaticCell<[u8; 16]> = StaticCell::new();
    (count == 4 && chip[0] & 1 != 0).then(|| {
        let serial = SERIAL.init(serial_id::serial_from_chip_id(chip[2], chip[3]));
        core::str::from_utf8(serial).unwrap()
    })
}

type UsbDriver<'d> = usb::Driver<'d, USB>;

#[embassy_executor::task]
async fn usb_task(
    peripheral: embassy_rp::Peri<'static, USB>,
    serial: Option<&'static str>,
    radio: bool,
) {
    let driver = usb::Driver::new(peripheral, Irqs);
    let mut config = Config::new(0xc0de, if radio { 0x091a } else { 0x091b });
    config.device_class = 0xef;
    config.device_sub_class = 2;
    config.device_protocol = 1;
    config.manufacturer = Some("MicroDRM");
    config.product = Some(if radio {
        concat!(env!("MW_USB_BOARD"), " DRM Audio CAT")
    } else {
        concat!(env!("MW_USB_BOARD"), " DRM USB Recovery")
    });
    config.serial_number = serial;
    config.max_power = 100;
    let (mut cfg, mut bos, mut msos, mut control) = ([0; 512], [0; 256], [0; 256], [0; 64]);
    let mut audio_control = usb_audio::Control::new();
    let mut cat_state = State::new();
    let mut debug_state = State::new();
    let mut line;
    let mut builder = Builder::new(driver, config, &mut cfg, &mut bos, &mut msos, &mut control);
    let (audio, cat_interface) = if radio {
        let (endpoint, streaming) = usb_audio::microphone(&mut builder, &mut audio_control);
        (Some(endpoint), streaming.checked_add(1).unwrap())
    } else {
        (None, 0)
    };
    line = cat_line::CatLineObserver::new(cat_interface);
    builder.handler(&mut line);
    let cat = CdcAcmClass::new(&mut builder, &mut cat_state, 64);
    let debug = CdcAcmClass::new(&mut builder, &mut debug_state, 64);
    let mut device = builder.build();
    join4(
        join(device.run(), boot::confirm_usb_started()),
        async {
            if let Some(audio) = audio {
                usb_capture(audio).await;
            }
        },
        cat_task(cat, radio),
        usb_debug::run(debug),
    )
    .await;
}

async fn usb_capture(mut endpoint: usb::Endpoint<'_, USB, usb::In>) {
    use usb_audio::{AM_CAPTURE_RATIO, CAPTURE_BYTES, CAPTURE_FRAMES};
    let mut previous = 0i32;
    loop {
        endpoint.wait_enabled().await;
        if !ACTIVE.load(Ordering::Acquire) {
            previous = 0;
            Timer::after_millis(1).await;
            continue;
        }
        let mut packet = [0; CAPTURE_BYTES];
        let bytes = if READY.load(Ordering::Acquire) && drm_capture().is_none() {
            let mut raw = [0; MAX_PACKET_BYTES];
            let bytes = AUDIO.lock(|q| q.borrow_mut().packet_for_capture(&mut raw, true));
            for (input, frames) in raw[..bytes]
                .chunks_exact(2)
                .zip(packet.chunks_exact_mut(2 * AM_CAPTURE_RATIO))
            {
                let current = i32::from(i16::from_le_bytes([input[0], input[1]]));
                let ratio = AM_CAPTURE_RATIO as i32;
                for (step, dst) in (1..=ratio).zip(frames.chunks_exact_mut(2)) {
                    let sample = previous + (current - previous) * step / ratio;
                    dst.copy_from_slice(&(sample as i16).to_le_bytes());
                }
                previous = current;
            }
            bytes * AM_CAPTURE_RATIO
        } else {
            previous = 0;
            #[cfg(feature = "audio")]
            if READY.load(Ordering::Acquire) && drm_capture().is_some() {
                let bytes = drm_runtime::usb_packet(&mut packet);
                let _ = select(
                    AUDIO_CHANGED.wait(),
                    embassy_usb::driver::EndpointIn::write(&mut endpoint, &packet[..bytes]),
                )
                .await;
                continue;
            }
            CAPTURE_FRAMES * 2
        };
        let _ = select(
            AUDIO_CHANGED.wait(),
            embassy_usb::driver::EndpointIn::write(&mut endpoint, &packet[..bytes]),
        )
        .await;
    }
}

async fn cat_reply(command: cat::Command, current: &mut Tune, radio: bool) -> cat::Reply {
    use cat::{Command, reply};

    let request = match command {
        Command::Analog => Some(Tune {
            drm: None,
            ..*current
        }),
        Command::SetDrm { wide, hz } => Some(Tune {
            hz,
            drm: Some(if wide {
                DecoderKind::DrmA
            } else {
                DecoderKind::DrmHf
            }),
        }),
        Command::SetFrequency(hz) => Some(Tune { hz, ..*current }),
        _ => None,
    };
    if let Some(request) = request {
        if !radio {
            return reply(format_args!("ERR USB recovery"));
        }
        if request.drm.is_some() && !HAS_PSRAM.load(Ordering::Acquire) {
            return reply(format_args!("ERR PSRAM"));
        }
        if !(mw_ddc::MIN_HZ..=mw_ddc::MAX_HZ).contains(&request.hz) {
            return reply(format_args!("ERR frequency"));
        }
        if tune(request).await.is_err() {
            return reply(format_args!("ERR capture"));
        }
        *current = request;
        return reply(format_args!("OK"));
    }
    match command {
        Command::Frequency => reply(format_args!("FREQ {}", current.hz)),
        // Hamlib's backend supports AM, USB, LSB and FM in MODE. DRM state
        // is reported separately via the DRM extension.
        Command::Mode => reply(format_args!("MODE AM")),
        Command::Ptt => reply(format_args!("PTT OFF")),
        Command::Receive => reply(format_args!("OK")),
        Command::Version => reply(format_args!(
            "VERSION MicroDRM {}",
            env!("CARGO_PKG_VERSION")
        )),
        Command::Drm => {
            let Some(mode) = current.drm else {
                return reply(format_args!("DRM OFF"));
            };
            let profile = if mode == DecoderKind::DrmA { 'A' } else { 'B' };
            let status = drm_runtime::status(DECODER_COMMAND.load(Ordering::Acquire));
            let locked = status.locked && status.counts[0] != 0 && status.counts[1] != 0;
            let name = if locked { status.label.as_str() } else { "" };
            reply(format_args!(
                "DRM {profile} {} {} {name}",
                current.hz,
                u8::from(locked)
            ))
        }
        Command::Stats => {
            let [_, _, _, fac, sdc, msc] = drm_runtime::usb_rx_stats();
            let blocks = IQ_BLOCKS.load(Ordering::Relaxed);
            let faults = IQ_FAULTS.load(Ordering::Relaxed);
            let drops = DECODER_DROPPED.load(Ordering::Relaxed);
            reply(format_args!(
                "STATS {blocks:x} {faults:x} {drops:x} {fac:x} {sdc:x} {msc:x}"
            ))
        }
        Command::Adc => {
            let [rate, conversions, fifo, dma, ring, stalls] = capture::diagnostics();
            reply(format_args!(
                "ADC {rate:x} {conversions:x} {fifo:x} {dma:x} {ring:x} {stalls:x}"
            ))
        }
        Command::Analog | Command::SetDrm { .. } | Command::SetFrequency(_) => unreachable!(),
    }
}

async fn cat_task<'d>(mut cdc: CdcAcmClass<'d, UsbDriver<'d>>, radio: bool) {
    let mut current = Tune::BOOT;
    if radio {
        let _ = tune(current).await;
    }
    let mut packet = [0u8; 64];
    loop {
        // Retry capture independently of whether a host has opened CAT.
        if radio && !READY.load(Ordering::Acquire) {
            let _ = tune(current).await;
        }
        if with_timeout(Duration::from_secs(1), cdc.wait_connection())
            .await
            .is_err()
        {
            continue;
        }
        let generation = CAT_EPOCH.load(Ordering::Acquire);
        let mut parser = cat::Parser::default();
        'connected: loop {
            CAT_SESSION_ENDED.reset();
            if generation != CAT_EPOCH.load(Ordering::Acquire) {
                break;
            }
            let read = with_timeout(Duration::from_secs(1), cdc.read_packet(&mut packet));
            let count = match select(CAT_SESSION_ENDED.wait(), read).await {
                Either::Second(Ok(Ok(count))) => count,
                Either::First(()) | Either::Second(Ok(Err(_))) => break,
                Either::Second(Err(_)) => {
                    parser.clear();
                    if radio && !READY.load(Ordering::Acquire) {
                        let _ = tune(current).await;
                    }
                    continue;
                }
            };
            for &byte in &packet[..count] {
                let Some(command) = parser.push(byte) else {
                    continue;
                };
                let reply = match command {
                    Some(command) => cat_reply(command, &mut current, radio).await,
                    None => cat::reply(format_args!("ERR unsupported")),
                };
                if generation != CAT_EPOCH.load(Ordering::Acquire) {
                    break 'connected;
                }
                let write = with_timeout(
                    Duration::from_millis(100),
                    cdc.write_packet(reply.as_bytes()),
                );
                if !matches!(
                    select(CAT_SESSION_ENDED.wait(), write).await,
                    Either::Second(Ok(Ok(())))
                ) {
                    break 'connected;
                }
            }
        }
    }
}
