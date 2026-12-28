//! Keep a recovery path when clock, external memory, or USB startup stalls.
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use embassy_rp::pac;
use embassy_time::Timer;

const BOOT_MAGIC: u32 = 0x4d44_b100;
const BOOT_TIMEOUT_TICKS: u32 = 4_000_000;
static RECOVERED_STAGE: AtomicU32 = AtomicU32::new(0);
static RECOVERY: AtomicBool = AtomicBool::new(false);
static USB_RESET_SEEN: AtomicBool = AtomicBool::new(false);
static USB_CONFIGURED: AtomicBool = AtomicBool::new(false);
pub static FLASH_JEDEC_ID: AtomicU32 = AtomicU32::new(0);

#[derive(Clone, Copy)]
#[repr(u32)]
pub enum Stage {
    Clocks = 1,
    Memory,
    FlashTiming,
    Allocator,
    Worker,
    Usb,
}

pub fn begin(force_recovery: bool) -> bool {
    let watchdog = pac::WATCHDOG;
    let reason = watchdog.reason().read();
    let marker = watchdog.scratch0().read();
    let interrupted = (reason.force() || reason.timer()) && (marker & !0xff) == BOOT_MAGIC;
    if interrupted {
        RECOVERED_STAGE.store(marker & 0xff, Ordering::Relaxed);
    }
    let recovery = force_recovery || interrupted;
    RECOVERY.store(recovery, Ordering::Relaxed);
    if recovery {
        watchdog.ctrl().modify(|w| w.set_enable(false));
        watchdog.scratch0().write_value(0);
        return true;
    }
    stage(Stage::Clocks);

    // The reference clock starts on ROSC. Twelve cycles gives a coarse
    // timeout until Embassy sets the watchdog tick for the crystal clock.
    pac::TICKS.watchdog_cycles().write(|w| w.0 = 12);
    pac::TICKS.watchdog_ctrl().write(|w| w.set_enable(true));
    pac::PSM
        .wdsel()
        .write_value(pac::psm::regs::Wdsel(0x01ff_fff3));
    watchdog.scratch4().write_value(0);
    watchdog
        .load()
        .write_value(pac::watchdog::regs::Load(BOOT_TIMEOUT_TICKS));
    watchdog.ctrl().modify(|w| w.set_enable(true));
    false
}

pub fn stage(stage: Stage) {
    if !RECOVERY.load(Ordering::Relaxed) {
        pac::WATCHDOG
            .scratch0()
            .write_value(BOOT_MAGIC | stage as u32);
    }
}

pub fn state() -> (bool, &'static str) {
    let stage = match RECOVERED_STAGE.load(Ordering::Relaxed) {
        0 => "none",
        1 => "clocks",
        2 => "memory",
        3 => "flash-timing",
        4 => "allocator",
        5 => "worker",
        6 => "usb",
        _ => "unknown",
    };
    (RECOVERY.load(Ordering::Relaxed), stage)
}

pub fn usb_reset() {
    USB_RESET_SEEN.store(true, Ordering::Relaxed);
    USB_CONFIGURED.store(false, Ordering::Relaxed);
}

pub fn usb_configured(configured: bool) {
    USB_CONFIGURED.store(configured, Ordering::Relaxed);
}

pub async fn confirm_usb_started() {
    if RECOVERY.load(Ordering::Relaxed) {
        return;
    }
    // Allow operation from a power-only cable. Once a host has reset the
    // bus, keep the watchdog running until the host selects a configuration.
    Timer::after_millis(1000).await;
    while USB_RESET_SEEN.load(Ordering::Relaxed) && !USB_CONFIGURED.load(Ordering::Relaxed) {
        Timer::after_millis(25).await;
    }
    pac::WATCHDOG.ctrl().modify(|w| w.set_enable(false));
    pac::WATCHDOG.scratch0().write_value(0);
}
