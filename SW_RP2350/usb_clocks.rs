//! Boot clock setup shared by the native USB receiver and PSRAM diagnostic.
use embassy_rp::{
    clocks::{ClockConfig, CoreVoltage, PeriClkSrc, PllConfig},
    pac,
};

pub fn system_clock(hz: u32) -> ClockConfig {
    const CRYSTAL_HZ: u32 = 12_000_000;
    let fbdiv = match hz {
        336_000_000 => 112,
        384_000_000 => 128,
        _ => return ClockConfig::system_freq(hz).expect("RP2350 system PLL"),
    };

    let mut config = ClockConfig::crystal(CRYSTAL_HZ);
    let voltage = match (hz, option_env!("MW_RP2350_CORE_MV")) {
        (384_000_000, Some("1300")) => CoreVoltage::V1_30,
        _ => CoreVoltage::V1_20,
    };
    if raise_core_voltage(voltage) {
        limit_flash_clock(hz.div_ceil(42_000_000) as u8);
        config.core_voltage = voltage;
        let pll = PllConfig {
            refdiv: 1,
            fbdiv,
            post_div1: 4,
            post_div2: 1,
        };
        config.xosc.as_mut().unwrap().sys_pll = Some(pll);
        if hz == 384_000_000 {
            config.peri_clk_src = Some(PeriClkSrc::PllUsb);
        }
    }
    // A regulator that did not settle leaves the receiver at the stock clock.
    config
}

pub fn core_millivolts() -> u32 {
    embassy_rp::clocks::core_voltage().map_or(0, |voltage| 550 + 50 * voltage as u32)
}

pub fn qmi_khz(window: usize) -> u32 {
    let divisor = pac::QMI.mem(window).timing().read().clkdiv();
    let divisor = if divisor == 0 {
        256
    } else {
        u32::from(divisor)
    };
    embassy_rp::clocks::clk_sys_freq() / divisor / 1000
}

pub fn qualify_flash_clock(psram_ok: bool, jedec: u32) {
    let sys_hz = embassy_rp::clocks::clk_sys_freq();
    if matches!(sys_hz, 336_000_000 | 384_000_000)
        && matches!(
            jedec,
            0x852018 | 0xef4018 | 0xef7018 | crate::memory::XMC_FLASH_ID
        )
    {
        // Boot is still on core 0 with DMA stopped. Mask local interrupts
        // before testing a timing that may return incorrect flash contents.
        let divisor = sys_hz.div_ceil(84_000_000) as u8;
        cortex_m::interrupt::free(|_| {
            if option_env!("MW_RP2350_QMI_PROFILE") == Some("trial")
                && sys_hz == 384_000_000
                && matches!(jedec, 0xef4018 | crate::memory::XMC_FLASH_ID)
                && psram_ok
            {
                let psram = pac::QMI.mem(1);
                let saved = psram.timing().read();
                let tuned = probe_psram_timing();
                if probe_flash_timing(true, 4, divisor + 1) {
                    return;
                }
                if tuned {
                    psram.timing().write_value(saved);
                    sync_qmi();
                }
            }
            probe_flash_timing(psram_ok, divisor, divisor + 1);
        });
    }
}

#[inline(always)]
fn sync_qmi() {
    // SAFETY: A data barrier orders the QMI writes and must run from SRAM.
    unsafe { core::arch::asm!("dsb sy", options(nostack, preserves_flags)) };
}

#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn probe_flash_timing(psram_ok: bool, first_divisor: u8, last_divisor: u8) -> bool {
    use pac::qmi::vals::{DummyLen, SuffixLen, SuffixWidth};

    const FLASH_UNCACHED: usize = 0x1400_0400;
    const WORDS: usize = 256;
    let flash = pac::QMI.mem(0);
    let saved = flash.timing().read();
    let saved_format = flash.rfmt().read();
    let saved_command = flash.rcmd().read();
    let mut format = saved_format;
    let mut command = saved_command;
    match saved_command.prefix() {
        0x03 => {
            // The basic Read Data command is rated below these clocks.
            command.set_prefix(0x0b);
            command.set_suffix(0);
            // One serial suffix byte supplies the eight wait clocks for 0Bh.
            format.set_suffix_width(SuffixWidth::S);
            format.set_suffix_len(SuffixLen::_8);
            format.set_dummy_len(DummyLen::NONE);
        }
        0x0b | 0x3b | 0x6b | 0xbb | 0xeb => {}
        _ => return false,
    }
    let xip = FLASH_UNCACHED as *const u32;
    let mut baseline = core::mem::MaybeUninit::<[u32; WORDS]>::uninit();
    let reference = baseline.as_mut_ptr().cast::<u32>();
    // Keep LLVM from unrolling the boot probe into the decoder's SRAM budget.
    let count = core::hint::black_box(WORDS);
    let mut i = 0;
    // SAFETY: These addresses select a read-only range within the loaded
    // image and the first word of the probed, still unused PSRAM window.
    // The loop count is exactly the length of the reference array.
    while i < count {
        unsafe { reference.add(i).write(xip.add(i).read_volatile()) };
        i = core::hint::black_box(i + 1);
    }
    let psram = crate::memory::PSRAM_BASE as *mut u32;
    let psram_original = if psram_ok {
        unsafe { psram.read_volatile() }
    } else {
        0
    };

    // Test the ROM's fast-read mode, or standard single-I/O Fast Read if the
    // ROM selected basic Read Data. No change to the flash status registers.
    let mut divisor = core::hint::black_box(first_divisor);
    while divisor <= last_divisor {
        let mut delay = if divisor == 4 && last_divisor == 6 {
            6
        } else {
            divisor
        };
        while delay >= 2 {
            let mut candidate = saved;
            candidate.set_clkdiv(divisor);
            candidate.set_rxdelay(delay);
            flash.rfmt().write_value(format);
            flash.rcmd().write_value(command);
            flash.timing().write_value(candidate);
            sync_qmi();

            let mut matches = true;
            i = 0;
            while i < count {
                let pattern = if i & 1 == 0 { 0xa55a_6996 } else { 0x5aa5_9669 };
                // Exercise chip-select transitions with realistic bus data.
                if psram_ok {
                    unsafe { psram.write_volatile(pattern) };
                }
                matches &= unsafe { xip.add(i).read_volatile() == reference.add(i).read() };
                if psram_ok {
                    matches &= unsafe { psram.read_volatile() } == pattern;
                }
                i = core::hint::black_box(i + 1);
            }
            if psram_ok {
                unsafe { psram.write_volatile(psram_original) };
            }
            if matches {
                return true;
            }
            flash.timing().write_value(saved);
            flash.rfmt().write_value(saved_format);
            flash.rcmd().write_value(saved_command);
            sync_qmi();
            delay = core::hint::black_box(delay - 1);
        }
        divisor += 1;
    }
    false
}

