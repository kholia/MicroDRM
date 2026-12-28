//! DMA handoff, decoder memory and USB playback for the headless DRM30 receiver.
#[cfg(feature = "audio")]
use alloc::collections::VecDeque;
use alloc::vec::Vec;
use core::{
    alloc::{GlobalAlloc, Layout},
    cell::RefCell,
    marker::PhantomData,
    mem::MaybeUninit,
    ops::Range,
    ptr::{NonNull, null_mut},
    sync::atomic::{AtomicBool, AtomicPtr, AtomicU32, AtomicUsize, Ordering},
};
use decdrm_embedded_core::fec::BitMetric;
use embassy_sync::blocking_mutex::{Mutex, raw::CriticalSectionRawMutex};
use linked_list_allocator::Heap;

use crate::{
    CaptureError, DECODER_COMMAND, DECODER_MASK, DecoderKind,
    capture_ring::{CaptureRing, capture_in_spill},
    demod::{Decoder, Status},
};

struct Storage {
    fast: Heap,
    sram_end: usize,
    bulk: Heap,
    bulk_peak: usize,
    psram_total: usize,
    psram_static_bytes: usize,
    bulk_base: usize,
    receive: Heap,
    receive_range: Range<usize>,
}

const FAST_HEAP_BYTES: usize = 90 * 1024;

pub fn workspace_end() -> usize {
    critical_section::with(|cs| {
        let mut heap = HEAP.0.borrow_ref_mut(cs);
        if heap.fast.size() == 0 {
            let bytes = FAST_HEAP_BYTES - IQ_BYTES;
            // SAFETY: This upper region is excluded from the decoder workspace.
            let base = (heap.sram_end - bytes) as *mut u8;
            unsafe {
                heap.fast.init(base, bytes);
            }
        }
        heap.fast.bottom().addr()
    })
}

impl Storage {
    fn alloc_bulk(&mut self, layout: Layout) -> Option<NonNull<u8>> {
        let ptr = self.bulk.allocate_first_fit(layout).ok()?;
        self.bulk_peak = self.bulk_peak.max(self.bulk.used());
        Some(ptr)
    }
}

pub(super) struct PsramStats {
    pub used: usize,
    pub peak: usize,
    pub total: usize,
    pub free: usize,
    pub reserved: usize,
    pub tables: usize,
}

/// Heap occupancy is updated under the allocator lock on both cores.
pub(super) fn usb_psram_stats() -> Option<PsramStats> {
    critical_section::with(|cs| {
        let heap = HEAP.0.borrow_ref(cs);
        let capacity = heap.bulk.size();
        (capacity != 0).then(|| PsramStats {
            used: heap.bulk.used() + heap.psram_static_bytes,
            peak: heap.bulk_peak + heap.psram_static_bytes,
            total: heap.psram_total,
            free: heap.bulk.free(),
            reserved: heap.psram_total - capacity,
            tables: heap.psram_static_bytes,
        })
    })
}

struct PsramHeap(critical_section::Mutex<RefCell<Storage>>);
#[global_allocator]
static HEAP: PsramHeap = PsramHeap(critical_section::Mutex::new(RefCell::new(Storage {
    fast: Heap::empty(),
    sram_end: 0,
    bulk: Heap::empty(),
    bulk_peak: 0,
    psram_total: 0,
    psram_static_bytes: 0,
    bulk_base: crate::memory::PSRAM_BASE,
    receive: Heap::empty(),
    receive_range: 0..0,
})));

// SAFETY: A cross-core critical section protects all exclusive heap regions.
unsafe impl GlobalAlloc for PsramHeap {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        critical_section::with(|cs| {
            let mut heap = self.0.borrow_ref_mut(cs);
            let mode = crate::drm_capture();
            let has_receive_heap =
                !heap.receive_range.is_empty() && embassy_rp::pac::SIO.cpuid().read() == 1;
            let wide = mode == Some(DecoderKind::DrmA);
            let hf_bulk = has_receive_heap && layout.size() > if wide { 6144 } else { 10 * 1024 };
            // Keep wide acquisition's individual 3072-point search buffers in SRAM.
            const FFT_BYTES: usize = 3072 * size_of::<(f32, f32)>();
            let search_buffer =
                wide && (FFT_BYTES..=FFT_BYTES + 2 * size_of::<usize>()).contains(&layout.size());
            if has_receive_heap
                && (!hf_bulk || search_buffer)
                && let Ok(ptr) = heap.receive.allocate_first_fit(layout)
            {
                return ptr.as_ptr();
            }
            if mode.is_some()
                && !hf_bulk
                && heap.fast.size() != 0
                && layout.size() <= FFT_BYTES + 16
                && let Ok(ptr) = heap.fast.allocate_first_fit(layout)
            {
                return ptr.as_ptr();
            }
            heap.alloc_bulk(layout).map_or(null_mut(), NonNull::as_ptr)
        })
    }

    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        if let Some(ptr) = NonNull::new(ptr) {
            critical_section::with(|cs| {
                let mut heap = self.0.borrow_ref_mut(cs);
                let psram = heap.bulk_base..heap.bulk_base + heap.bulk.size();
                let address = ptr.as_ptr().addr();
                let owner = if heap.receive_range.contains(&address) {
                    &mut heap.receive
                } else if psram.contains(&address) {
                    &mut heap.bulk
                } else {
                    &mut heap.fast
                };
                // SAFETY: The global allocator receives allocations it returned for this layout.
                unsafe { owner.deallocate(ptr, layout) };
            });
        }
    }
}

/// Loans the unused part of the decoder workspace to core 1's heap for a
/// digital receive session. Its decoder and owned results are dropped first.
struct ReceiveSram<'a> {
    _workspace: PhantomData<&'a mut [MaybeUninit<u64>]>,
}

