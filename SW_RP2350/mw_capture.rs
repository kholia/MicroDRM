//! ADC DREQ -> DMA0 -> raw sample ring -> Lionel's existing I/Q consumer.
use crate::{CaptureError as Error, capture_cursor::RingCursor};

const SAMPLES: usize = 512;
use core::{
    cell::UnsafeCell,
    mem::MaybeUninit,
    ptr,
    sync::atomic::{AtomicU32, Ordering},
};
use embassy_rp::{
    Peri, adc, pac,
    peripherals::{ADC, DMA_CH0},
};
use embassy_time::Instant;

use crate::mw_ddc::{AdcClock, CLOCK_HZ, Ddc, Plan};

const WORDS: usize = 16_384;
const ADC_BASE: usize = 0x400a_0000;
const ADC_CS: usize = ADC_BASE;
const ADC_FCS: usize = ADC_BASE + 8;
const ADC_FIFO: usize = ADC_BASE + 12;
const ADC_DIV: usize = ADC_BASE + 16;
const ADC_ENABLE: u32 = 1;
const ADC_START: u32 = 1 << 3;
const ADC_READY: u32 = 1 << 8;
const ADC_STICKY_ERROR: u32 = 1 << 10;
// RP2350B GPIO46 is ADC6 and GPIO42 is ADC2.
const ADC_CHANNEL: u32 = if crate::ADC_ON_GPIO46 {
    6 << 12
} else {
    2 << 12
};
const FIFO_EMPTY: u32 = 1 << 8;
const FIFO_FAULTS: u32 = (1 << 10) | (1 << 11);
const FIFO_DMA: u32 = (1 << 24) | 0b1101; // threshold 1, DREQ, ERR, EN
const FIFO_SAMPLE_ERROR: u16 = 1 << 15;
const RATED_ADC: bool = true;

static SAMPLE_RATE: AtomicU32 = AtomicU32::new(0);
static CONVERSION_ERRORS: AtomicU32 = AtomicU32::new(0);
static FIFO_ERRORS: AtomicU32 = AtomicU32::new(0);
static DMA_ERRORS: AtomicU32 = AtomicU32::new(0);
static RING_ERRORS: AtomicU32 = AtomicU32::new(0);
static RING_LATE_POLLS: AtomicU32 = AtomicU32::new(0);
static RING_FULL: AtomicU32 = AtomicU32::new(0);
static RING_BAD_POSITION: AtomicU32 = AtomicU32::new(0);
static STALLS: AtomicU32 = AtomicU32::new(0);

pub(crate) fn diagnostics() -> [u32; 6] {
    [
        &SAMPLE_RATE,
        &CONVERSION_ERRORS,
        &FIFO_ERRORS,
        &DMA_ERRORS,
        &RING_ERRORS,
        &STALLS,
    ]
    .map(|counter| counter.load(Ordering::Relaxed))
}

pub(crate) fn ring_diagnostics() -> [u32; 3] {
    [&RING_LATE_POLLS, &RING_FULL, &RING_BAD_POSITION]
        .map(|counter| counter.load(Ordering::Relaxed))
}

#[repr(align(32768))]
struct Ring(UnsafeCell<MaybeUninit<[u16; WORDS]>>);

// DMA0 is the sole writer. Capture is the unique reader.
unsafe impl Sync for Ring {}

#[unsafe(link_section = ".capture_dma")]
static RING: Ring = Ring(UnsafeCell::new(MaybeUninit::uninit()));

#[inline(always)]
fn read(address: usize) -> u32 {
    // These addresses are aligned RP2350 ADC/CLOCKS registers.
    unsafe { ptr::read_volatile(address as *const u32) }
}

#[inline(always)]
fn write(address: usize, value: u32) {
    unsafe { ptr::write_volatile(address as *mut u32, value) }
}

fn wait(mut condition: impl FnMut() -> bool) -> Result<(), Error> {
    for _ in 0..10_000 {
        if condition() {
            return Ok(());
        }
        core::hint::spin_loop();
    }
    Err(Error::Capture)
}

pub struct Capture {
    _adc: adc::Adc<'static, adc::Blocking>,
    _pin: adc::Channel<'static>,
    _dma: Peri<'static, DMA_CH0>,
    plan: Option<Plan>,
    ddc: Option<Ddc>,
    cursor: RingCursor,
    iq: [(i16, i16); SAMPLES],
    iq_len: usize,
    iq_index: u64,
    last_poll: Instant,
    last_progress: Instant,
}

