#include "dream_ch32_allocator.h"

#include <stdint.h>
#include <string.h>

#if defined(DREAM_CH32_OVERRIDE_LIBC_ALLOCATOR)
#include <new>
#endif

extern "C" __attribute__((weak)) void dream_ch32_allocator_panic_hook(
    size_t, uintptr_t, uint32_t) {}
extern "C" size_t dream_ch32_special_size(const void *) __attribute__((weak));
extern "C" int dream_ch32_special_free(void *) __attribute__((weak));

namespace {

/* operator new/malloc must satisfy the strongest fundamental alignment.  The
 * receiver also contains explicitly 16-byte-aligned DSP objects. */
constexpr size_t kAlignment = 16;
constexpr size_t kUsed = 1;
constexpr uint8_t kOverlaySpill = 1;
#ifndef DREAM_CH32_ALLOCATOR_MAX_SITES
#define DREAM_CH32_ALLOCATOR_MAX_SITES 24
#endif
#ifndef DREAM_CH32_ALLOCATOR_SITE_MIN_BYTES
#define DREAM_CH32_ALLOCATOR_SITE_MIN_BYTES 0
#endif
constexpr size_t kMaxSites = DREAM_CH32_ALLOCATOR_MAX_SITES;
constexpr size_t kSiteMinBytes = DREAM_CH32_ALLOCATOR_SITE_MIN_BYTES;
constexpr uint16_t kNoSite = UINT16_MAX;

struct alignas(kAlignment) Block {
  size_t size_flags;
  Block *previous;
  Block *next;
  uint16_t site;
  uint8_t phase;
  uint8_t reserved;
};

struct Site {
  uintptr_t caller;
  size_t current;
  size_t peak;
  size_t largest;
  size_t allocations;
  uint8_t phase;
};

struct Pool {
  Block *first;
  uintptr_t end;
  size_t capacity;
  size_t current;
  size_t peak;
};

Pool primary_pool;
Pool overlay_pool;
Pool *active_pool;
dream_ch32_allocator_stats statistics;
Site sites[kMaxSites];
#if DREAM_CH32_ALLOCATOR_MAX_SITES > 24
size_t primary_peak_snapshot[kMaxSites];
size_t phase_peak_snapshot[DREAM_ALLOC_PHASE_COUNT][kMaxSites];
constexpr size_t kMaxPeakLiveAllocations = 1024;
dream_ch32_live_allocation primary_peak_live[kMaxPeakLiveAllocations];
size_t primary_peak_live_count;
#endif
size_t site_count;
dream_ch32_alloc_phase current_phase;
size_t overlay_logical_current;
size_t overlay_logical_peak;
size_t overlay_spill_current;
size_t overlay_spill_peak;
uint32_t structural_faults;

size_t phase_index() {
  const size_t phase = static_cast<size_t>(current_phase);
  return phase < DREAM_ALLOC_PHASE_COUNT
             ? phase
             : static_cast<size_t>(DREAM_ALLOC_BOOT);
}

void account_failure(size_t request, uintptr_t caller) {
  ++statistics.failed_allocations;
  ++statistics.phase_failed_allocation_count[phase_index()];
  statistics.last_failed_request = request;
  statistics.last_failed_caller = caller;
  if (request > statistics.largest_failed_request)
    statistics.largest_failed_request = request;
}

size_t align_up(size_t value) {
  return (value + kAlignment - 1) & ~(kAlignment - 1);
}

size_t block_size(const Block *block) { return block->size_flags & ~kUsed; }
bool block_used(const Block *block) { return (block->size_flags & kUsed) != 0; }

/* Resolve only exact payload pointers produced by this allocator.  A range
 * check alone is insufficient: aligned interior pointers can otherwise make
 * arbitrary user data look like a used Block header.  This bounded walk is
 * intentionally paid on free/realloc, never on the DSP allocation-free hot
 * path, and turns foreign/corrupt pointers into diagnostics rather than
 * metadata writes or an unaligned Cortex-M fault. */
Block *find_live_block(Pool &pool, const void *pointer) {
  if (pool.first == nullptr || pointer == nullptr)
    return nullptr;
  const uintptr_t target = reinterpret_cast<uintptr_t>(pointer);
  const uintptr_t start = reinterpret_cast<uintptr_t>(pool.first);
  if ((target & (kAlignment - 1)) != 0 || target < start + sizeof(Block) ||
      target >= pool.end)
    return nullptr;

  Block *previous = nullptr;
  const size_t maximum_blocks = pool.capacity / sizeof(Block) + 1;
  size_t visited = 0;
  for (Block *block = pool.first; block != nullptr;) {
    if (++visited > maximum_blocks) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    const uintptr_t address = reinterpret_cast<uintptr_t>(block);
    if ((address & (kAlignment - 1)) != 0 || address < start ||
        address > pool.end - sizeof(Block)) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_BOUNDS;
      return nullptr;
    }
    if (block->previous != previous) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    const size_t bytes = block_size(block);
    const uintptr_t payload = address + sizeof(Block);
    if (bytes < kAlignment || (bytes & (kAlignment - 1)) != 0 ||
        bytes > pool.end - payload) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_BLOCK;
      return nullptr;
    }
    Block *next = block->next;
    const uintptr_t next_address = payload + bytes;
    if ((next != nullptr && reinterpret_cast<uintptr_t>(next) != next_address) ||
        (next == nullptr && next_address != pool.end)) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    if (payload == target)
      return block_used(block) ? block : nullptr;
    if (payload > target)
      return nullptr;
    previous = block;
    block = next;
  }
  return nullptr;
}