impl<'a> ReceiveSram<'a> {
    fn borrow(memory: &'a mut [MaybeUninit<u64>]) -> Option<Self> {
        if memory.len() < 4 {
            return None;
        }
        let base = memory.as_mut_ptr().cast::<u8>();
        let bytes = size_of_val(memory);
        critical_section::with(|cs| {
            let mut storage = HEAP.0.borrow_ref_mut(cs);
            assert!(storage.receive_range.is_empty());
            // SAFETY: The decoder owns this aligned SRAM until the lease drops.
            unsafe { storage.receive.init(base, bytes) };
            storage.receive_range = base.addr()..base.addr() + bytes;
        });
        Some(Self {
            _workspace: PhantomData,
        })
    }
}

impl Drop for ReceiveSram<'_> {
    fn drop(&mut self) {
        critical_section::with(|cs| {
            let mut storage = HEAP.0.borrow_ref_mut(cs);
            assert_eq!(storage.receive.used(), 0);
            storage.receive = Heap::empty();
            storage.receive_range = 0..0;
        });
    }
}

pub fn init(base: usize, total: usize, reserved: usize, psram_static_bytes: usize) {
    let bulk_base = base + reserved;
    // SAFETY: Startup verified this window. The reserved range is exclusive
    // to the allocator and this method runs once, before starting core 1.
    critical_section::with(|cs| unsafe {
        let mut heap = HEAP.0.borrow_ref_mut(cs);
        heap.sram_end = (&raw const crate::__decoder_workspace_end).addr();
        heap.bulk_base = bulk_base;
        heap.psram_total = total;
        heap.psram_static_bytes = psram_static_bytes;
        heap.bulk.init(bulk_base as *mut u8, total - reserved);
    });
    if total == MIN_PSRAM_BYTES as usize {
        IQ_SPILL.set_capacity(COMPACT_SPILL_BLOCKS);
    }
    defmt::info!("DRM PSRAM heap at {:x}", bulk_base);
}

pub const MIN_PSRAM_BYTES: u32 = 2 * 1024 * 1024;
pub const HF_CAPTURE_RATE: u32 = 24_000;
pub const HF_WIDE_CAPTURE_RATE: u32 = 48_000;
const IQ_SAMPLES: usize = 64;

#[derive(Clone, Copy)]
#[repr(C)]
pub struct Iq {
    pub generation: u32,
    order: u32,
    pub index: u64,
    pub samples: [(i16, i16); IQ_SAMPLES],
}

// 63-tap Kaiser half-band filter (beta 6.2), from the CMX918's 24 ksps
// stream to 12 ksps. On a centred 10 kHz channel the edge loss is below
// 0.01 dB and the first images at ±7 kHz are rejected by more than 80 dB.
// Only the 16 symmetric Q15 tap pairs and the centre are nonzero.
#[unsafe(link_section = ".data.drm_hf_taps")]
static HF_HALF_BAND: [i16; 16] = [
    -4, 12, -24, 44, -73, 113, -169, 244, -344, 477, -656, 908, -1287, 1937, -3385, 10400,
];

pub(super) struct HfInput {
    // Every other tap is zero except the centre, 15 pairs behind the input.
    even: [(i16, i16); 16],
    odd: [u32; 32],
    head: usize,
}

impl HfInput {
    pub(super) fn new() -> Self {
        Self {
            even: [(0, 0); 16],
            odd: [0; 32],
            head: 0,
        }
    }

    fn decimate(&mut self, samples: &[(i16, i16); IQ_SAMPLES], output: &mut [f32]) {
        for (pair, converted) in samples.chunks_exact(2).zip(output.chunks_exact_mut(2)) {
            let (sum_i, sum_q) = self.filter_pair(pair);
            const Q30: f32 = 1.0 / (1 << 30) as f32;
            converted[0] = sum_i as f32 * Q30;
            converted[1] = sum_q as f32 * Q30;
        }
    }

    #[inline(never)]
    #[unsafe(link_section = ".data.drm_hf_pair")]
    fn filter_pair(&mut self, pair: &[(i16, i16)]) -> (i32, i32) {
        let head = self.head;
        self.even[head & 15] = pair[0];
        self.odd[head] = u32::from(pair[1].0 as u16) | ((pair[1].1 as u32) << 16);
        self.head = (head + 1) & 31;
        let (i, q) = self.even[self.head & 15];
        let (mut sum_i, mut sum_q) = (i32::from(i) * 16384, i32::from(q) * 16384);
        // Read symmetric complex samples as packed I/Q. Two signed
        // halfword MACs per word avoid overflowing a 16-bit pair sum.
        // SAFETY: index registers wrap within odd[0..32], and each
        // iteration reads one of the 16 taps. Only registers are modified.
        unsafe {
            core::arch::asm!(
                ".cpu cortex-m33",
                "2:",
                "ldrh {tap}, [{coeff}], #2",
                "ldr {a}, [{samples}, {left}, lsl #2]",
                "ldr {b}, [{samples}, {right}, lsl #2]",
                "smlabb {i}, {a}, {tap}, {i}",
                "smlatb {q}, {a}, {tap}, {q}",
                "smlabb {i}, {b}, {tap}, {i}",
                "smlatb {q}, {b}, {tap}, {q}",
                "add {left}, #1",
                "sub {right}, #1",
                "and {left}, #31",
                "and {right}, #31",
                "subs {count}, #1",
                "bne 2b",
                coeff = inout(reg) HF_HALF_BAND.as_ptr() => _,
                samples = in(reg) self.odd.as_ptr(),
                left = inout(reg) self.head => _,
                right = inout(reg) head => _,
                count = inout(reg) HF_HALF_BAND.len() => _,
                i = inout(reg) sum_i,
                q = inout(reg) sum_q,
                tap = out(reg) _, a = out(reg) _, b = out(reg) _,
                options(nostack, readonly),
            );
        }
        (sum_i, sum_q)
    }
}

