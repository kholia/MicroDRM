#[path = "../src/capture_ring.rs"]
mod capture_ring;

use capture_ring::{CaptureRing, capture_in_spill};

#[test]
fn uses_the_detected_spill_capacity_across_wraps() {
    for capacity in [256, 2048] {
        let ring = CaptureRing::new(2048);
        ring.set_capacity(capacity);
        let mut samples = vec![0u32; capacity as usize];
        let base = samples.as_mut_ptr();
        for expected in [0..capacity, capacity..capacity * 2] {
            for sample in expected.clone() {
                let (write, slot) = ring.writable(base).unwrap();
                // SAFETY: The ring capacity matches the backing allocation.
                unsafe { slot.write(sample) };
                ring.publish(write);
            }
            assert_eq!(ring.pending(), capacity);
            assert!(ring.writable(base).is_none());
            for sample in expected {
                assert_eq!(ring.take(base), Some(sample));
            }
            assert_eq!(ring.take(base), None);
        }
    }
}

#[test]
fn reads_older_spill_before_newer_fast_records_after_retune() {
    let fast = CaptureRing::new(128);
    let spill = CaptureRing::new(2048);
    spill.set_capacity(256);
    let mut fast_samples = [0u32; 128];
    let mut spill_samples = [0u32; 256];
    let fast_base = fast_samples.as_mut_ptr();
    let spill_base = spill_samples.as_mut_ptr();

    for (ring, base) in [(&fast, fast_base), (&spill, spill_base)] {
        let (write, slot) = ring.writable(base).unwrap();
        // SAFETY: Both rings have backing for every slot.
        unsafe { slot.write(25) };
        ring.publish(write);
        ring.discard_pending();
        assert_eq!(ring.pending(), 0);
    }
    for (ring, base, sample) in [(&spill, spill_base, u32::MAX), (&fast, fast_base, 0)] {
        let (write, slot) = ring.writable(base).unwrap();
        // SAFETY: Both rings have backing for every slot.
        unsafe { slot.write(sample) };
        ring.publish(write);
    }
    assert!(capture_in_spill(
        &fast,
        fast_base,
        &spill,
        spill_base,
        |&sample| sample
    ));
    assert_eq!(spill.take(spill_base), Some(u32::MAX));
    assert!(!capture_in_spill(
        &fast,
        fast_base,
        &spill,
        spill_base,
        |&sample| sample
    ));
    assert_eq!(fast.take(fast_base), Some(0));
}