Block *find_live_block(const void *pointer, Pool **owner) {
  if (Block *block = find_live_block(primary_pool, pointer)) {
    *owner = &primary_pool;
    return block;
  }
  if (Block *block = find_live_block(overlay_pool, pointer)) {
    *owner = &overlay_pool;
    return block;
  }
  *owner = nullptr;
  return nullptr;
}

bool initialize_pool(Pool &pool, void *memory, size_t bytes) {
  pool = {nullptr, 0, 0, 0, 0};
  const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
  const uintptr_t aligned = (start + kAlignment - 1) & ~(kAlignment - 1);
  const size_t skipped = aligned - start;
  if (memory == nullptr || bytes <= skipped + sizeof(Block))
    return false;
  bytes = (bytes - skipped) & ~(kAlignment - 1);
  pool.first = reinterpret_cast<Block *>(aligned);
  pool.end = aligned + bytes;
  pool.capacity = bytes;
  pool.first->size_flags = bytes - sizeof(Block);
  pool.first->previous = nullptr;
  pool.first->next = nullptr;
  pool.first->site = kNoSite;
  pool.first->phase = 0;
  pool.first->reserved = 0;
  return true;
}

size_t find_site(uintptr_t caller, dream_ch32_alloc_phase phase) {
  for (size_t i = 0; i < site_count; ++i) {
    if (sites[i].caller == caller && sites[i].phase == phase)
      return i;
  }
  if (site_count == kMaxSites)
    return kNoSite;
  const size_t index = site_count++;
  sites[index] = {caller, 0, 0, 0, 0, static_cast<uint8_t>(phase)};
  return index;
}