const IQ_BLOCKS: u32 = 128;
const SPILL_BLOCKS: u32 = 2048;
const COMPACT_SPILL_BLOCKS: u32 = 256;
static IQ_ORDER: AtomicU32 = AtomicU32::new(0);
const IQ_BYTES: usize = IQ_BLOCKS as usize * size_of::<Iq>();
const _: () = assert!(IQ_BYTES < FAST_HEAP_BYTES);
const _: () = assert!(core::mem::align_of::<Iq>() <= core::mem::align_of::<u64>());
static CAPTURE_READY: AtomicU32 = AtomicU32::new(0);
static USB_DRM_BLOCKS: AtomicU32 = AtomicU32::new(0);
static USB_DRM_FRAMES: [AtomicU32; 3] = [const { AtomicU32::new(0) }; 3];

pub fn usb_rx_stats() -> [u32; 6] {
    let [fac, sdc, msc] = USB_DRM_FRAMES
        .each_ref()
        .map(|count| count.load(Ordering::Relaxed));
    [
        CAPTURE_READY.load(Ordering::Relaxed),
        IQ.pending() + IQ_SPILL.pending(),
        USB_DRM_BLOCKS.load(Ordering::Relaxed),
        fac,
        sdc,
        msc,
    ]
}
static FAST_RING: AtomicPtr<u8> = AtomicPtr::new(null_mut());
static SPILL_BASE: AtomicUsize = AtomicUsize::new(0);
static IQ: CaptureRing = CaptureRing::new(IQ_BLOCKS);
static IQ_SPILL: CaptureRing = CaptureRing::new(SPILL_BLOCKS);

#[cfg(feature = "audio")]
fn compact_psram() -> bool {
    critical_section::with(|cs| HEAP.0.borrow_ref(cs).psram_total == MIN_PSRAM_BYTES as usize)
}

fn psram_vec<T>(capacity: usize) -> Option<Vec<T>> {
    if capacity == 0 {
        return Some(Vec::new());
    }
    let layout = Layout::array::<T>(capacity).ok()?;
    let memory = critical_section::with(|cs| HEAP.0.borrow_ref_mut(cs).alloc_bulk(layout))?;
    // SAFETY: Allocation came from the global allocator's persistent PSRAM
    // region with the layout Vec uses. The session SRAM lease can now end
    // independently of the file writer on core 0.
    Some(unsafe { Vec::from_raw_parts(memory.as_ptr().cast(), 0, capacity) })
}

#[inline(never)]
pub fn with_capture(
    command: u32,
    memory: &mut [MaybeUninit<u64>],
    run: impl FnOnce(&mut [MaybeUninit<u64>]),
) -> bool {
    // Keep sequential capture rings in PSRAM, leaving the full session
    // workspace for random accesses during demapping and decoding.
    let Some(mut ring) = psram_vec::<u64>(IQ_BYTES.div_ceil(8)) else {
        return false;
    };
    let spill_bytes = IQ_SPILL.capacity() as usize * size_of::<Iq>();
    let Some(mut spill) = psram_vec::<MaybeUninit<u64>>(spill_bytes.div_ceil(8)) else {
        return false;
    };
    #[cfg(feature = "audio")]
    let _audio_queue = {
        // Give the codec room for the burst as I/Q catches up after a stall.
        let units = if compact_psram() { 48 } else { 192 };
        psram_vec::<AccessUnit>(units).map(|backing| {
            UNITS.lock(|queue| *queue.borrow_mut() = backing.into());
            AudioQueueLease
        })
    };
    IQ.discard_pending();
    IQ_SPILL.discard_pending();
    FAST_RING.store(ring.as_mut_ptr().cast(), Ordering::Relaxed);
    SPILL_BASE.store(spill.as_mut_ptr().addr(), Ordering::Relaxed);
    USB_DRM_BLOCKS.store(0, Ordering::Relaxed);
    for count in &USB_DRM_FRAMES {
        count.store(0, Ordering::Relaxed);
    }
    CAPTURE_READY.store(command, Ordering::Release);
    run(memory);
    CAPTURE_READY.store(0, Ordering::Release);
    let _writer = loop {
        if let Some(lease) = CaptureLease::try_lock() {
            break lease;
        }
        core::hint::spin_loop();
    };
    FAST_RING.store(null_mut(), Ordering::Relaxed);
    SPILL_BASE.store(0, Ordering::Relaxed);
    true
}

pub fn accepting_iq(generation: u32) -> bool {
    CAPTURE_READY.load(Ordering::Acquire) == generation
}

static CAPTURE_LEASE: AtomicBool = AtomicBool::new(false);

struct CaptureLease;

impl CaptureLease {
    fn try_lock() -> Option<Self> {
        CAPTURE_LEASE
            .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
            .ok()
            .map(|_| Self)
    }
}

impl Drop for CaptureLease {
    fn drop(&mut self) {
        CAPTURE_LEASE.store(false, Ordering::Release);
    }
}