impl Capture {
    pub fn new(
        adc: Peri<'static, ADC>,
        pin: adc::Channel<'static>,
        dma: Peri<'static, DMA_CH0>,
    ) -> Self {
        let now = Instant::now();
        Self {
            _adc: adc::Adc::new_blocking(adc, adc::Config::default()),
            _pin: pin,
            _dma: dma,
            plan: None,
            ddc: None,
            cursor: RingCursor::new(WORDS),
            iq: [(0, 0); SAMPLES],
            iq_len: 0,
            iq_index: 0,
            last_poll: now,
            last_progress: now,
        }
    }

    pub fn configure(&mut self, hz: u32, rate: u32, offset: u32) -> Result<(), Error> {
        self.plan = if RATED_ADC {
            Plan::rated(hz, rate, offset)
        } else {
            Plan::new(hz, rate, offset)
        };
        self.plan.map(|_| ()).ok_or(Error::Profile)
    }

    fn base() -> *mut u16 {
        RING.0.get().cast()
    }

    pub fn stop(&mut self) -> Result<(), Error> {
        // Stop new conversions, allow any in-flight sample to finish, then
        // abort DMA. A stale FIFO word must never cross a tuning boundary.
        let enabled = read(ADC_CS) & ADC_ENABLE != 0;
        if enabled {
            write(ADC_CS, ADC_CHANNEL | ADC_ENABLE);
        }
        pac::DMA.ch(0).ctrl_trig().modify(|w| w.set_en(false));
        pac::DMA.chan_abort().write(|w| w.set_chan_abort(1));
        wait(|| pac::DMA.chan_abort().read().chan_abort() & 1 == 0)?;
        if enabled {
            wait(|| read(ADC_CS) & ADC_READY != 0)?;
        }
        wait(|| {
            if read(ADC_FCS) & FIFO_EMPTY != 0 {
                return true;
            }
            let _ = read(ADC_FIFO);
            false
        })?;
        write(ADC_FCS, FIFO_FAULTS);
        write(ADC_CS, ADC_STICKY_ERROR);
        self.ddc = None;
        Ok(())
    }

    pub fn start_with_limit(&mut self, _: u32) -> Result<(), Error> {
        self.stop()?;
        let plan = self.plan.ok_or(Error::Profile)?;
        use pac::clocks::vals::ClkAdcCtrlAuxsrc;
        let clock = pac::CLOCKS.clk_adc_ctrl();
        if plan.adc_clock == AdcClock::System {
            if embassy_rp::clocks::clk_sys_freq() != CLOCK_HZ {
                return Err(Error::Profile);
            }
            // The legacy Lionel target selects PLL_SYS on its first tune.
            if clock.read().auxsrc() != ClkAdcCtrlAuxsrc::CLKSRC_PLL_SYS {
                clock.modify(|w| w.set_enable(false));
                wait(|| !clock.read().enabled())?;
                pac::CLOCKS.clk_adc_div().write(|w| w.set_int(1));
                clock.modify(|w| {
                    w.set_auxsrc(ClkAdcCtrlAuxsrc::CLKSRC_PLL_SYS);
                    w.set_enable(true);
                });
                wait(|| clock.read().enabled())?;
            }
        }
        write(ADC_CS, ADC_CHANNEL | ADC_ENABLE | ADC_STICKY_ERROR);
        wait(|| read(ADC_CS) & ADC_READY != 0)?;
        let divider = plan.adc_period_q8 - 256; // ADC_DIV encodes period minus one cycle.
        if read(ADC_DIV) != divider {
            write(ADC_DIV, divider);
        }
        write(ADC_FCS, FIFO_DMA | FIFO_FAULTS);
        let dma = pac::DMA.ch(0);
        dma.read_addr().write_value(ADC_FIFO as u32);
        dma.write_addr().write_value(Self::base() as u32);
        dma.trans_count().write(|w| {
            w.set_count(0x0fff_ffff);
            w.set_mode(pac::dma::vals::TransCountMode::ENDLESS);
        });
        cortex_m::asm::dmb();
        dma.ctrl_trig().write(|w| {
            w.set_data_size(pac::dma::vals::DataSize::SIZE_HALFWORD);
            w.set_incr_write(true);
            w.set_ring_sel(true);
            w.set_ring_size(15);
            w.set_chain_to(0);
            w.set_treq_sel(pac::dma::vals::TreqSel::ADC);
            w.set_high_priority(true);
            w.set_irq_quiet(true);
            w.set_en(true);
        });
        self.cursor = RingCursor::new(WORDS);
        self.iq_len = 0;
        self.iq_index = 0;
        self.ddc = Some(Ddc::new(plan));
        self.last_poll = Instant::now();
        self.last_progress = self.last_poll;
        SAMPLE_RATE.store(plan.adc_rate, Ordering::Relaxed);
        write(ADC_CS, ADC_CHANNEL | ADC_ENABLE | ADC_START);
        Ok(())
    }