void account_allocate(Pool &pool, Block *block, size_t request,
                      uintptr_t caller, bool overlay_spill) {
  const size_t charged = block_size(block) + sizeof(Block);
  pool.current += charged;
  const bool new_primary_peak =
      &pool == &primary_pool && pool.current > pool.peak;
  if (pool.current > pool.peak)
    pool.peak = pool.current;
  statistics.current_bytes += charged;
  if (statistics.current_bytes > statistics.peak_bytes)
    statistics.peak_bytes = statistics.current_bytes;
  const size_t phase = phase_index();
  const dream_ch32_alloc_phase safe_phase =
      static_cast<dream_ch32_alloc_phase>(phase);
  const bool new_phase_peak =
      statistics.current_bytes > statistics.phase_peak_bytes[phase];
  statistics.phase_peak_bytes[phase] =
      statistics.phase_peak_bytes[phase] > statistics.current_bytes
          ? statistics.phase_peak_bytes[phase]
          : statistics.current_bytes;
  ++statistics.allocation_count;
  ++statistics.phase_allocation_count[phase];

  /* Small constructor allocations otherwise consume the deliberately tiny
     on-target site table before the DSP workspaces are created.  Production
     accounting still includes every byte; this threshold only controls which
     call sites receive individual diagnostic slots. */
  const size_t index = request >= kSiteMinBytes
                           ? find_site(caller, safe_phase)
                           : kNoSite;
  block->site = static_cast<uint16_t>(index);
  block->phase = static_cast<uint8_t>(safe_phase);
  block->reserved = overlay_spill ? kOverlaySpill : 0;
  if (&pool == &overlay_pool || overlay_spill) {
    overlay_logical_current += charged;
    if (overlay_logical_current > overlay_logical_peak)
      overlay_logical_peak = overlay_logical_current;
  }
  if (overlay_spill) {
    overlay_spill_current += charged;
    if (overlay_spill_current > overlay_spill_peak)
      overlay_spill_peak = overlay_spill_current;
  }
  if (index != kNoSite) {
    Site &site = sites[index];
    site.current += charged;
    if (site.current > site.peak)
      site.peak = site.current;
    if (request > site.largest)
      site.largest = request;
    ++site.allocations;
  }
#if DREAM_CH32_ALLOCATOR_MAX_SITES > 24
  if (new_phase_peak) {
    for (size_t i = 0; i < site_count; ++i)
      phase_peak_snapshot[phase][i] = sites[i].current;
  }
  if (new_primary_peak) {
    for (size_t i = 0; i < site_count; ++i)
      primary_peak_snapshot[i] = sites[i].current;
    primary_peak_live_count = 0;
    for (Block *live = primary_pool.first; live != nullptr;
         live = live->next) {
      if (!block_used(live) ||
          primary_peak_live_count == kMaxPeakLiveAllocations)
        continue;
      dream_ch32_live_allocation &snapshot =
          primary_peak_live[primary_peak_live_count++];
      snapshot.caller = live->site != kNoSite && live->site < site_count
                            ? sites[live->site].caller
                            : 0;
      snapshot.charged_bytes = block_size(live) + sizeof(Block);
      snapshot.phase = live->phase;
    }
  }
#else
  (void)new_primary_peak;
  (void)new_phase_peak;
#endif
}

void *allocate_from(Pool &pool, size_t request, size_t bytes, uintptr_t caller,
                    bool overlay_spill) {
  const uintptr_t pool_start = reinterpret_cast<uintptr_t>(pool.first);
  if (pool.first == nullptr || pool.end <= pool_start ||
      pool.capacity != pool.end - pool_start ||
      pool.capacity < sizeof(Block) + kAlignment) {
    structural_faults |= DREAM_CH32_HEAP_CORRUPT_BOUNDS;
    return nullptr;
  }
  Block *previous = nullptr;
  const size_t maximum_blocks = pool.capacity / sizeof(Block) + 1;
  size_t visited = 0;
  for (Block *block = pool.first; block != nullptr;) {
    if (++visited > maximum_blocks) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    const uintptr_t address = reinterpret_cast<uintptr_t>(block);
    if ((address & (kAlignment - 1)) != 0 ||
        address < pool_start ||
        address > pool.end - sizeof(Block)) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_BOUNDS;
      return nullptr;
    }
    if (block->previous != previous) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    const size_t available = block_size(block);
    const uintptr_t payload = address + sizeof(Block);
    if (available < kAlignment || (available & (kAlignment - 1)) != 0 ||
        available > pool.end - payload) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_BLOCK;
      return nullptr;
    }
    Block *next = block->next;
    const uintptr_t next_address = payload + available;
    if ((next != nullptr &&
         reinterpret_cast<uintptr_t>(next) != next_address) ||
        (next == nullptr && next_address != pool.end)) {
      structural_faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;
      return nullptr;
    }
    if (block_used(block) || available < bytes)
      {
        previous = block;
        block = next;
        continue;
      }
    const size_t remainder = available - bytes;
    if (remainder >= sizeof(Block) + kAlignment) {
      auto *split = reinterpret_cast<Block *>(
          reinterpret_cast<uint8_t *>(block + 1) + bytes);
      split->size_flags = remainder - sizeof(Block);
      split->previous = block;
      split->next = block->next;
      split->site = kNoSite;
      split->phase = 0;
      split->reserved = 0;
      if (split->next != nullptr)
        split->next->previous = split;
      block->next = split;
      block->size_flags = bytes;
    }
    block->size_flags |= kUsed;
    account_allocate(pool, block, request, caller, overlay_spill);
    return block + 1;
  }
  return nullptr;
}