/// Decode DMA words straight into an unpublished slot. If both queues are
/// full, still advance the DMA cursor so a single loss does not stall it.
pub fn capture_iq<const STRIDE: usize>(
    capture: &mut crate::capture::Capture,
    generation: u32,
    allow_spill: bool,
    wide_frontend: Option<&mut HfInput>,
) -> Result<Option<bool>, CaptureError> {
    let Some(_lease) = CaptureLease::try_lock() else {
        return Ok(None);
    };
    if !accepting_iq(generation) {
        return Ok(None);
    }
    let fast = IQ.writable(FAST_RING.load(Ordering::Relaxed).cast::<Iq>());
    let slot = fast.or_else(|| {
        if allow_spill {
            IQ_SPILL.writable(SPILL_BASE.load(Ordering::Acquire) as *mut Iq)
        } else {
            None
        }
    });
    let Some((write, block)) = slot else {
        let count = if let Some(frontend) = wide_frontend {
            *frontend = HfInput::new();
            2 * IQ_SAMPLES
        } else {
            IQ_SAMPLES
        };
        return capture
            .read_stride::<STRIDE>(count, |_, _| {})
            .map(|index| index.map(|_| false));
    };
    let index = if let Some(frontend) = wide_frontend {
        // Core 0 reduces the 48 ksps stream before sharing the I/Q queue.
        // This leaves core 1 more time for wide-channel error correction.
        let mut raw = [(0i16, 0i16); 2 * IQ_SAMPLES];
        let index =
            capture.read_stride::<STRIDE>(raw.len(), |offset, sample| raw[offset] = sample)?;
        if index.is_some() {
            for (offset, pair) in raw.chunks_exact(2).enumerate() {
                let (i, q) = frontend.filter_pair(pair);
                let convert = |v: i32| (v >> 15).clamp(i16::MIN as i32, i16::MAX as i32) as i16;
                unsafe {
                    (&raw mut (*block).samples)
                        .cast::<(i16, i16)>()
                        .add(offset)
                        .write((convert(i), convert(q)))
                };
            }
        }
        index
    } else {
        capture.read_stride::<STRIDE>(IQ_SAMPLES, |offset, sample| {
            unsafe {
                (&raw mut (*block).samples)
                    .cast::<(i16, i16)>()
                    .add(offset)
                    .write(sample)
            };
        })?
    };
    let Some(index) = index else { return Ok(None) };
    let order = IQ_ORDER.load(Ordering::Relaxed);
    unsafe {
        (&raw mut (*block).generation).write(generation);
        (&raw mut (*block).index).write(index);
        (&raw mut (*block).order).write(order);
    }
    if fast.is_some() {
        IQ.publish(write);
    } else {
        IQ_SPILL.publish(write);
    }
    IQ_ORDER.store(order.wrapping_add(1), Ordering::Relaxed);
    Ok(Some(true))
}

fn read_iq<T>(process: impl FnOnce(&Iq) -> T) -> Option<T> {
    let fast = FAST_RING.load(Ordering::Relaxed).cast::<Iq>();
    let spill = SPILL_BASE.load(Ordering::Acquire) as *mut Iq;
    if capture_in_spill(&IQ, fast, &IQ_SPILL, spill, |block| block.order) {
        // Stage the spilled record in SRAM before processing it.
        IQ_SPILL.take(spill).as_ref().map(process)
    } else {
        IQ.consume(fast, process)
    }
}

#[cfg(feature = "audio")]
static AUDIO_EPOCH: AtomicU32 = AtomicU32::new(0);

#[cfg(feature = "audio")]
struct AccessUnit {
    pub generation: u32,
    pub epoch: u32,
    service: u8,
    config_len: usize,
    payload: Vec<u8>,
}
#[cfg(feature = "audio")]
static UNITS: embassy_sync::blocking_mutex::Mutex<
    CriticalSectionRawMutex,
    RefCell<VecDeque<AccessUnit>>,
> = embassy_sync::blocking_mutex::Mutex::new(RefCell::new(VecDeque::new()));

#[cfg(feature = "audio")]
struct AudioQueueLease;

#[cfg(feature = "audio")]
impl Drop for AudioQueueLease {
    fn drop(&mut self) {
        let old = UNITS.lock(|queue| core::mem::take(&mut *queue.borrow_mut()));
        drop(old);
    }
}
#[cfg(feature = "audio")]
static AUDIO_QUEUE_DROPS: AtomicU32 = AtomicU32::new(0);
fn queue_audio(
    command: u32,
    current: &AtomicU32,
    service: u8,
    config: &[u8],
    data: &[u8],
    crc: Option<u8>,
) {
    #[cfg(feature = "audio")]
    if command == current.load(Ordering::Acquire) {
        let capacity = config.len() + usize::from(crc.is_some()) + data.len();
        let layout = Layout::array::<u8>(capacity).unwrap();
        // Core 0 can still own the unit after the radio decoder releases its
        // SRAM workspace. Allocate only the cross-core payload in permanent PSRAM.
        let allocation = critical_section::with(|cs| HEAP.0.borrow_ref_mut(cs).alloc_bulk(layout));
        if let Some(ptr) = allocation {
            // SAFETY: The global allocator owns this allocation and deallocates
            // PSRAM buffers in the permanent heap. No bytes are initialized yet.
            let mut payload = unsafe { Vec::from_raw_parts(ptr.as_ptr(), 0, capacity) };
            payload.extend_from_slice(config);
            payload.extend(crc);
            payload.extend_from_slice(data);
            let unit = AccessUnit {
                generation: command,
                epoch: AUDIO_EPOCH.load(Ordering::Acquire),
                service,
                config_len: config.len(),
                payload,
            };
            let mut unsent = Some(unit);
            UNITS.lock(|q| {
                let mut queue = q.borrow_mut();
                if queue.len() < queue.capacity() {
                    queue.push_back(unsent.take().unwrap());
                }
            });
            if unsent.is_none() {
                return;
            }
        }
        AUDIO_QUEUE_DROPS.fetch_add(1, Ordering::Relaxed);
    }
    #[cfg(not(feature = "audio"))]
    let _ = (command, current, service, config, data, crc);
}

fn metrics_slice(workspace: &mut [MaybeUninit<u64>], count: usize) -> Option<&mut [BitMetric]> {
    const _: () = assert!(size_of::<BitMetric>() == size_of::<u64>());
    const _: () = assert!(align_of::<BitMetric>() <= align_of::<u64>());
    let words = workspace.get_mut(..count)?;
    words.fill(MaybeUninit::new(0));
    // SAFETY: This exclusive and aligned slice has one initialized word
    // per metric. Zero is valid for both float fields.
    Some(unsafe { core::slice::from_raw_parts_mut(words.as_mut_ptr().cast(), count) })
}

