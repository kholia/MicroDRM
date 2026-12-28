//! Real ADC samples to centered complex samples for Lionel's DRM decoder.
include!(concat!(env!("OUT_DIR"), "/mw_tables.rs"));

pub const MIN_HZ: u32 = 520_000;
pub const MAX_HZ: u32 = 1_710_000;
pub const CLOCK_HZ: u32 = 288_000_000;
const TAPS: usize = 127;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum AdcClock {
    Usb,
    System,
}

impl AdcClock {
    pub fn frequency(self) -> u32 {
        match self {
            Self::Usb => 48_000_000,
            Self::System => CLOCK_HZ,
        }
    }
}

#[derive(Clone, Copy)]
pub struct Plan {
    pub adc_clock: AdcClock,
    pub adc_period_q8: u32,
    pub adc_rate: u32,
    pub samples_per_output: usize,
    cic_ratio: u8,
    fir_ratio: u8,
    phase_step: u32,
    fir: &'static [i16; TAPS],
}

impl Plan {
    pub fn new(frequency: u32, rate: u32, offset: u32) -> Option<Self> {
        if !(MIN_HZ..=MAX_HZ).contains(&frequency) {
            return None;
        }
        // Use a second sampling rate above 1.4 MHz to avoid the Nyquist
        // crossing. The RF preselector rejects the other Nyquist zone.
        let upper = frequency >= 1_400_000;
        let (adc_rate, cic_ratio, fir) = match (upper, rate) {
            (false, 24_000) => (2_880_000, 20, &FIR_2880_24000),
            (false, 48_000) => (2_880_000, 20, &FIR_2880_48000),
            (true, 24_000) => (2_400_000, 10, &FIR_2400_24000),
            (true, 48_000) => (2_400_000, 10, &FIR_2400_48000),
            _ => return None,
        };
        Self::with_adc(
            frequency,
            rate,
            offset,
            AdcClock::System,
            adc_rate,
            cic_ratio,
            fir,
        )
    }

    pub fn rated(frequency: u32, rate: u32, offset: u32) -> Option<Self> {
        if !(MIN_HZ..=MAX_HZ).contains(&frequency) {
            return None;
        }
        let wide = match rate {
            24_000 => false,
            48_000 => true,
            _ => return None,
        };
        // Leave the maximum space between the channel and the nearest
        // fold. The three rates cover MW with at least 24 kHz of clearance.
        let profiles = if wide {
            [
                (480_000, 5, &FIR_480_48000),
                (384_000, 4, &FIR_384_48000),
                (288_000, 3, &FIR_288_48000),
            ]
        } else {
            [
                (480_000, 5, &FIR_480_24000),
                (384_000, 4, &FIR_384_24000),
                (288_000, 4, &FIR_288_24000),
            ]
        };
        let (adc_rate, cic_ratio, fir) =
            profiles.into_iter().max_by_key(|&(sample_rate, _, _)| {
                let half = sample_rate / 2;
                let folded = frequency % half;
                (folded.min(half - folded), sample_rate)
            })?;
        Self::with_adc(
            frequency,
            rate,
            offset,
            AdcClock::Usb,
            adc_rate,
            cic_ratio,
            fir,
        )
    }

    fn with_adc(
        frequency: u32,
        rate: u32,
        offset: u32,
        adc_clock: AdcClock,
        adc_rate: u32,
        cic_ratio: u8,
        fir: &'static [i16; TAPS],
    ) -> Option<Self> {
        // The 288 ksps profile uses the ADC's fractional conversion divider
        // and lands about 8 ppm below nominal. Tune the mixer to the real rate.
        let clk_hz = adc_clock.frequency();
        let adc_period_q8 = ((clk_hz as u64) << 8).div_ceil(u64::from(adc_rate)) as u32;
        let samples_per_output = (adc_rate / rate) as usize;
        // Mix at the requested physical frequency modulo Fs. This selects
        // the correctly oriented RF image in either sampling zone.
        let tune_hz = frequency.checked_add(offset)?;
        let clk_hz = u64::from(clk_hz);
        let phase_cycles = u64::from(tune_hz) * u64::from(adc_period_q8) % (clk_hz << 8);
        let phase_step = (((phase_cycles << 24) + clk_hz / 2) / clk_hz) as u32;
        Some(Self {
            adc_clock,
            adc_period_q8,
            adc_rate,
            samples_per_output,
            cic_ratio,
            fir_ratio: (samples_per_output / usize::from(cic_ratio)) as u8,
            phase_step,
            fir,
        })
    }
}