void *allocate(size_t request, uintptr_t caller) {
  if (statistics.frozen) {
    account_failure(request, caller);
    ++statistics.post_freeze_allocations;
    return nullptr;
  }
  if (request > SIZE_MAX - (kAlignment - 1)) {
    account_failure(request, caller);
    return nullptr;
  }
  size_t bytes = align_up(request);
  if (bytes == 0)
    bytes = kAlignment;

  if (active_pool != &primary_pool && active_pool != &overlay_pool) {
    account_failure(request, caller);
    return nullptr;
  }
  void *result = allocate_from(*active_pool, request, bytes, caller, false);
  /* Acquisition normally lives in the bandwidth-cheaper shared bank.  If a
     transient acquisition set exceeds that bank, borrow otherwise-idle DTCM
     instead of sizing both phase arenas for their independent maxima.  Never
     spill in the other direction: the shared bank contains FDK metadata once
     acquisition hands it back. */
  if (result == nullptr && active_pool == &overlay_pool)
    result = allocate_from(primary_pool, request, bytes, caller, true);
  if (result != nullptr)
    return result;
  account_failure(request, caller);
  return nullptr;
}

void release(void *pointer) {
  if (pointer == nullptr)
    return;
  Pool *owner = nullptr;
  Block *block = find_live_block(pointer, &owner);
  if (block == nullptr) {
    ++statistics.invalid_frees;
    return;
  }

  const size_t charged = block_size(block) + sizeof(Block);
  const bool overlay_allocation =
      owner == &overlay_pool || (block->reserved & kOverlaySpill) != 0;
  if (overlay_allocation)
    overlay_logical_current -= charged;
  if ((block->reserved & kOverlaySpill) != 0)
    overlay_spill_current -= charged;
  owner->current -= charged;
  statistics.current_bytes -= charged;
  ++statistics.free_count;
  if (block->site != kNoSite && block->site < site_count)
    sites[block->site].current -= charged;
  block->site = kNoSite;
  block->reserved = 0;
  block->size_flags &= ~kUsed;

  if (block->next != nullptr && !block_used(block->next)) {
    Block *next = block->next;
    block->size_flags = block_size(block) + sizeof(Block) + block_size(next);
    block->next = next->next;
    if (block->next != nullptr)
      block->next->previous = block;
  }
  if (block->previous != nullptr && !block_used(block->previous)) {
    Block *previous = block->previous;
    previous->size_flags =
        block_size(previous) + sizeof(Block) + block_size(block);
    previous->next = block->next;
    if (previous->next != nullptr)
      previous->next->previous = previous;
  }
}

size_t largest_free(const Pool &pool) {
  size_t largest = 0;
  for (Block *block = pool.first; block != nullptr; block = block->next) {
    if (!block_used(block) && block_size(block) > largest)
      largest = block_size(block);
  }
  return largest;
}

size_t largest_free() {
  const size_t primary = largest_free(primary_pool);
  const size_t overlay = largest_free(overlay_pool);
  return primary > overlay ? primary : overlay;
}

uint32_t validate_pool(const Pool &pool, size_t *used_bytes) {
  *used_bytes = 0;
  if (pool.first == nullptr) {
    return pool.end == 0 && pool.capacity == 0 && pool.current == 0
               ? 0
               : DREAM_CH32_HEAP_CORRUPT_BOUNDS;
  }

  const uintptr_t start = reinterpret_cast<uintptr_t>(pool.first);
  if ((start & (kAlignment - 1)) != 0 || pool.end <= start ||
      pool.capacity != pool.end - start ||
      pool.capacity < sizeof(Block) + kAlignment)
    return DREAM_CH32_HEAP_CORRUPT_BOUNDS;

  uint32_t faults = 0;
  Block *previous = nullptr;
  Block *block = pool.first;
  bool previous_was_free = false;
  const size_t maximum_blocks = pool.capacity / sizeof(Block) + 1;
  size_t visited = 0;
  while (block != nullptr) {
    if (++visited > maximum_blocks)
      return faults | DREAM_CH32_HEAP_CORRUPT_LINKS;
    const uintptr_t address = reinterpret_cast<uintptr_t>(block);
    if ((address & (kAlignment - 1)) != 0 || address < start ||
        address > pool.end - sizeof(Block))
      return faults | DREAM_CH32_HEAP_CORRUPT_BOUNDS;
    if (block->previous != previous)
      faults |= DREAM_CH32_HEAP_CORRUPT_LINKS;

    const size_t bytes = block_size(block);
    const uintptr_t payload = address + sizeof(Block);
    if (bytes < kAlignment || (bytes & (kAlignment - 1)) != 0 ||
        bytes > pool.end - payload)
      return faults | DREAM_CH32_HEAP_CORRUPT_BLOCK;
    const uintptr_t next_address = payload + bytes;
    if (block->next != nullptr) {
      if (reinterpret_cast<uintptr_t>(block->next) != next_address ||
          next_address >= pool.end)
        return faults | DREAM_CH32_HEAP_CORRUPT_LINKS;
    } else if (next_address != pool.end) {
      faults |= DREAM_CH32_HEAP_CORRUPT_BOUNDS;
    }

    const bool used = block_used(block);
    if (!used && previous_was_free)
      faults |= DREAM_CH32_HEAP_CORRUPT_COALESCING;
    if (used) {
      const size_t charged = bytes + sizeof(Block);
      if (*used_bytes > SIZE_MAX - charged)
        return faults | DREAM_CH32_HEAP_CORRUPT_ACCOUNTING;
      *used_bytes += charged;
      if (block->phase >= DREAM_ALLOC_PHASE_COUNT)
        faults |= DREAM_CH32_HEAP_CORRUPT_PHASE;
    }
    previous_was_free = !used;
    previous = block;
    block = block->next;
  }
  if (*used_bytes != pool.current)
    faults |= DREAM_CH32_HEAP_CORRUPT_ACCOUNTING;
  return faults;
}

