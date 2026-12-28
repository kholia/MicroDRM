#![no_std]
#![no_main]

mod memory;
#[path = "../../usb_clocks.rs"]
mod usb_clocks;
mod usb_memcpy;

use core::{fmt, fmt::Write};
use defmt_rtt as _;
use embassy_executor::Spawner;
use embassy_futures::{join::join, yield_now};
use embassy_rp::{bind_interrupts, pac, peripherals::USB, usb};
use embassy_usb::{
    Builder, Config,
    class::cdc_acm::{CdcAcmClass, State},
    driver::EndpointError,
};
use heapless::String;

type Serial<'a> = CdcAcmClass<'a, usb::Driver<'a, USB>>;
const PRODUCT: &str = concat!(env!("MW_USB_BOARD"), " PSRAM Diagnostic");
const CLOCK_HZ: u32 = match env!("MW_CLOCK_MHZ").as_bytes() {
    b"150" => 150_000_000,
    b"288" => 288_000_000,
    b"336" => 336_000_000,
    b"384" => 384_000_000,
    _ => panic!("invalid system clock"),
};
const BASE: usize = memory::PSRAM_BASE;
const CHUNK_WORDS: usize = 4096;
const BENCH_WORDS: usize = 256 * 1024;

#[unsafe(link_section = ".start_block")]
#[used]
static IMAGE_DEF: embassy_rp::block::ImageDef = embassy_rp::block::ImageDef::secure_exe();

bind_interrupts!(struct Irqs {
    USBCTRL_IRQ => usb::InterruptHandler<USB>;
});

#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    defmt::error!("panic {}", defmt::Display2Format(info));
    cortex_m::interrupt::disable();
    loop {
        cortex_m::asm::wfi();
    }
}

struct Probe {
    flash: u32,
    bytes: Option<u32>,
    id: u16,
    diagnostics: [u32; 6],
}

#[embassy_executor::main]
async fn main(_spawner: Spawner) {
    let mut config = embassy_rp::config::Config::default();
    config.clocks = usb_clocks::system_clock(CLOCK_HZ);
    let p = embassy_rp::init(config);
    let (flash, bytes, id, diagnostics) = memory::memory_sizes();
    usb_clocks::qualify_flash_clock(bytes.is_some(), diagnostics[0] & 0xff_ffff);
    let probe = Probe {
        flash,
        bytes,
        id,
        diagnostics,
    };

    let driver = usb::Driver::new(p.USB, Irqs);
    // Local prototype USB identity, shared with the receiver.
    let mut config = Config::new(0xc0de, 0x091a);
    config.manufacturer = Some("MicroDRM");
    config.product = Some(PRODUCT);
    config.device_class = 0xef;
    config.device_sub_class = 2;
    config.device_protocol = 1;
    let (mut descriptors, mut bos, mut msos, mut ep0) = ([0; 256], [0; 128], [0; 64], [0; 64]);
    let mut state = State::new();
    let mut builder = Builder::new(
        driver,
        config,
        &mut descriptors,
        &mut bos,
        &mut msos,
        &mut ep0,
    );
    let mut serial = CdcAcmClass::new(&mut builder, &mut state, 64);
    let mut device = builder.build();
    join(device.run(), console(&mut serial, probe)).await;
}

async fn line(serial: &mut Serial<'_>, args: fmt::Arguments<'_>) -> Result<(), EndpointError> {
    let mut text = String::<240>::new();
    text.write_fmt(args).unwrap();
    text.push_str("\r\n").unwrap();
    for packet in text.as_bytes().chunks(64) {
        serial.write_packet(packet).await?;
    }
    // End an exact multiple of the endpoint size so hosts flush their read.
    if text.len().is_multiple_of(64) {
        serial.write_packet(&[]).await?;
    }
    Ok(())
}

