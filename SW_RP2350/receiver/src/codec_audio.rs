//! Decode DRM access units with the separately built FDK implementation.

use alloc::vec::Vec;
use core::ffi::{c_int, c_void};
use core::ptr::NonNull;

const HALF_BAND: [i32; 9] = [23, -75, 172, -335, 593, -1005, 1713, -3242, 10350];

const HALF_BAND_PHASE_LEN: usize = 2 * HALF_BAND.len();

unsafe extern "C" {
    #[cfg(feature = "sbr")]
    fn mw_xhe_set_synthesis_divisor(handle: *mut c_void, divisor: c_int) -> c_int;
    #[cfg_attr(not(feature = "ffmpeg"), link_name = "mw_fdk_open")]
    fn receiver_codec_open(config: *mut u8, size: u32, speaker: c_int) -> *mut c_void;
    #[cfg_attr(not(feature = "ffmpeg"), link_name = "mw_fdk_close")]
    fn receiver_codec_close(handle: *mut c_void);
    #[cfg_attr(not(feature = "ffmpeg"), link_name = "mw_fdk_decode")]
    fn receiver_codec_decode(
        handle: *mut c_void,
        bytes: *mut u8,
        size: u32,
        pcm: *mut i16,
        capacity: c_int,
        channels: *mut c_int,
        rate: *mut c_int,
        speaker_channel: c_int,
    ) -> c_int;
}

pub struct Audio {
    handle: NonNull<c_void>,
    output: Vec<i16>,
    phase: u32,
    accum: i32,
    count: i32,
    rate: u32,
    half_band_history: [i16; 2 * HALF_BAND_PHASE_LEN],
    half_band_head: usize,
}

impl Audio {
    pub fn new(config: &[u8]) -> Option<Self> {
        let mut owned_config = Vec::new();
        owned_config.try_reserve_exact(config.len()).ok()?;
        owned_config.extend_from_slice(config);
        // SAFETY: FDK copies the configuration from the provided buffer.
        let handle = NonNull::new(unsafe {
            receiver_codec_open(owned_config.as_mut_ptr(), owned_config.len() as u32, 0)
        })?;
        let mut output = Vec::new();
        if output.try_reserve_exact(8192).is_err() {
            // SAFETY: This function owns the successfully opened handle.
            unsafe { receiver_codec_close(handle.as_ptr()) };
            return None;
        }
        output.resize(8192, 0);
        Some(Self {
            handle,
            output,
            phase: 0,
            accum: 0,
            count: 0,
            rate: 0,
            half_band_history: [0; 2 * HALF_BAND_PHASE_LEN],
            half_band_head: 0,
        })
    }

    pub fn set_synthesis_divisor(&mut self, divisor: u32) -> bool {
        // SAFETY: This audio task owns the live decoder handle.
        #[cfg(feature = "sbr")]
        return unsafe {
            mw_xhe_set_synthesis_divisor(self.handle.as_ptr(), divisor as c_int) != 0
        };
        #[cfg(not(feature = "sbr"))]
        {
            divisor == 1
        }
    }

    /// Return native-rate mono PCM directly at the nominal USB sample rate.
    pub fn decode_usb_mono<const RATE: u32>(&mut self, unit: &mut [u8]) -> Option<&[i16]> {
        let (count, channels) = self.decode_frame(unit)?;
        if channels == 1 && self.rate == RATE {
            return Some(&self.output[..count]);
        }
        let start = if self.rate < RATE {
            let expanded = (count * RATE as usize + self.phase as usize) / self.rate as usize;
            if expanded > self.output.len() {
                self.output
                    .try_reserve_exact(expanded - self.output.len())
                    .ok()?;
                self.output.resize(expanded, 0);
            }
            let length = count * channels;
            let start = self.output.len() - length;
            self.output.copy_within(..length, start);
            start
        } else {
            0
        };
        if RATE == 48_000 && self.rate == 24_000 && channels == 1 {
            self.interpolate_2x(start, count);
            return Some(&self.output[..count * 2]);
        }
        let mut written = 0;
        self.resample_frame_at::<RATE>(start, count, channels, |audio, sample| {
            audio.output[written] = sample;
            written += 1;
        });
        Some(&self.output[..written])
    }

