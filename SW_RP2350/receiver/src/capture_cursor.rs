use crate::CaptureError;

/// Tracks a DMA circular write cursor. Hardware must be sampled more often
/// than one ring revolution; violation means unknown loss and stops capture.
pub struct RingCursor {
    pub consumed: u64,
    pub produced: u64,
    previous: usize,
    ring_words: usize,
}

impl RingCursor {
    pub fn new(ring_words: usize) -> Self {
        assert!(ring_words.is_power_of_two());
        Self {
            consumed: 0,
            produced: 0,
            previous: 0,
            ring_words,
        }
    }

    pub fn update(
        &mut self,
        position: usize,
        elapsed_us: u64,
        max_rate: u32,
    ) -> Result<(), CaptureError> {
        if position >= self.ring_words
            || elapsed_us * u64::from(max_rate) >= self.ring_words as u64 * 1_000_000
        {
            return Err(CaptureError::Capture);
        }
        let delta = position.wrapping_sub(self.previous) & (self.ring_words - 1);
        self.produced += delta as u64;
        self.previous = position;
        if self.produced - self.consumed >= self.ring_words as u64 {
            return Err(CaptureError::Capture);
        }
        Ok(())
    }

    pub fn available(&self) -> usize {
        (self.produced - self.consumed) as usize
    }
}