async fn info(serial: &mut Serial<'_>, probe: &Probe) -> Result<(), EndpointError> {
    line(
        serial,
        format_args!(
            "sys={} MHz requested={} MHz core-mV={} flash={} MiB flash-qmi={} kHz CS1=GP47 ID=0x{:04x}",
            embassy_rp::clocks::clk_sys_freq() / 1_000_000,
            CLOCK_HZ / 1_000_000,
            usb_clocks::core_millivolts(),
            probe.flash >> 20,
            usb_clocks::qmi_khz(0),
            probe.id
        ),
    )
    .await?;
    if let Some(bytes) = probe.bytes {
        let timing = pac::QMI.mem(1).timing().read();
        line(
            serial,
            format_args!(
                "PSRAM={} MiB uncached=0x{BASE:08x} QMI={} kHz div={} rxdelay={} min_deselect={}",
                bytes >> 20,
                usb_clocks::qmi_khz(1),
                timing.clkdiv(),
                timing.rxdelay(),
                timing.min_deselect()
            ),
        )
        .await?;
    } else {
        line(
            serial,
            format_args!("PSRAM unavailable or failed the boot probe"),
        )
        .await?;
    }
    let [jedec, status, read_command, first, last, flash_errors] = probe.diagnostics;
    line(serial, format_args!(
        "probe flash_id=0x{:06x} status=0x{status:04x} read_cmd=0x{read_command:08x} first=0x{first:08x} last=0x{last:08x} flash_errors={flash_errors}",
        jedec & 0xff_ffff
    )).await
}

async fn console(serial: &mut Serial<'_>, probe: Probe) {
    loop {
        serial.wait_connection().await;
        let _ = session(serial, &probe).await;
    }
}

async fn session(serial: &mut Serial<'_>, probe: &Probe) -> Result<(), EndpointError> {
    help(serial).await?;
    loop {
        let mut packet = [0; 64];
        let len = serial.read_packet(&mut packet).await?;
        for &command in &packet[..len] {
            match command.to_ascii_lowercase() {
                b'i' => info(serial, probe).await?,
                b't' | b'b' | b'a' => {
                    let Some(bytes) = probe.bytes else {
                        info(serial, probe).await?;
                        continue;
                    };
                    let words = bytes as usize / 4;
                    let command = command.to_ascii_lowercase();
                    if command != b'b' && !test(serial, words).await? {
                        continue;
                    }
                    if command != b't' {
                        benchmark(serial, words).await?;
                    }
                }
                b'?' => help(serial).await?,
                b'\r' | b'\n' | b' ' => {}
                _ => help(serial).await?,
            }
        }
    }
}

async fn help(serial: &mut Serial<'_>) -> Result<(), EndpointError> {
    line(
        serial,
        format_args!("{PRODUCT} | i=info t=test b=benchmark a=all ?=help"),
    )
    .await
}

#[derive(Clone, Copy)]
enum Pattern {
    Constant(u32),
    Address { invert: bool },
}

impl Pattern {
    #[inline(always)]
    fn word(self, index: usize) -> u32 {
        match self {
            Self::Constant(word) => word,
            Self::Address { invert } => {
                // Odd multiplier makes the value unique across the entire window.
                let word = (index as u32).wrapping_mul(0x9e37_79b9);
                if invert { !word } else { word }
            }
        }
    }
}

#[inline(always)]
fn read(index: usize) -> u32 {
    // All indices are bounded by the successfully probed PSRAM window.
    unsafe { ((BASE + 4 * index) as *const u32).read_volatile() }
}

#[inline(always)]
fn write(index: usize, value: u32) {
    unsafe { ((BASE + 4 * index) as *mut u32).write_volatile(value) }
}

#[derive(Default)]
struct Errors {
    count: u32,
    first: Option<(usize, u32, u32)>,
}

impl Errors {
    fn check(&mut self, index: usize, expected: u32, actual: u32) {
        if expected != actual {
            self.count += 1;
            self.first.get_or_insert((index, expected, actual));
        }
    }
}

async fn test(serial: &mut Serial<'_>, words: usize) -> Result<bool, EndpointError> {
    line(
        serial,
        format_args!(
            "Testing {} bytes. PSRAM contents will be overwritten.",
            words * 4
        ),
    )
    .await?;
    let mut errors = Errors::default();
    for index in [0, words - 1] {
        for bit in 0..32 {
            for word in [1u32 << bit, !(1u32 << bit)] {
                write(index, word);
                errors.check(index, word, read(index));
            }
        }
    }
    line(
        serial,
        format_args!("walking ones/zeros: {} errors", errors.count),
    )
    .await?;
    let patterns = [
        ("zeros", Pattern::Constant(0)),
        ("ones", Pattern::Constant(u32::MAX)),
        ("checkerboard", Pattern::Constant(0xaaaa_aaaa)),
        ("inverse checkerboard", Pattern::Constant(0x5555_5555)),
        ("address", Pattern::Address { invert: false }),
        ("inverse address", Pattern::Address { invert: true }),
    ];
    for (label, pattern) in patterns {
        let before = errors.count;
        for start in (0..words).step_by(CHUNK_WORDS) {
            let end = words.min(start + CHUNK_WORDS);
            fill(start, end, pattern);
            yield_now().await;
        }
        // Finish filling before reading back, so an aliased address cannot pass.
        for start in (0..words).step_by(CHUNK_WORDS).rev() {
            let end = words.min(start + CHUNK_WORDS);
            for index in (start..end).rev() {
                errors.check(index, pattern.word(index), read(index));
            }
            yield_now().await;
        }
        line(
            serial,
            format_args!("{label}: {} errors", errors.count - before),
        )
        .await?;
    }
    if let Some((index, expected, actual)) = errors.first {
        line(serial, format_args!(
            "FAIL {} mismatches. First byte offset 0x{:08x} expected=0x{expected:08x} got=0x{actual:08x}",
            errors.count, index * 4
        )).await?;
    } else {
        line(serial, format_args!("PASS full PSRAM test")).await?;
    }
    Ok(errors.count == 0)
}

