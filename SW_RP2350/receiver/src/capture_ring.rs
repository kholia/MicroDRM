//! Single-producer, single-consumer I/Q handoff between capture and DRM.
use core::sync::atomic::{AtomicU32, Ordering};

pub(super) struct CaptureRing {
    mask: AtomicU32,
    write: AtomicU32,
    read: AtomicU32,
}

impl CaptureRing {
    pub(super) const fn new(capacity: u32) -> Self {
        assert!(capacity.is_power_of_two());
        Self {
            mask: AtomicU32::new(capacity - 1),
            write: AtomicU32::new(0),
            read: AtomicU32::new(0),
        }
    }

    /// Set the size at startup before any I/Q buffers are allocated.
    pub(super) fn set_capacity(&self, capacity: u32) {
        assert!(capacity.is_power_of_two());
        self.mask.store(capacity - 1, Ordering::Relaxed);
    }

    pub(super) fn capacity(&self) -> u32 {
        self.mask.load(Ordering::Relaxed) + 1
    }

    pub(super) fn discard_pending(&self) {
        self.read
            .store(self.write.load(Ordering::Relaxed), Ordering::Relaxed);
    }

    pub(super) fn pending(&self) -> u32 {
        let read = self.read.load(Ordering::Acquire);
        self.write
            .load(Ordering::Acquire)
            .wrapping_sub(read)
            .min(self.capacity())
    }

    pub(super) fn writable<T>(&self, base: *mut T) -> Option<(u32, *mut T)> {
        let write = self.write.load(Ordering::Relaxed);
        let mask = self.mask.load(Ordering::Relaxed);
        if base.is_null() || write.wrapping_sub(self.read.load(Ordering::Acquire)) > mask {
            return None;
        }
        // SAFETY: Startup reserved this ring. Only the capture task writes
        // and the consumer previously released this slot.
        Some((write, unsafe { base.add((write & mask) as usize) }))
    }

    pub(super) fn publish(&self, write: u32) {
        self.write.store(write.wrapping_add(1), Ordering::Release);
    }

    fn front_order<T>(&self, base: *mut T, order: impl FnOnce(&T) -> u32) -> Option<u32> {
        let read = self.read.load(Ordering::Relaxed);
        if read == self.write.load(Ordering::Acquire) {
            return None;
        }
        // Only the consumer releases this slot. The write index publishes
        // the complete record before the consumer can see its order.
        Some(order(unsafe {
            &*base.add((read & self.mask.load(Ordering::Relaxed)) as usize)
        }))
    }

    pub(super) fn consume<T, R>(&self, base: *mut T, process: impl FnOnce(&T) -> R) -> Option<R> {
        let read = self.read.load(Ordering::Relaxed);
        if read == self.write.load(Ordering::Acquire) {
            return None;
        }
        // SAFETY: Only the decoder core reads. The producer published a
        // complete block and cannot overwrite it until the release below.
        let result =
            process(unsafe { &*base.add((read & self.mask.load(Ordering::Relaxed)) as usize) });
        self.read.store(read.wrapping_add(1), Ordering::Release);
        Some(result)
    }

    pub(super) fn take<T: Copy>(&self, base: *mut T) -> Option<T> {
        self.consume(base, |block| *block)
    }
}

pub(super) fn capture_in_spill<T>(
    fast_ring: &CaptureRing,
    fast: *mut T,
    spill_ring: &CaptureRing,
    spill: *mut T,
    order: impl Fn(&T) -> u32,
) -> bool {
    let mut first = fast_ring.front_order(fast, &order);
    let mut second = spill_ring.front_order(spill, &order);
    // The other queue may have published an earlier block between the
    // two checks. An acquire of the later block makes it visible.
    if first.is_none() && second.is_some() {
        first = fast_ring.front_order(fast, &order);
    } else if first.is_some() && second.is_none() {
        second = spill_ring.front_order(spill, &order);
    }
    match (first, second) {
        (None, Some(_)) => true,
        // At most the capacity of the two rings can separate the heads.
        (Some(a), Some(b)) => (a.wrapping_sub(b) as i32) > 0,
        _ => false,
    }
}