#if defined(DREAM_CH32_OVERRIDE_LIBC_ALLOCATOR)
[[noreturn]] void allocation_panic() {
  dream_ch32_allocator_panic_hook(statistics.last_failed_request,
                                  statistics.last_failed_caller,
                                  structural_faults);
#if defined(__riscv)
  __asm__ volatile("ebreak");
  for (;;)
    __asm__ volatile("wfi");
#elif defined(__arm__) || defined(__thumb__)
  __asm__ volatile("bkpt #0");
  for (;;)
    __asm__ volatile("wfi");
#else
  __builtin_trap();
#endif
}
#endif

}  // namespace

extern "C" void dream_ch32_allocator_init(void *memory, size_t bytes) {
  memset(&statistics, 0, sizeof(statistics));
  memset(sites, 0, sizeof(sites));
#if DREAM_CH32_ALLOCATOR_MAX_SITES > 24
  memset(primary_peak_snapshot, 0, sizeof(primary_peak_snapshot));
  memset(phase_peak_snapshot, 0, sizeof(phase_peak_snapshot));
  memset(primary_peak_live, 0, sizeof(primary_peak_live));
  primary_peak_live_count = 0;
#endif
  site_count = 0;
  current_phase = DREAM_ALLOC_BOOT;
  overlay_logical_current = overlay_logical_peak = 0;
  overlay_spill_current = overlay_spill_peak = 0;
  structural_faults = 0;
  overlay_pool = {nullptr, 0, 0, 0, 0};
  initialize_pool(primary_pool, memory, bytes);
  active_pool = primary_pool.first == nullptr ? nullptr : &primary_pool;
  statistics.capacity_bytes = primary_pool.capacity;
  statistics.primary_capacity_bytes = primary_pool.capacity;
}

extern "C" int dream_ch32_allocator_begin_overlay(void *memory,
                                                    size_t bytes) {
  if (overlay_pool.first == nullptr) {
    if (!initialize_pool(overlay_pool, memory, bytes))
      return 0;
  } else {
    const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
    const uintptr_t aligned = (start + kAlignment - 1) & ~(kAlignment - 1);
    /* Multiple acquisition engines may own disjoint live blocks in the same
       arena. Re-selecting that arena is safe; replacing it is not. */
    const size_t skipped = aligned - start;
    const size_t aligned_bytes =
        bytes > skipped ? (bytes - skipped) & ~(kAlignment - 1) : 0;
    if (overlay_pool.first != reinterpret_cast<Block *>(aligned) ||
        overlay_pool.capacity != aligned_bytes)
      return 0;
  }
  active_pool = &overlay_pool;
  statistics.capacity_bytes = primary_pool.capacity + overlay_pool.capacity;
  statistics.overlay_capacity_bytes = overlay_pool.capacity;
  return 1;
}

extern "C" void dream_ch32_allocator_end_overlay_allocations(void) {
  active_pool = primary_pool.first == nullptr ? nullptr : &primary_pool;
}