    fn interpolate_2x(&mut self, start: usize, count: usize) {
        // Use the receiver's 35-tap Q15 half-band filter as two phases.
        // The odd phase is the delayed input; the even phase needs nine MACs.
        for i in 0..count {
            let sample = self.output[start + i];
            let head = self.half_band_head;
            self.half_band_history[head] = sample;
            self.half_band_history[head + HALF_BAND_PHASE_LEN] = sample;
            self.half_band_head = (head + 1) % HALF_BAND_PHASE_LEN;
            let history = &self.half_band_history[self.half_band_head..][..HALF_BAND_PHASE_LEN];
            let mut sum = 0;
            for (tap, gain) in HALF_BAND.iter().enumerate() {
                let symmetric = HALF_BAND_PHASE_LEN - 1 - tap;
                sum += (i32::from(history[tap]) + i32::from(history[symmetric])) * gain;
            }
            let rounded = (sum + (1 << 13)) >> 14;
            self.output[2 * i] = rounded.clamp(i32::from(i16::MIN), i32::from(i16::MAX)) as i16;
            self.output[2 * i + 1] = history[HALF_BAND_PHASE_LEN / 2];
        }
    }

    fn decode_frame(&mut self, unit: &mut [u8]) -> Option<(usize, usize)> {
        let mut channels = 0;
        let mut rate = 0;
        // SAFETY: The instance is live and the supplied PCM/access-unit slices
        // remain valid for the duration of the call.
        let count = unsafe {
            receiver_codec_decode(
                self.handle.as_ptr(),
                unit.as_mut_ptr(),
                unit.len() as u32,
                self.output.as_mut_ptr(),
                8192,
                &mut channels,
                &mut rate,
                -1,
            )
        };
        if count <= 0
            || channels <= 0
            || count > self.output.len() as c_int / channels
            || !(8000..=96000).contains(&rate)
        {
            return None;
        }
        if self.rate != rate as u32 {
            self.half_band_history.fill(0);
            self.half_band_head = 0;
            self.rate = rate as u32;
            self.phase = 0;
            self.accum = 0;
            self.count = 0;
        }
        Some((count as usize, channels as usize))
    }

    fn resample_frame_at<const RATE: u32>(
        &mut self,
        start: usize,
        count: usize,
        channels: usize,
        mut pcm: impl FnMut(&mut Self, i16),
    ) {
        for index in (start..start + count * channels).step_by(channels) {
            let left = i32::from(self.output[index]);
            let sample = if channels == 1 {
                left
            } else {
                let right = i32::from(self.output[index + 1]);
                (left + right) / 2
            };
            self.resample::<RATE>(sample, &mut pcm);
        }
    }

    #[inline]
    fn resample<const RATE: u32>(&mut self, sample: i32, pcm: &mut impl FnMut(&mut Self, i16)) {
        if self.rate < RATE {
            // A 9.6 kHz USAC core yields five speaker samples for every four
            // decoded samples. Carry the last sample across frame boundaries.
            let previous = self.accum;
            self.accum = sample;
            self.phase += RATE;
            while self.phase >= self.rate {
                self.phase -= self.rate;
                let back = self.phase as i32;
                pcm(
                    self,
                    ((previous * back + sample * (RATE as i32 - back)) / RATE as i32) as i16,
                );
            }
            return;
        }
        self.accum += sample;
        self.count += 1;
        self.phase += RATE;
        if self.phase >= self.rate {
            let out = (self.accum / self.count) as i16;
            self.phase -= self.rate;
            pcm(self, out);
            self.accum = 0;
            self.count = 0;
        }
    }
}

impl Drop for Audio {
    fn drop(&mut self) {
        // SAFETY: Audio owns its handle and closes it exactly once.
        unsafe { receiver_codec_close(self.handle.as_ptr()) };
    }
}