#[derive(Default)]
struct Cic {
    integrator: [i32; 3],
    delay: [i32; 3],
}

impl Cic {
    #[inline(always)]
    fn integrate(&mut self, input: i32) {
        self.integrator[0] = self.integrator[0].wrapping_add(input);
        self.integrator[1] = self.integrator[1].wrapping_add(self.integrator[0]);
        self.integrator[2] = self.integrator[2].wrapping_add(self.integrator[1]);
    }

    #[inline(always)]
    fn comb(&mut self, gain: i32) -> i16 {
        let mut value = self.integrator[2];
        for delay in &mut self.delay {
            let previous = *delay;
            *delay = value;
            value = value.wrapping_sub(previous);
        }
        ((value * 2) / gain).clamp(i16::MIN as i32, i16::MAX as i32) as i16
    }
}

pub struct Ddc {
    plan: Plan,
    cic_gain: i32,
    phase: u32,
    cic_count: u8,
    fir_count: u8,
    i: Cic,
    q: Cic,
    // Duplicate the history so the symmetric dot product has no modulo.
    history: [[i16; TAPS * 2]; 2],
    position: usize,
}

impl Ddc {
    pub fn new(plan: Plan) -> Self {
        Self {
            plan,
            cic_gain: i32::from(plan.cic_ratio).pow(3),
            phase: 0,
            cic_count: 0,
            fir_count: 0,
            i: Cic::default(),
            q: Cic::default(),
            history: [[0; TAPS * 2]; 2],
            position: 0,
        }
    }

    #[inline(always)]
    pub fn push(&mut self, raw: u16) -> Option<(i16, i16)> {
        let x = i32::from(raw & 0xfff) - 2048;
        let phase = (self.phase >> 22) as usize;
        self.phase = self.phase.wrapping_add(self.plan.phase_step);
        self.i
            .integrate((x * i32::from(SINE[(phase + 256) & 1023])) >> 12);
        self.q.integrate((-x * i32::from(SINE[phase])) >> 12);
        self.cic_count += 1;
        if self.cic_count != self.plan.cic_ratio {
            return None;
        }
        self.cic_count = 0;
        // Divide by CIC DC gain and recover the sideband's factor of two.
        let p = self.position;
        for (history, sample) in self
            .history
            .iter_mut()
            .zip([self.i.comb(self.cic_gain), self.q.comb(self.cic_gain)])
        {
            history[p] = sample;
            history[p + TAPS] = sample;
        }
        self.position = if p + 1 == TAPS { 0 } else { p + 1 };
        self.fir_count += 1;
        if self.fir_count != self.plan.fir_ratio {
            return None;
        }
        self.fir_count = 0;
        Some((self.filter(0), self.filter(1)))
    }

    #[inline(always)]
    fn filter(&self, component: usize) -> i16 {
        let history = &self.history[component][self.position..][..TAPS];
        let middle = TAPS / 2;
        let mut sum = i32::from(history[middle]) * i32::from(self.plan.fir[middle]);
        for j in 0..middle {
            let pair = i32::from(history[j]) + i32::from(history[TAPS - 1 - j]);
            sum += pair * i32::from(self.plan.fir[j]);
        }
        ((sum + 8192) >> 14).clamp(i16::MIN as i32, i16::MAX as i32) as i16
    }
}