extern "C" int dream_ch32_allocator_overlay_is_empty(void) {
  return overlay_pool.first == nullptr || overlay_logical_current == 0;
}

extern "C" int dream_ch32_allocator_release_overlay(void) {
  if (overlay_logical_current != 0)
    return 0;
  if (overlay_logical_peak > statistics.overlay_peak_bytes)
    statistics.overlay_peak_bytes = overlay_logical_peak;
  dream_ch32_allocator_end_overlay_allocations();
  overlay_pool = {nullptr, 0, 0, 0, 0};
  overlay_logical_current = 0;
  overlay_spill_current = 0;
  statistics.capacity_bytes = primary_pool.capacity;
  statistics.overlay_capacity_bytes = 0;
  return 1;
}

extern "C" void
dream_ch32_allocator_get_stats(dream_ch32_allocator_stats *stats) {
  if (stats == nullptr)
    return;
  *stats = statistics;
  stats->largest_free_block = largest_free();
  stats->primary_largest_free_block = largest_free(primary_pool);
  stats->primary_current_bytes = primary_pool.current;
  stats->primary_peak_bytes = primary_pool.peak;
  stats->overlay_current_bytes = overlay_logical_current;
  stats->overlay_peak_bytes =
      overlay_logical_peak > statistics.overlay_peak_bytes
          ? overlay_logical_peak
          : statistics.overlay_peak_bytes;
  stats->overlay_spill_current_bytes = overlay_spill_current;
  stats->overlay_spill_peak_bytes = overlay_spill_peak;
  stats->overlay_largest_free_block = largest_free(overlay_pool);
}

extern "C" uint32_t dream_ch32_allocator_validate(void) {
  size_t primary_used = 0;
  size_t overlay_used = 0;
  uint32_t faults = structural_faults;
  faults |= validate_pool(primary_pool, &primary_used);
  faults |= validate_pool(overlay_pool, &overlay_used);
  if (static_cast<size_t>(current_phase) >= DREAM_ALLOC_PHASE_COUNT)
    faults |= DREAM_CH32_HEAP_CORRUPT_PHASE;
  for (size_t i = 0; i < site_count && i < kMaxSites; ++i) {
    if (sites[i].phase >= DREAM_ALLOC_PHASE_COUNT)
      faults |= DREAM_CH32_HEAP_CORRUPT_PHASE;
  }
  if (statistics.current_bytes != primary_used + overlay_used ||
      overlay_logical_current != overlay_used + overlay_spill_current ||
      overlay_spill_current > primary_used ||
      statistics.primary_capacity_bytes != primary_pool.capacity ||
      statistics.overlay_capacity_bytes != overlay_pool.capacity ||
      statistics.capacity_bytes != primary_pool.capacity +
                                       overlay_pool.capacity ||
      (active_pool != &primary_pool && active_pool != &overlay_pool))
    faults |= DREAM_CH32_HEAP_CORRUPT_ACCOUNTING;
  return faults;
}

extern "C" void dream_ch32_allocator_get_usage(
    size_t *current_bytes, size_t *peak_bytes, size_t *failed_allocations) {
  if (current_bytes != nullptr)
    *current_bytes = statistics.current_bytes;
  if (peak_bytes != nullptr)
    *peak_bytes = statistics.peak_bytes;
  if (failed_allocations != nullptr)
    *failed_allocations = statistics.failed_allocations;
}

extern "C" size_t
dream_ch32_allocator_get_sites(dream_ch32_alloc_site *output,
                               size_t capacity) {
  const size_t copied = output == nullptr ? 0 :
      (capacity < site_count ? capacity : site_count);
  for (size_t i = 0; i < copied; ++i) {
    output[i].caller = sites[i].caller;
    output[i].current_bytes = sites[i].current;
    output[i].peak_bytes = sites[i].peak;
#if DREAM_CH32_ALLOCATOR_MAX_SITES > 24
    output[i].primary_peak_snapshot_bytes = primary_peak_snapshot[i];
    for (size_t phase = 0; phase < DREAM_ALLOC_PHASE_COUNT; ++phase)
      output[i].phase_peak_snapshot_bytes[phase] =
          phase_peak_snapshot[phase][i];
#else
    output[i].primary_peak_snapshot_bytes = 0;
    memset(output[i].phase_peak_snapshot_bytes, 0,
           sizeof(output[i].phase_peak_snapshot_bytes));
#endif
    output[i].largest_request = sites[i].largest;
    output[i].allocation_count = sites[i].allocations;
    output[i].phase = sites[i].phase;
  }
  return site_count;
}