#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn probe_psram_timing() -> bool {
    const WORDS: usize = 256;
    let count = core::hint::black_box(WORDS);
    let psram = pac::QMI.mem(1);
    let saved = psram.timing().read();
    // The boot probe has mapped PSRAM. This range straddles a 1 KiB page
    // boundary and is unused by the allocator during the timing test.
    let base = (crate::memory::PSRAM_BASE + 512) as *mut u32;
    let mut backup = core::mem::MaybeUninit::<[u32; WORDS]>::uninit();
    let backup = backup.as_mut_ptr().cast::<u32>();
    let mut i = 0;
    while i < count {
        // SAFETY: Both ranges have count initialized words after this loop.
        unsafe {
            backup.add(i).write(base.add(i).read_volatile());
            base.add(i).write_volatile(psram_pattern(i));
        }
        i = core::hint::black_box(i + 1);
    }
    let mut selected = saved;
    let mut delay = core::hint::black_box(6u8);
    while delay >= 3 {
        let mut candidate = saved;
        candidate.set_clkdiv(5);
        candidate.set_rxdelay(delay);
        psram.timing().write_value(candidate);
        sync_qmi();
        let mut ok = true;
        i = 0;
        while i < count {
            // Match data written at the original timing before checking
            // writes made at the faster timing against the original timing.
            let pattern = psram_pattern(i);
            unsafe {
                ok &= base.add(i).read_volatile() == pattern;
                base.add(i).write_volatile(!pattern);
            }
            i = core::hint::black_box(i + 1);
        }
        psram.timing().write_value(saved);
        sync_qmi();
        i = 0;
        while i < count {
            let pattern = psram_pattern(i);
            unsafe {
                ok &= base.add(i).read_volatile() == !pattern;
                base.add(i).write_volatile(pattern);
            }
            i = core::hint::black_box(i + 1);
        }
        if ok {
            selected = candidate;
            break;
        }
        delay = core::hint::black_box(delay - 1);
    }
    i = 0;
    while i < count {
        unsafe { base.add(i).write_volatile(backup.add(i).read()) };
        i = core::hint::black_box(i + 1);
    }
    psram.timing().write_value(selected);
    sync_qmi();
    delay >= 3
}

#[inline(always)]
fn psram_pattern(index: usize) -> u32 {
    (index as u32).wrapping_mul(0x9e37_79b9) ^ 0xa55a_6996
}

fn raise_core_voltage(target: CoreVoltage) -> bool {
    const PASSWORD: u32 = 0x5afe_0000;
    let powman = pac::POWMAN;
    // Wait at the boot clock for any prior transition before writing VSEL.
    for _ in 0..50_000 {
        if !powman.vreg().read().update_in_progress() {
            powman.vreg_ctrl().modify(|reg| {
                reg.0 = (reg.0 & 0xffff) | PASSWORD;
                reg.set_unlock(true);
                reg.set_disable_voltage_limit(false);
            });
            powman.vreg().modify(|reg| {
                reg.0 = (reg.0 & 0xffff) | PASSWORD;
                reg.set_vsel(target as u8);
            });
            // At the boot clock (at most 150 MHz), allow at least 10 ms.
            cortex_m::asm::delay(1_500_000);
            let voltage = powman.vreg().read();
            return voltage.vsel() == target as u8
                && !voltage.update_in_progress()
                && powman.vreg_sts().read().vout_ok();
        }
    }
    false
}

#[inline(never)]
#[unsafe(link_section = ".data.ram_func")]
fn limit_flash_clock(min_divisor: u8) {
    // Keep XIP at or below 42 MHz across the clock switch. The SRAM-based
    // PSRAM probe can then qualify the faster flash timing before using PSRAM.
    pac::QMI.mem(0).timing().modify(|timing| {
        let divisor = timing.clkdiv();
        if divisor != 0 && divisor < min_divisor {
            timing.set_clkdiv(min_divisor);
        }
    });
    sync_qmi();
}
