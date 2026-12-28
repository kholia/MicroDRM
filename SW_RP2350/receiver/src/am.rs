//! 24 ksps complex AM envelope demodulator with 12 ksps PCM output.

pub struct Am {
    i: Fir<81>,
    q: Fir<81>,
    audio: Fir<81>,
    carrier: f32,
    phase: bool,
    level: f32,
}

impl Am {
    pub fn new() -> Self {
        Self {
            i: Fir::new(3500.0, 24_000.0),
            q: Fir::new(3500.0, 24_000.0),
            audio: Fir::new(3500.0, 24_000.0),
            carrier: 0.0,
            phase: false,
            level: 0.0,
        }
    }

    pub fn sample(&mut self, i: i16, q: i16) -> Option<i16> {
        self.i.push(f32::from(i) / 32768.0);
        self.q.push(f32::from(q) / 32768.0);
        let (i, q) = (self.i.output(), self.q.output());
        let envelope = libm::sqrtf(i * i + q * q);
        self.carrier += 0.001 * (envelope - self.carrier);
        self.audio.push(envelope - self.carrier);
        self.phase = !self.phase;
        if self.phase {
            return None;
        }
        let pcm = self.audio.output() * 32767.0;
        self.level = pcm.abs().max(self.level * 0.998);
        let gain = (16_000.0 / self.level.max(1.0)).min(10.0);
        Some((pcm * gain).clamp(-32768.0, 32767.0) as i16)
    }
}

fn lowpass<const N: usize>(cutoff: f32, rate: f32) -> [f32; N] {
    let mut coefficients = [0.0; N];
    let mut sum = 0.0;
    let pi = core::f32::consts::PI;
    for (index, value) in coefficients.iter_mut().enumerate() {
        let position = index as f32 - (N - 1) as f32 / 2.0;
        let normalized = 2.0 * cutoff / rate;
        let sinc = if position == 0.0 {
            normalized
        } else {
            libm::sinf(pi * normalized * position) / (pi * position)
        };
        let angle = 2.0 * pi * index as f32 / (N - 1) as f32;
        let window = 0.42 - 0.5 * libm::cosf(angle) + 0.08 * libm::cosf(2.0 * angle);
        *value = sinc * window;
        sum += *value;
    }
    for value in &mut coefficients {
        *value /= sum;
    }
    coefficients
}

pub(crate) struct Fir<const N: usize> {
    coefficients: [f32; N],
    // Mirrored history makes each convolution contiguous across ring wrap.
    // Keep boundary checks out of the per-tap loop at broadcast-FM rates.
    samples: [[f32; N]; 2],
    next: usize,
}

impl<const N: usize> Fir<N> {
    pub(crate) fn new(cutoff: f32, rate: f32) -> Self {
        Self {
            coefficients: lowpass(cutoff, rate),
            samples: [[0.0; N]; 2],
            next: 0,
        }
    }

    pub(crate) fn push(&mut self, value: f32) {
        self.samples[0][self.next] = value;
        self.samples[1][self.next] = value;
        self.next += 1;
        if self.next == N {
            self.next = 0;
        }
    }

    pub(crate) fn output(&self) -> f32 {
        let samples = &self.samples.as_flattened()[self.next..self.next + N];
        let mut sum = symmetric_dot(samples, &self.coefficients);
        if N % 2 != 0 {
            sum += self.coefficients[N / 2] * samples[N / 2];
        }
        sum
    }
}

/// A shared loop with a runtime length avoids LLVM's large constant-length
/// unrolls, which spilled many history addresses to the Cortex-M33 stack.
#[inline(never)]
#[cfg_attr(target_arch = "arm", unsafe(link_section = ".data.ram_func"))]
fn symmetric_dot(samples: &[f32], coefficients: &[f32]) -> f32 {
    let count = core::hint::black_box(samples.len() / 2);
    let mut sum = 0.0;
    for ((older, newer), coefficient) in samples[..count]
        .iter()
        .zip(samples[samples.len() - count..].iter().rev())
        .zip(coefficients[..count].iter())
    {
        sum += coefficient * (newer + older);
    }
    sum
}