#[inline(never)]
fn receive(command: u32, current: &AtomicU32, workspace: &mut [MaybeUninit<u64>]) {
    let wide = command & DECODER_MASK == DecoderKind::DrmA as u32;
    let capture_rate = if wide {
        HF_WIDE_CAPTURE_RATE
    } else {
        HF_CAPTURE_RATE
    };
    // Each wide 16-QAM cell needs two signed 16-bit costs. Reserve
    // space for 6144 cells in the active decoder workspace so scattered
    // bit-interleaver writes stay in SRAM. Mode B uses floating metrics.
    const HF_METRICS: usize = 2 * 2337;
    let metric_count = if wide { 3072 } else { HF_METRICS };
    let (metric_words, spare) = workspace.split_at_mut(workspace.len().min(metric_count));
    let mut metrics = metrics_slice(metric_words, metric_count);
    let _receive_sram = ReceiveSram::borrow(spare);
    let backlog_limit = (IQ.capacity() + IQ_SPILL.capacity()) * 3 / 4;
    let new_decoder = || {
        Decoder::new(wide, |pass, errors| {
            let queued = IQ.pending() + IQ_SPILL.pending();
            queued < (IQ.capacity() + IQ_SPILL.capacity()) * 3 / 4
                && crate::demod::refinement_allowed(queued, pass, errors)
        })
    };
    let mut decoder = new_decoder();
    let mut frontend = HfInput::new();
    let mut input = [0.0f32; 4 * IQ_SAMPLES];
    let mut filled = 0;
    let mut next = None;
    let mut last_report = 0u64;
    while command == current.load(Ordering::Acquire) {
        #[cfg(feature = "split-sbr")]
        crate::qmf_worker::run_if_pending(IQ.pending() + IQ_SPILL.pending());
        let block = read_iq(|iq| {
            if iq.generation != command {
                return None;
            }
            let gap = next.filter(|&expected| expected != iq.index);
            if gap.is_some() {
                frontend = HfInput::new();
                filled = 0;
            }
            if wide {
                next = Some(iq.index + 2 * IQ_SAMPLES as u64);
                for (&(i, q), pair) in iq
                    .samples
                    .iter()
                    .zip(input[filled..filled + 2 * IQ_SAMPLES].chunks_exact_mut(2))
                {
                    pair[0] = f32::from(i) * (1.0 / 32768.0);
                    pair[1] = f32::from(q) * (1.0 / 32768.0);
                }
                filled += 2 * IQ_SAMPLES;
            } else {
                next = Some(iq.index + IQ_SAMPLES as u64);
                frontend.decimate(&iq.samples, &mut input[filled..filled + IQ_SAMPLES]);
                filled += IQ_SAMPLES;
            }
            Some((iq.index, gap))
        });
        let (index, gap) = match block {
            Some(Some(block)) => block,
            Some(None) => continue,
            None => {
                crate::cpu_load::worker_wait();
                continue;
            }
        };
        if gap.is_some() {
            drop(decoder);
            decoder = new_decoder();
            #[cfg(feature = "audio")]
            AUDIO_EPOCH.fetch_add(1, Ordering::AcqRel);
            publish_status(command, Status::default());
            last_report = index;
        }
        if filled != input.len() {
            continue;
        }
        filled = 0;
        let before = decoder.counts();
        #[cfg(feature = "split-sbr")]
        crate::qmf_worker::run_if_pending(IQ.pending() + IQ_SPILL.pending());
        let refine = !wide || IQ.pending() + IQ_SPILL.pending() < backlog_limit.min(600);
        decoder.push(
            &input,
            metrics.as_deref_mut(),
            refine,
            |service, params, data, crc| {
                queue_audio(command, current, service, &params.type9_bytes, data, crc);
            },
        );
        USB_DRM_BLOCKS.fetch_add(1, Ordering::Relaxed);
        let counts = decoder.counts();
        let stage_changed = counts
            .iter()
            .zip(before)
            .any(|(&next, prev)| (next == 0) != (prev == 0));
        if stage_changed || index.saturating_sub(last_report) >= u64::from(capture_rate) {
            last_report = index;
            publish_status(command, decoder.status());
        }
    }
}
static REPORT: Mutex<CriticalSectionRawMutex, RefCell<Option<(u32, Status)>>> =
    Mutex::new(RefCell::new(None));

fn publish_status(command: u32, status: Status) {
    for (count, value) in USB_DRM_FRAMES.iter().zip(status.counts) {
        count.store(value, Ordering::Relaxed);
    }
    REPORT.lock(|report| *report.borrow_mut() = Some((command, status)));
}

pub fn status(generation: u32) -> Status {
    REPORT.lock(|report| {
        report
            .borrow()
            .as_ref()
            .filter(|(command, _)| *command == generation)
            .map_or_else(Status::default, |(_, status)| status.clone())
    })
}

pub fn run(command: u32, workspace: &mut [MaybeUninit<u64>]) {
    publish_status(command, Status::default());
    let _ = with_capture(command, workspace, |memory| {
        receive(command, &DECODER_COMMAND, memory)
    });
}

#[cfg(feature = "audio")]
mod c_heap {
    use super::{GlobalAlloc, HEAP, Layout};
    use core::ptr::{self, null_mut};

    const HEADER: usize = 16;

    // Any Newlib fallback allocation outside the four wrapped APIs must
    // fail instead of creating a second overlapping heap.
    #[unsafe(no_mangle)]
    extern "C" fn _sbrk(_increment: isize) -> *mut u8 {
        usize::MAX as *mut u8
    }

    fn layout(size: usize) -> Option<Layout> {
        Layout::from_size_align(size.max(1).checked_add(HEADER)?, HEADER).ok()
    }

    #[unsafe(no_mangle)]
    unsafe extern "C" fn __wrap_malloc(size: usize) -> *mut u8 {
        let Some(layout) = layout(size) else {
            return null_mut();
        };
        let raw = unsafe { HEAP.alloc(layout) };
        if raw.is_null() {
            return raw;
        }
        unsafe {
            raw.cast::<usize>().write(size);
            raw.add(HEADER)
        }
    }

    #[unsafe(no_mangle)]
    unsafe extern "C" fn __wrap_calloc(count: usize, size: usize) -> *mut u8 {
        let Some(size) = count.checked_mul(size) else {
            return null_mut();
        };
        let ptr = unsafe { __wrap_malloc(size) };
        if !ptr.is_null() {
            unsafe { ptr.write_bytes(0, size) };
        }
        ptr
    }