extern "C" size_t dream_ch32_allocator_get_primary_peak_live_allocations(
    dream_ch32_live_allocation *output, size_t capacity) {
#if DREAM_CH32_ALLOCATOR_MAX_SITES > 24
  const size_t copied = output == nullptr
                            ? 0
                            : (capacity < primary_peak_live_count
                                   ? capacity
                                   : primary_peak_live_count);
  for (size_t i = 0; i < copied; ++i)
    output[i] = primary_peak_live[i];
  return primary_peak_live_count;
#else
  (void)output;
  (void)capacity;
  return 0;
#endif
}

extern "C" dream_ch32_alloc_phase
dream_ch32_allocator_set_phase(dream_ch32_alloc_phase phase) {
  const dream_ch32_alloc_phase previous = current_phase;
  if (phase >= DREAM_ALLOC_BOOT && phase < DREAM_ALLOC_PHASE_COUNT)
    current_phase = phase;
  return previous;
}

extern "C" void dream_ch32_allocator_checkpoint_now(
    dream_ch32_allocator_checkpoint *checkpoint) {
  if (checkpoint == nullptr)
    return;
  checkpoint->allocation_count = statistics.allocation_count;
  checkpoint->free_count = statistics.free_count;
  checkpoint->failed_allocations = statistics.failed_allocations;
}

extern "C" int dream_ch32_allocator_checkpoint_is_quiet(
    const dream_ch32_allocator_checkpoint *checkpoint) {
  return checkpoint != nullptr &&
         checkpoint->allocation_count == statistics.allocation_count &&
         checkpoint->free_count == statistics.free_count &&
         checkpoint->failed_allocations == statistics.failed_allocations;
}

extern "C" void dream_ch32_allocator_freeze(void) { statistics.frozen = 1; }
extern "C" void dream_ch32_allocator_thaw(void) { statistics.frozen = 0; }

