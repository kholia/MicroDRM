//! Account for executor and decoder work using the shared microsecond timer.
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use embassy_rp::pac;
use embassy_time::Timer;

// Bit 0 of the same doorbell interrupt is reserved for flash writes.
pub const WORKER_DOORBELL: u8 = 1 << 1;
static REQUEST: AtomicU32 = AtomicU32::new(0);
static RESPONSE: AtomicU32 = AtomicU32::new(0);
static WORKER_TIME_US: AtomicU32 = AtomicU32::new(0);
static WORKER_BUSY_US: AtomicU32 = AtomicU32::new(0);
static CORE0_READY: AtomicBool = AtomicBool::new(false);
static CORE0: Activity = Activity::new();
static WORKER: Activity = Activity::new();

// Each instance is updated and snapshotted on its own core. Briefly mask
// local interrupts to keep nested polls, and doorbell samples, consistent.
struct Activity {
    depth: AtomicU32,
    start_us: AtomicU32,
    busy_us: AtomicU32,
}

impl Activity {
    const fn new() -> Self {
        Self {
            depth: AtomicU32::new(0),
            start_us: AtomicU32::new(0),
            busy_us: AtomicU32::new(0),
        }
    }

    fn enter(&self) {
        cortex_m::interrupt::free(|_| {
            let depth = self.depth.load(Ordering::Relaxed);
            if depth == 0 {
                self.start_us.store(now_us(), Ordering::Relaxed);
            }
            self.depth.store(depth + 1, Ordering::Relaxed);
        });
    }

    fn leave(&self) {
        cortex_m::interrupt::free(|_| {
            let depth = self.depth.load(Ordering::Relaxed);
            if depth == 1 {
                self.busy_us
                    .store(self.snapshot_at(now_us()), Ordering::Relaxed);
            }
            self.depth.store(depth - 1, Ordering::Relaxed);
        });
    }

    fn snapshot_at(&self, time_us: u32) -> u32 {
        let busy = self.busy_us.load(Ordering::Relaxed);
        if self.depth.load(Ordering::Relaxed) == 0 {
            busy
        } else {
            let elapsed = time_us.wrapping_sub(self.start_us.load(Ordering::Relaxed));
            busy.wrapping_add(elapsed)
        }
    }

    fn snapshot(&self) -> Snapshot {
        cortex_m::interrupt::free(|_| {
            let time_us = now_us();
            Snapshot {
                time_us,
                busy_us: self.snapshot_at(time_us),
            }
        })
    }
}

fn now_us() -> u32 {
    pac::TIMER0.timerawl().read()
}

pub fn start_core0() {
    // The initial executor poll began before the system timer was ready.
    CORE0.enter();
    CORE0_READY.store(true, Ordering::Relaxed);
}

// The thread executor and both SWI executors run on core 0. Use the outer
// interval when an interrupt executor preempts a poll already in progress.
#[unsafe(no_mangle)]
fn _embassy_trace_poll_start(_: u32) {
    if CORE0_READY.load(Ordering::Relaxed) {
        CORE0.enter();
    }
}

#[unsafe(no_mangle)]
fn _embassy_trace_executor_idle(_: u32) {
    if CORE0_READY.load(Ordering::Relaxed) {
        CORE0.leave();
    }
}

#[unsafe(no_mangle)]
fn _embassy_trace_task_new(_: u32, _: u32) {}
#[unsafe(no_mangle)]
fn _embassy_trace_task_end(_: u32, _: u32) {}
#[unsafe(no_mangle)]
fn _embassy_trace_task_exec_begin(_: u32, _: u32) {}
#[unsafe(no_mangle)]
fn _embassy_trace_task_exec_end(_: u32, _: u32) {}
#[unsafe(no_mangle)]
fn _embassy_trace_task_ready_begin(_: u32, _: u32) {}

pub fn start_worker() {
    WORKER.enter();
}

pub fn worker_wait() {
    WORKER.leave();
    cortex_m::asm::wfe();
    WORKER.enter();
}

#[cfg(feature = "split-sbr")]
pub fn audio_wait() {
    CORE0.leave();
    cortex_m::asm::wfe();
    CORE0.enter();
}

#[derive(Clone, Copy)]
struct Snapshot {
    time_us: u32,
    busy_us: u32,
}

impl Snapshot {
    fn busy_permille(self, previous: Self) -> Option<u16> {
        let elapsed_us = u64::from(self.time_us.wrapping_sub(previous.time_us));
        // An apparent window this long indicates a backward timer reading.
        if elapsed_us == 0 || elapsed_us > u64::from(u32::MAX) / 2 {
            return None;
        }
        let active = u64::from(self.busy_us.wrapping_sub(previous.busy_us)).min(elapsed_us);
        Some(((active * 1000 + elapsed_us / 2) / elapsed_us) as u16)
    }
}

pub fn sample_worker() {
    let request = REQUEST.load(Ordering::Acquire);
    let sample = WORKER.snapshot();
    WORKER_TIME_US.store(sample.time_us, Ordering::Relaxed);
    WORKER_BUSY_US.store(sample.busy_us, Ordering::Relaxed);
    RESPONSE.store(request, Ordering::Release);
}

#[derive(Default)]
pub struct Sampler {
    previous: [Option<Snapshot>; 2],
}

impl Sampler {
    pub async fn read(&mut self) -> [Option<u16>; 2] {
        let core0 = CORE0.snapshot();
        let request = REQUEST.fetch_add(1, Ordering::AcqRel).wrapping_add(1);
        pac::SIO
            .doorbell_out_set()
            .write(|w| w.set_doorbell_out_set(WORKER_DOORBELL));
        Timer::after_millis(1).await;
        let core1 = (RESPONSE.load(Ordering::Acquire) == request).then(|| Snapshot {
            time_us: WORKER_TIME_US.load(Ordering::Relaxed),
            busy_us: WORKER_BUSY_US.load(Ordering::Relaxed),
        });
        let mut busy = [None; 2];
        for (core, sample) in [Some(core0), core1].into_iter().enumerate() {
            busy[core] = sample
                .zip(self.previous[core])
                .and_then(|(current, previous)| current.busy_permille(previous));
            self.previous[core] = sample;
        }
        busy
    }
}