    #[unsafe(no_mangle)]
    unsafe extern "C" fn __wrap_free(ptr: *mut u8) {
        if !ptr.is_null() {
            let raw = unsafe { ptr.sub(HEADER) };
            let size = unsafe { raw.cast::<usize>().read() };
            if let Some(layout) = layout(size) {
                unsafe { HEAP.dealloc(raw, layout) };
            }
        }
    }

    #[unsafe(no_mangle)]
    unsafe extern "C" fn __wrap_realloc(old: *mut u8, size: usize) -> *mut u8 {
        if old.is_null() {
            return unsafe { __wrap_malloc(size) };
        }
        if size == 0 {
            unsafe { __wrap_free(old) };
            return null_mut();
        }
        let ptr = unsafe { __wrap_malloc(size) };
        if !ptr.is_null() {
            let previous = unsafe { old.sub(HEADER).cast::<usize>().read() };
            unsafe {
                ptr::copy_nonoverlapping(old, ptr, previous.min(size));
                __wrap_free(old);
            }
        }
        ptr
    }
}

#[cfg(feature = "audio")]
mod playback {
    use super::*;
    use crate::codec_audio::Audio;
    use embassy_sync::blocking_mutex::Mutex;
    use embassy_time::{Duration, Instant, Timer};

    // DRM audio arrives in superframe bursts. Reserve room for the next
    // decoded frame as well so the realtime task never waits for a resize.
    use crate::usb_audio::{CAPTURE_BYTES, CAPTURE_FRAMES, CAPTURE_RATE};

    const INITIAL_DIVISOR: u32 = if cfg!(feature = "sbr-lite") {
        2
    } else if cfg!(feature = "sbr") {
        1
    } else if cfg!(feature = "ffmpeg") {
        4
    } else {
        1
    };
    static SYNTHESIS_DIVISOR: AtomicU32 = AtomicU32::new(INITIAL_DIVISOR);

    pub fn usb_synthesis_divisor() -> u32 {
        SYNTHESIS_DIVISOR.load(Ordering::Relaxed)
    }

    #[derive(Default)]
    struct SbrBudget {
        frames: u8,
        elapsed_us: u64,
        pcm_samples: u64,
    }

    impl SbrBudget {
        fn exceeded(&mut self, elapsed_us: u64, pcm_samples: usize) -> bool {
            if elapsed_us == 0 || pcm_samples == 0 {
                return false;
            }
            self.frames += 1;
            self.elapsed_us += elapsed_us;
            self.pcm_samples += pcm_samples as u64;
            if self.frames < 8 {
                return false;
            }
            // Leave five percent of the time for queuing and executor work.
            let exceeded =
                self.elapsed_us * u64::from(CAPTURE_RATE) * 20 > self.pcm_samples * 19_000_000;
            *self = Self::default();
            exceeded
        }
    }

    const PCM_SCALE: usize = CAPTURE_RATE as usize / 12_000;
    const PREBUFFER: usize = 14_400 * PCM_SCALE;
    const TARGET: usize = 18_000 * PCM_SCALE;
    // Allow eight 400 ms HF superframes before starting playback. This
    // covers short fades and the bursty delivery of iterative correction.
    const HF_PREBUFFER: usize = 38_400 * PCM_SCALE;
    const HF_TARGET: usize = 43_200 * PCM_SCALE;
    // Stereo USAC on Mode E or wide A has variable decode times.
    const USAC_PREBUFFER: usize = 28_800 * PCM_SCALE;
    const USAC_TARGET: usize = 36_000 * PCM_SCALE;
    const MAX_MONO_FRAME: usize = 8192 * (CAPTURE_RATE as usize / 8_000);

    fn selection() -> Option<u32> {
        let generation = DECODER_COMMAND.load(Ordering::Acquire);
        (generation & DECODER_MASK != 0).then_some(generation)
    }

    struct Pcm {
        selection: Option<u32>,
        samples: VecDeque<i16>,
        prebuffer: usize,
        target: usize,
        playing: bool,
    }

    static PCM: Mutex<CriticalSectionRawMutex, RefCell<Pcm>> = Mutex::new(RefCell::new(Pcm {
        selection: None,
        samples: VecDeque::new(),
        prebuffer: PREBUFFER,
        target: TARGET,
        playing: false,
    }));
    static PCM_SENT: AtomicU32 = AtomicU32::new(0);
    static PCM_UNDERRUNS: AtomicU32 = AtomicU32::new(0);

    use crate::usb_debug::{CodecStage, set_codec_stage};

    static USB_DECODE_OK: AtomicU32 = AtomicU32::new(0);
    static USB_DECODE_ERRORS: AtomicU32 = AtomicU32::new(0);
    static USB_PREPLAY_ERRORS: AtomicU32 = AtomicU32::new(0);
    static USB_DRM_PCM: AtomicU32 = AtomicU32::new(0);
    static USB_PCM_STARTED: AtomicBool = AtomicBool::new(false);
    static USB_PCM_PENDING: AtomicU32 = AtomicU32::new(0);
    static USB_UNDERRUNS: AtomicU32 = AtomicU32::new(0);
    static USB_DECODE_US: AtomicU32 = AtomicU32::new(0);
    static USB_PEAK_DECODE_US: AtomicU32 = AtomicU32::new(0);

    fn record_audio_error() {
        USB_DECODE_ERRORS.fetch_add(1, Ordering::Relaxed);
        if !USB_PCM_STARTED.load(Ordering::Relaxed) {
            USB_PREPLAY_ERRORS.fetch_add(1, Ordering::Relaxed);
        }
    }

    pub fn usb_audio_stats() -> [u32; 9] {
        [
            USB_DECODE_OK.load(Ordering::Relaxed),
            USB_DECODE_ERRORS.load(Ordering::Relaxed),
            USB_DRM_PCM.load(Ordering::Relaxed),
            USB_PCM_PENDING.load(Ordering::Relaxed),
            USB_UNDERRUNS.load(Ordering::Relaxed),
            AUDIO_QUEUE_DROPS.load(Ordering::Relaxed),
            USB_DECODE_US.load(Ordering::Relaxed),
            USB_PEAK_DECODE_US.load(Ordering::Relaxed),
            USB_PREPLAY_ERRORS.load(Ordering::Relaxed),
        ]
    }