extern "C" void *dream_ch32_malloc(size_t bytes) {
  return allocate(bytes,
                  reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}

extern "C" void *dream_ch32_malloc_at(size_t bytes, uintptr_t caller) {
  return allocate(bytes, caller);
}

extern "C" void *dream_ch32_calloc(size_t count, size_t bytes) {
  if (count != 0 && bytes > SIZE_MAX / count) {
    account_failure(SIZE_MAX,
                    reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return nullptr;
  }
  const size_t total = count * bytes;
  void *result = allocate(
      total, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  if (result != nullptr)
    memset(result, 0, total);
  return result;
}

extern "C" void *dream_ch32_realloc(void *pointer, size_t bytes) {
  if (pointer == nullptr)
    return allocate(bytes,
                    reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  if (bytes == 0) {
    if (dream_ch32_special_free && dream_ch32_special_free(pointer))
      return nullptr;
    release(pointer);
    return nullptr;
  }
  /* Static codec buffers participate in the malloc/free contract too. Grow
     into ordinary storage when necessary; failure preserves the old buffer. */
  const size_t special_size = dream_ch32_special_size
                                  ? dream_ch32_special_size(pointer) : 0;
  if (special_size != 0) {
    if (bytes <= special_size)
      return pointer;
    void *replacement = allocate(
        bytes, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    if (replacement == nullptr)
      return nullptr;
    memcpy(replacement, pointer, special_size);
    dream_ch32_special_free(pointer);
    return replacement;
  }
  Pool *owner = nullptr;
  Block *block = find_live_block(pointer, &owner);
  if (block == nullptr) {
    ++statistics.invalid_frees;
    return nullptr;
  }
  const size_t old_size = block_size(block);
  if (bytes <= old_size)
    return pointer;
  void *replacement = allocate(
      bytes, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  if (replacement == nullptr)
    return nullptr;
  memcpy(replacement, pointer, old_size);
  release(pointer);
  return replacement;
}

extern "C" void dream_ch32_free(void *pointer) { release(pointer); }

extern "C" int dream_ch32_allocator_owns(const void *pointer) {
  if (pointer == nullptr)
    return 0;
  const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
  const auto in_pool = [address](const Pool &pool) {
    return pool.first != nullptr &&
           address >= reinterpret_cast<uintptr_t>(pool.first + 1) &&
           address < pool.end;
  };
  return in_pool(primary_pool) || in_pool(overlay_pool);
}

#if defined(DREAM_CH32_OVERRIDE_LIBC_ALLOCATOR)
/* Board/codec ports may provide one static large-object arena without teaching
   this general allocator about their linker map.  A null result means the
   normal deterministic heap remains authoritative. */
extern "C" void *dream_ch32_special_malloc(size_t) __attribute__((weak));

extern "C" void *malloc(size_t bytes) {
  if (dream_ch32_special_malloc != nullptr) {
    void *special = dream_ch32_special_malloc(bytes);
    if (special != nullptr)
      return special;
  }
  return dream_ch32_malloc(bytes);
}
extern "C" void *calloc(size_t count, size_t bytes) {
  return dream_ch32_calloc(count, bytes);
}
extern "C" void *realloc(void *pointer, size_t bytes) {
  return dream_ch32_realloc(pointer, bytes);
}
extern "C" void free(void *pointer) {
  if (dream_ch32_special_free != nullptr &&
      dream_ch32_special_free(pointer) != 0)
    return;
  dream_ch32_free(pointer);
}

/* Newlib's stdio and dtoa paths call the reentrant entry points directly,
   bypassing malloc(). Interpose those too so there is exactly one heap. */
struct _reent;
extern "C" void *_malloc_r(struct _reent *, size_t bytes) {
  return dream_ch32_malloc(bytes);
}
extern "C" void *_calloc_r(struct _reent *, size_t count, size_t bytes) {
  return dream_ch32_calloc(count, bytes);
}
extern "C" void *_realloc_r(struct _reent *, void *pointer, size_t bytes) {
  return dream_ch32_realloc(pointer, bytes);
}
extern "C" void _free_r(struct _reent *, void *pointer) {
  dream_ch32_free(pointer);
}

void *operator new(size_t bytes) {
  void *result = allocate(
      bytes, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
  if (result == nullptr)
    allocation_panic();
  return result;
}
void *operator new[](size_t bytes) { return ::operator new(bytes); }
void *operator new(size_t bytes, const std::nothrow_t &) noexcept {
  return allocate(bytes,
                  reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}
void *operator new[](size_t bytes, const std::nothrow_t &) noexcept {
  return allocate(bytes,
                  reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}
void operator delete(void *pointer) noexcept { release(pointer); }
void operator delete[](void *pointer) noexcept { release(pointer); }
void operator delete(void *pointer, size_t) noexcept { release(pointer); }
void operator delete[](void *pointer, size_t) noexcept { release(pointer); }
void operator delete(void *pointer, const std::nothrow_t &) noexcept {
  release(pointer);
}
void operator delete[](void *pointer, const std::nothrow_t &) noexcept {
  release(pointer);
}

/* libstdc++ containers still reference these helpers in -fno-exceptions
   builds. On this appliance they are fatal programming/resource errors; a
   local trap avoids retaining exception allocation, RTTI and unwind support. */
namespace std {
[[noreturn]] void __throw_bad_alloc() { allocation_panic(); }
[[noreturn]] void __throw_bad_array_new_length() { allocation_panic(); }
[[noreturn]] void __throw_logic_error(const char *) { allocation_panic(); }
[[noreturn]] void __throw_length_error(const char *) { allocation_panic(); }
[[noreturn]] void __throw_out_of_range(const char *) { allocation_panic(); }
[[noreturn]] void __throw_out_of_range_fmt(const char *, ...) {
  allocation_panic();
}
}  // namespace std

/* libstdc++'s precompiled basic_string routines contain landing pads even
   when their callers are compiled with -fno-exceptions. All possible throws
   above are fatal on this fixed appliance, so unwinding is unreachable. Keep
   those archive references from retaining libsupc++ and the DWARF unwinder. */
extern "C" [[noreturn]] void _Unwind_Resume(void *) { allocation_panic(); }
extern "C" int __gxx_personality_v0(...) {
  allocation_panic();
}
extern "C" void *__cxa_begin_catch(void *) { allocation_panic(); }
extern "C" void __cxa_end_catch() { allocation_panic(); }
extern "C" [[noreturn]] void __cxa_rethrow() { allocation_panic(); }
extern "C" [[noreturn]] void __cxa_call_terminate(void *) {
  allocation_panic();
}
extern "C" [[noreturn]] void __cxa_pure_virtual() { allocation_panic(); }
#endif
