//! Hand one synchronous SBR synthesis job to the idle DRM receive core.
use core::{
    cell::UnsafeCell,
    ffi::{c_int, c_void},
    mem::MaybeUninit,
    sync::atomic::{AtomicU32, Ordering},
};
use embassy_rp::pac;

const IDLE: u32 = 0;
const READY: u32 = 1;
const RUNNING: u32 = 2;
const DONE: u32 = 3;
// A half-rate job took about 6.4 ms on Core 1 and 10-20 ms on Core 0
// during reception. Give the worker time to finish its current I/Q block.
const CLAIM_TIMEOUT_US: u32 = 4_000;
const MAX_QUEUED_IQ: u32 = 24;

#[derive(Clone, Copy)]
struct Job {
    run: unsafe extern "C" fn(*mut c_void),
    context: *mut c_void,
    posted_us: u32,
}

struct Slot(UnsafeCell<MaybeUninit<Job>>);

// SAFETY: Core 0 owns the slot while idle. Core 1 reads it only after an
// acquire claim and publishes completion before Core 0 can reuse the slot.
unsafe impl Sync for Slot {}

static SLOT: Slot = Slot(UnsafeCell::new(MaybeUninit::uninit()));
static STATE: AtomicU32 = AtomicU32::new(IDLE);
static LOCAL: AtomicU32 = AtomicU32::new(0);
static REMOTE: AtomicU32 = AtomicU32::new(0);
static LOCAL_US: AtomicU32 = AtomicU32::new(0);
static REMOTE_US: AtomicU32 = AtomicU32::new(0);
static CLAIM_US: AtomicU32 = AtomicU32::new(0);

pub fn stats() -> (u32, u32, u32, u32, u32) {
    (
        LOCAL.load(Ordering::Relaxed),
        REMOTE.load(Ordering::Relaxed),
        LOCAL_US.load(Ordering::Relaxed),
        REMOTE_US.load(Ordering::Relaxed),
        CLAIM_US.load(Ordering::Relaxed),
    )
}

/// Called by the sole FFmpeg owner. Its stack frame and borrowed codec
/// buffers remain valid until this call returns, including after a claim.
#[unsafe(no_mangle)]
extern "C" fn mw_qmf_try_run(
    run: unsafe extern "C" fn(*mut c_void),
    context: *mut c_void,
) -> c_int {
    if pac::SIO.cpuid().read() != 0 || STATE.load(Ordering::Acquire) != IDLE {
        return 0;
    }
    let posted_us = pac::TIMER0.timerawl().read();
    // SAFETY: Core 0 is the only caller and owns the idle slot.
    unsafe {
        (*SLOT.0.get()).write(Job {
            run,
            context,
            posted_us,
        })
    };
    STATE.store(READY, Ordering::Release);
    cortex_m::asm::sev();

    while STATE.load(Ordering::Acquire) == READY {
        if pac::TIMER0.timerawl().read().wrapping_sub(posted_us) >= CLAIM_TIMEOUT_US
            && STATE
                .compare_exchange(READY, IDLE, Ordering::AcqRel, Ordering::Acquire)
                .is_ok()
        {
            let started = pac::TIMER0.timerawl().read();
            // SAFETY: Core 0 withdrew the job before Core 1 could claim it.
            unsafe { run(context) };
            LOCAL_US.store(
                pac::TIMER0.timerawl().read().wrapping_sub(started),
                Ordering::Relaxed,
            );
            LOCAL.fetch_add(1, Ordering::Relaxed);
            return 1;
        }
        core::hint::spin_loop();
    }
    while STATE.load(Ordering::Acquire) != DONE {
        super::cpu_load::audio_wait();
    }
    STATE.store(IDLE, Ordering::Release);
    1
}

pub fn run_if_pending(iq_pending: u32) -> bool {
    if iq_pending > MAX_QUEUED_IQ
        || STATE.load(Ordering::Relaxed) != READY
        || STATE
            .compare_exchange(READY, RUNNING, Ordering::Acquire, Ordering::Relaxed)
            .is_err()
    {
        return false;
    }
    // SAFETY: The acquire claim published a live job. The calling core
    // waits for this execution before accessing the codec or its buffers.
    let started = pac::TIMER0.timerawl().read();
    unsafe {
        let Job {
            run,
            context,
            posted_us,
        } = (*SLOT.0.get()).assume_init();
        CLAIM_US.store(started.wrapping_sub(posted_us), Ordering::Relaxed);
        run(context);
    }
    REMOTE_US.store(
        pac::TIMER0.timerawl().read().wrapping_sub(started),
        Ordering::Relaxed,
    );
    REMOTE.fetch_add(1, Ordering::Relaxed);
    STATE.store(DONE, Ordering::Release);
    cortex_m::asm::sev();
    true
}