    pub fn usb_packet(output: &mut [u8; CAPTURE_BYTES]) -> usize {
        let frames = PCM.lock(|pcm| {
            let pcm = pcm.borrow();
            let pending = pcm.samples.len();
            // Allow for the difference between the recovered broadcast clock
            // and USB SOF by adjusting each millisecond packet by one sample.
            if pcm.playing && pending > pcm.target + 1200 * PCM_SCALE {
                CAPTURE_FRAMES + 1
            } else if pcm.playing && pending < pcm.prebuffer / 2 {
                CAPTURE_FRAMES - 1
            } else {
                CAPTURE_FRAMES
            }
        });
        let mut packed = [0u32; CAPTURE_FRAMES + 1];
        let count = fill_pcm(&mut packed[..frames]);
        if count != 0 && USB_DRM_PCM.fetch_add(count as u32, Ordering::Relaxed) == 0 {
            USB_PCM_STARTED.store(true, Ordering::Relaxed);
        }
        for (dst, sample) in output.chunks_exact_mut(2).zip(&packed[..count]) {
            dst.copy_from_slice(&(*sample as u16).to_le_bytes());
        }
        2 * frames
    }

    /// USB SOF clocks the PCM FIFO. A short RF gap can drain it; send silence
    /// until a new prebuffer is ready.
    pub fn fill_pcm(output: &mut [u32]) -> usize {
        let want = selection();
        PCM.lock(|pcm| {
            let mut pcm = pcm.borrow_mut();
            if !pcm.selection.is_some_and(|old| Some(old) == want)
                || (!pcm.playing && pcm.samples.len() < pcm.prebuffer)
                || pcm.samples.is_empty()
            {
                if pcm.playing {
                    PCM_UNDERRUNS.fetch_add(1, Ordering::Relaxed);
                    USB_UNDERRUNS.fetch_add(1, Ordering::Relaxed);
                }
                pcm.playing = false;
                return 0;
            }
            // Play the tail of a stream even when it ends inside a DMA bank.
            let count = pcm.samples.len().min(output.len());
            for word in &mut output[..count] {
                let sample = u32::from(pcm.samples.pop_front().unwrap() as u16);
                *word = sample | sample << 16;
            }
            output[count..].fill(0);
            pcm.playing = count == output.len();
            if !pcm.playing {
                PCM_UNDERRUNS.fetch_add(1, Ordering::Relaxed);
                USB_UNDERRUNS.fetch_add(1, Ordering::Relaxed);
            }
            PCM_SENT.fetch_add(count as u32, Ordering::Relaxed);
            count
        })
    }