    fn poll(&mut self, plan: Plan) -> Result<(), Error> {
        let now = Instant::now();
        let dma = pac::DMA.ch(0);
        if read(ADC_FCS) & FIFO_FAULTS != 0 {
            FIFO_ERRORS.fetch_add(1, Ordering::Relaxed);
            return Err(Error::Capture);
        }
        if dma.ctrl_trig().read().ahb_error() {
            DMA_ERRORS.fetch_add(1, Ordering::Relaxed);
            return Err(Error::Capture);
        }
        let offset = (dma.write_addr().read() as usize).wrapping_sub(Self::base() as usize);
        let before = self.cursor.produced;
        // A backward timer sample cannot prove that the producer stayed
        // within one revolution. Treat it like a missed poll.
        let elapsed_us = now
            .checked_duration_since(self.last_poll)
            .map_or(u64::from(u32::MAX), |elapsed| elapsed.as_micros());
        let max_rate = plan.adc_rate + plan.adc_rate / 100;
        self.cursor
            .update(offset / 2, elapsed_us, max_rate)
            .inspect_err(|_| {
                let classified = if offset / 2 >= WORDS {
                    &RING_BAD_POSITION
                } else if elapsed_us * u64::from(max_rate) >= WORDS as u64 * 1_000_000 {
                    &RING_LATE_POLLS
                } else {
                    &RING_FULL
                };
                classified.fetch_add(1, Ordering::Relaxed);
                RING_ERRORS.fetch_add(1, Ordering::Relaxed);
            })?;
        self.last_poll = now;
        if self.cursor.produced != before {
            self.last_progress = now;
        }
        if now
            .saturating_duration_since(self.last_progress)
            .as_millis()
            > 100
        {
            STALLS.fetch_add(1, Ordering::Relaxed);
            return Err(Error::Capture);
        }
        crate::IQ_BACKLOG_MAX.fetch_max(
            (self.cursor.available() / plan.samples_per_output) as u32,
            Ordering::Relaxed,
        );
        Ok(())
    }

    pub fn read_samples(&mut self, out: &mut [(i16, i16)]) -> Result<Option<u64>, Error> {
        self.read_stride::<1>(out.len(), |index, sample| out[index] = sample)
    }

    #[inline(never)]
    #[unsafe(link_section = ".data.ram_func")]
    pub fn read_stride<const STRIDE: usize>(
        &mut self,
        len: usize,
        mut sink: impl FnMut(usize, (i16, i16)),
    ) -> Result<Option<u64>, Error> {
        // The 240 ksps Mode E path is excluded from the MW receiver.
        if STRIDE != 1 || len == 0 || len > SAMPLES || self.iq_len > len {
            return Err(Error::Profile);
        }
        let plan = self.plan.ok_or(Error::Capture)?;
        self.poll(plan)?;
        let count = (self.cursor.available().saturating_sub(8) / plan.samples_per_output)
            .min(len - self.iq_len);
        if count != 0 {
            let start = self.cursor.consumed;
            let consumed = count * plan.samples_per_output;
            let ddc = self.ddc.as_mut().ok_or(Error::Capture)?;
            cortex_m::asm::dmb();
            let mut errors = 0;
            for n in 0..consumed {
                let slot = (start as usize + n) & (WORDS - 1);
                let raw = unsafe { ptr::read_volatile(Self::base().add(slot)) };
                // An invalid conversion still occupies a known time slot.
                // Substitute the ADC midpoint to preserve mixer and OFDM timing.
                let raw = if raw & FIFO_SAMPLE_ERROR != 0 {
                    errors += 1;
                    2048
                } else {
                    raw
                };
                if let Some(sample) = ddc.push(raw) {
                    self.iq[self.iq_len] = sample;
                    self.iq_len += 1;
                }
            }
            if errors != 0 {
                CONVERSION_ERRORS.fetch_add(errors, Ordering::Relaxed);
            }
            self.poll(plan)?;
            self.cursor.consumed += consumed as u64;
        }
        if self.iq_len != len {
            return Ok(None);
        }
        for (index, &sample) in self.iq[..len].iter().enumerate() {
            sink(index, sample);
        }
        self.iq_len = 0;
        let first = self.iq_index;
        self.iq_index += len as u64;
        Ok(Some(first))
    }
}