#[inline(always)]
fn now_us() -> u32 {
    pac::TIMER0.timerawl().read()
}

// Benchmark kernels run in SRAM so flash instruction fetches do not share QMI.
#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn fill(start: usize, end: usize, pattern: Pattern) -> u32 {
    let start_us = now_us();
    for index in start..end {
        write(index, pattern.word(index));
    }
    cortex_m::asm::dsb();
    now_us().wrapping_sub(start_us)
}

#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn read_sum(start: usize, end: usize) -> (u32, u32) {
    let start_us = now_us();
    let mut sum = 0u32;
    for index in start..end {
        sum = sum.wrapping_add(read(index));
    }
    (now_us().wrapping_sub(start_us), sum)
}

#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn chase(mask: usize, steps: usize) -> (u32, usize) {
    let start_us = now_us();
    let mut index = 0;
    for _ in 0..steps {
        // Keep accesses in bounds even when testing faulty PSRAM.
        index = read(index) as usize & mask;
    }
    (now_us().wrapping_sub(start_us), index)
}

async fn benchmark(serial: &mut Serial<'_>, words: usize) -> Result<(), EndpointError> {
    let words = words.min(BENCH_WORDS);
    let bytes = words * 4;
    let mut writes = 0;
    let mut reads = 0;
    let mut checksum = 0u32;
    const VALUE: u32 = 0xa5c3_6f98;
    line(
        serial,
        format_args!("Benchmarking uncached CPU access across {bytes} bytes."),
    )
    .await?;
    for start in (0..words).step_by(CHUNK_WORDS) {
        let end = words.min(start + CHUNK_WORDS);
        writes += fill(start, end, Pattern::Constant(VALUE));
        yield_now().await;
    }
    for start in (0..words).step_by(CHUNK_WORDS) {
        let end = words.min(start + CHUNK_WORDS);
        let (elapsed, sum) = read_sum(start, end);
        reads += elapsed;
        checksum = checksum.wrapping_add(sum);
        yield_now().await;
    }
    let rate = |us: u32| (bytes as u64 * 100_000_000 / (1 << 20)) / u64::from(us.max(1));
    for (label, us) in [("write", writes), ("read", reads)] {
        let speed = rate(us);
        line(
            serial,
            format_args!(
                "{label}: {}.{:02} MiB/s over {us} us",
                speed / 100,
                speed % 100
            ),
        )
        .await?;
    }
    let expected = VALUE.wrapping_mul(words as u32);
    if checksum != expected {
        return line(
            serial,
            format_args!("FAIL checksum expected=0x{expected:08x} got=0x{checksum:08x}"),
        )
        .await;
    }

    // Odd stride visits every word in the power-of-two ring, with a
    // different QMI page on every step.
    let mask = words - 1;
    const STRIDE: usize = 8191;
    const STEPS: usize = 8192;
    for start in (0..words).step_by(CHUNK_WORDS) {
        for index in start..words.min(start + CHUNK_WORDS) {
            write(index, ((index + STRIDE) & mask) as u32);
        }
        yield_now().await;
    }
    cortex_m::asm::dsb();
    let (elapsed, last) = chase(mask, STEPS);
    let expected = (STEPS * STRIDE) & mask;
    if last != expected {
        return line(
            serial,
            format_args!("FAIL dependent read expected={expected} got={last}"),
        )
        .await;
    }
    let ns = u64::from(elapsed) * 1000 / STEPS as u64;
    line(
        serial,
        format_args!("dependent read: {ns} ns/access ({STEPS} loads); PASS checksum and sequence"),
    )
    .await
}