    #[embassy_executor::task]
    pub async fn audio_task() {
        let compact = compact_psram();
        let (hf_prebuffer, hf_target, usac_prebuffer, usac_target) = if compact {
            (PREBUFFER, TARGET, PREBUFFER, TARGET)
        } else {
            (HF_PREBUFFER, HF_TARGET, USAC_PREBUFFER, USAC_TARGET)
        };
        let mut codec = None;
        let mut pcm_available = false;
        let mut sbr_budget = SbrBudget::default();
        let mut synthesis_divisor = INITIAL_DIVISOR;
        let mut config_key: Option<(u32, u8, Vec<u8>)> = None;
        let mut active = None;
        let mut report_at = Instant::now() + Duration::from_secs(1);
        let mut decoded = 0u32;
        let mut errors = 0u32;
        let mut decode_us = 0u64;
        let mut peak_us = 0u64;
        loop {
            let selected = selection();
            if active != selected {
                sbr_budget = SbrBudget::default();
                synthesis_divisor = INITIAL_DIVISOR;
                SYNTHESIS_DIVISOR.store(INITIAL_DIVISOR, Ordering::Relaxed);
                set_codec_stage(CodecStage::Idle);
                USB_DECODE_OK.store(0, Ordering::Relaxed);
                USB_DECODE_ERRORS.store(0, Ordering::Relaxed);
                USB_PREPLAY_ERRORS.store(0, Ordering::Relaxed);
                USB_DRM_PCM.store(0, Ordering::Relaxed);
                USB_PCM_STARTED.store(false, Ordering::Relaxed);
                USB_PCM_PENDING.store(0, Ordering::Relaxed);
                USB_UNDERRUNS.store(0, Ordering::Relaxed);
                USB_DECODE_US.store(0, Ordering::Relaxed);
                USB_PEAK_DECODE_US.store(0, Ordering::Relaxed);
                codec = None;
                config_key = None;
                let hf = crate::drm_capture() == Some(crate::DecoderKind::DrmHf);
                let capacity = (if hf { hf_target } else { usac_target }) + MAX_MONO_FRAME;
                let replacement = match (active, selected) {
                    (old, Some(new))
                        if !pcm_available
                            || old.is_none_or(|old| !compact && (old ^ new) & DECODER_MASK != 0) =>
                    {
                        let mut samples = VecDeque::new();
                        pcm_available = samples.try_reserve_exact(capacity).is_ok();
                        Some(samples)
                    }
                    (Some(_), None) => Some(VecDeque::new()),
                    _ => None,
                };
                if selected.is_some() && !pcm_available {
                    set_codec_stage(CodecStage::BufferFailed);
                    record_audio_error();
                }
                active = selected;
                let old = PCM.lock(|pcm| {
                    let mut pcm = pcm.borrow_mut();
                    pcm.selection = active;
                    pcm.prebuffer = if hf { hf_prebuffer } else { PREBUFFER };
                    pcm.target = if hf { hf_target } else { TARGET };
                    pcm.playing = false;
                    if let Some(samples) = replacement {
                        Some(core::mem::replace(&mut pcm.samples, samples))
                    } else {
                        pcm.samples.clear();
                        None
                    }
                });
                drop(old);
                report_at = Instant::now() + Duration::from_secs(1);
                (decoded, errors, decode_us, peak_us) = (0, 0, 0, 0);
                PCM_SENT.store(0, Ordering::Relaxed);
                PCM_UNDERRUNS.store(0, Ordering::Relaxed);
            }
            let Some(selected) = selected else {
                while UNITS.lock(|q| q.borrow_mut().pop_front()).is_some() {}
                Timer::after_millis(2).await;
                continue;
            };
            let (pending, target) = PCM.lock(|pcm| {
                let pcm = pcm.borrow();
                (pcm.samples.len(), pcm.target)
            });
            USB_PCM_PENDING.store(pending as u32, Ordering::Relaxed);
            let now = Instant::now();
            if now >= report_at {
                defmt::info!(
                    "DRM audio core={} decoded={} errors={} pcm={} underruns={} pcm_pending={} unit_drops={} decode_us={=u64} peak_us={=u64}",
                    embassy_rp::pac::SIO.cpuid().read(),
                    decoded,
                    errors,
                    PCM_SENT.swap(0, Ordering::Relaxed),
                    PCM_UNDERRUNS.swap(0, Ordering::Relaxed),
                    pending,
                    AUDIO_QUEUE_DROPS.load(Ordering::Relaxed),
                    decode_us,
                    peak_us
                );
                (decoded, errors, decode_us, peak_us) = (0, 0, 0, 0);
                report_at = now + Duration::from_secs(1);
            }
            if pending < target
                && let Some(mut unit) = UNITS.lock(|q| q.borrow_mut().pop_front())
            {
                if pcm_available && unit.generation == selected {
                    let (config, bytes) = unit.payload.split_at_mut(unit.config_len);
                    // RF can reacquire while earlier valid audio is still queued.
                    // Reset at the discontinuity in FIFO order.
                    if !config_key.as_ref().is_some_and(|(epoch, service, key)| {
                        *epoch == unit.epoch && *service == unit.service && key == config
                    }) {
                        codec = None;
                        config_key = None;
                        let mut key = Vec::new();
                        if key.try_reserve_exact(config.len()).is_err() {
                            set_codec_stage(CodecStage::BufferFailed);
                            record_audio_error();
                            embassy_futures::yield_now().await;
                            continue;
                        }
                        key.extend_from_slice(config);
                        set_codec_stage(CodecStage::Opening);
                        if matches!(crate::drm_capture(), Some(DecoderKind::DrmA)) {
                            let usac = config.first().is_some_and(|byte| byte >> 6 == 3);
                            PCM.lock(|pcm| {
                                let mut pcm = pcm.borrow_mut();
                                pcm.prebuffer = if usac { usac_prebuffer } else { PREBUFFER };
                                pcm.target = if usac { usac_target } else { TARGET };
                            });
                        }
                        codec = Audio::new(config);
                        sbr_budget = SbrBudget::default();
                        if cfg!(feature = "sbr")
                            && synthesis_divisor != 1
                            && let Some(codec) = codec.as_mut()
                            && !codec.set_synthesis_divisor(synthesis_divisor)
                        {
                            synthesis_divisor = 1;
                            SYNTHESIS_DIVISOR.store(1, Ordering::Relaxed);
                        }
                        set_codec_stage(if codec.is_some() {
                            CodecStage::Ready
                        } else {
                            CodecStage::OpenFailed
                        });
                        config_key = Some((unit.epoch, unit.service, key));
                        defmt::info!("DRM audio codec_ready={}", codec.is_some());
                    }
                    if let Some(codec) = codec.as_mut() {
                        let started = Instant::now();
                        set_codec_stage(CodecStage::Decoding);
                        let mono = codec.decode_usb_mono::<CAPTURE_RATE>(bytes);
                        set_codec_stage(CodecStage::Ready);
                        let spent = crate::usb_debug::elapsed_us(started);
                        let duration_us = spent.min(u64::from(u32::MAX)) as u32;
                        USB_DECODE_US.store(duration_us, Ordering::Relaxed);
                        USB_PEAK_DECODE_US.fetch_max(duration_us, Ordering::Relaxed);
                        decode_us += spent;
                        peak_us = peak_us.max(spent);
                        if let Some(samples) = mono {
                            let sample_count = samples.len();
                            USB_DECODE_OK.fetch_add(1, Ordering::Relaxed);
                            decoded += 1;
                            if selection() == Some(selected) {
                                // Keep the USB interrupt free to meet its 1 ms
                                // deadline during larger PSRAM-to-PSRAM copies.
                                for chunk in samples.chunks(256) {
                                    PCM.lock(|pcm| {
                                        pcm.borrow_mut().samples.extend(chunk.iter().copied())
                                    });
                                }
                                if cfg!(feature = "sbr")
                                    && synthesis_divisor < 4
                                    && sbr_budget.exceeded(spent, sample_count)
                                    && (!cfg!(feature = "split-sbr")
                                        || synthesis_divisor == 1
                                        || PCM.lock(|pcm| {
                                            let pcm = pcm.borrow();
                                            pcm.playing && pcm.samples.len() < pcm.prebuffer / 2
                                        }))
                                    && codec.set_synthesis_divisor(synthesis_divisor * 2)
                                {
                                    // Keep the decoder and queued PCM across the switch.
                                    // A retune starts a fresh full-band trial.
                                    synthesis_divisor *= 2;
                                    SYNTHESIS_DIVISOR.store(synthesis_divisor, Ordering::Relaxed);
                                }
                            }
                        } else {
                            record_audio_error();
                            errors += 1;
                        }
                    } else {
                        record_audio_error();
                        errors += 1;
                    }
                }
                embassy_futures::yield_now().await;
            } else {
                Timer::after_millis(2).await;
            }
        }
    }
}

#[cfg(feature = "audio")]
pub use playback::{audio_task, usb_audio_stats, usb_packet, usb_synthesis_divisor};
