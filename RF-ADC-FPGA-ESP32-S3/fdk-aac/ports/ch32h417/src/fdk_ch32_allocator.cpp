#include "fdk_ch32_allocator.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

namespace {

constexpr size_t kAlignment = 8;
constexpr size_t kUsed = 1;
constexpr int32_t kSectDataL1 = 0x2000;
constexpr int32_t kSectDataL1A = 0x2002;
constexpr int32_t kSectDataL1B = 0x2003;
constexpr size_t kOverlaySlots = 9;

struct alignas(kAlignment) Block {
  size_t size_flags;
  Block *previous;
  Block *next;
};

struct Pool {
  Block *first;
  uintptr_t end;
  size_t capacity;
  size_t current;
  size_t peak;
};

Pool pools[2];
struct Overlay {
  void *pointer;
  size_t bytes;
  size_t references;
};
Overlay overlays[kOverlaySlots];
size_t capacity;
size_t current;
size_t peak;
size_t allocations;
size_t failures;
bool bulk_claimed;
size_t last_failed_bytes;
int last_failed_section;
unsigned int last_failed_overlay_tag;
bool last_failure_while_bulk_claimed;

#ifdef FDK_CH32_ALLOCATOR_PROFILE
struct LiveMeta {
  void *pointer;
  size_t requested;
  uintptr_t caller;
  int section;
  unsigned int overlay_tag;
};
LiveMeta live_meta[192];

void remember(void *pointer, size_t requested, uintptr_t caller, int section,
              unsigned int overlay_tag = UINT32_MAX) {
  if (pointer == nullptr)
    return;
  for (LiveMeta &meta : live_meta) {
    if (meta.pointer == nullptr || meta.pointer == pointer) {
      meta = {pointer, requested, caller, section, overlay_tag};
      return;
    }
  }
}

void forget(void *pointer) {
  for (LiveMeta &meta : live_meta) {
    if (meta.pointer == pointer) {
      meta = {};
      return;
    }
  }
}

const LiveMeta *metadata(const void *pointer) {
  for (const LiveMeta &meta : live_meta)
    if (meta.pointer == pointer)
      return &meta;
  return nullptr;
}
#endif

void account_failure(size_t bytes, int section,
                     unsigned int overlay_tag = UINT32_MAX) {
  ++failures;
  last_failed_bytes = bytes;
  last_failed_section = section;
  last_failed_overlay_tag = overlay_tag;
  last_failure_while_bulk_claimed = bulk_claimed;
}

size_t align_up(size_t value) {
  return (value + kAlignment - 1) & ~(kAlignment - 1);
}

bool checked_allocation_bytes(unsigned int count, unsigned int size,
                              size_t *bytes) {
  /* The public FDK allocator ABI uses unsigned-int dimensions.  Keep native
     profiling behavior identical to the 32-bit MCU and leave enough room for
     alignment; otherwise UINT_MAX can wrap to a tiny successful allocation
     on target, or an overlay request can truncate when it is delegated. */
  constexpr size_t kLargestRequest = UINT_MAX - (kAlignment - 1);
  if (count != 0 && size > kLargestRequest / count)
    return false;
  *bytes = align_up(static_cast<size_t>(count) * size);
  if (*bytes == 0)
    *bytes = kAlignment;
  return true;
}

size_t block_size(const Block *block) { return block->size_flags & ~kUsed; }
bool block_used(const Block *block) { return (block->size_flags & kUsed) != 0; }

void initialize_pool(Pool &pool, void *memory, size_t bytes,
                     bool account_capacity = true) {
  uintptr_t start = reinterpret_cast<uintptr_t>(memory);
  const uintptr_t aligned = (start + kAlignment - 1) & ~(kAlignment - 1);
  const size_t skipped = aligned - start;
  if (memory == nullptr || bytes <= skipped + sizeof(Block)) {
    pool = {nullptr, 0, 0, 0, 0};
    return;
  }
  bytes = (bytes - skipped) & ~(kAlignment - 1);
  pool.first = reinterpret_cast<Block *>(aligned);
  pool.end = aligned + bytes;
  pool.first->size_flags = bytes - sizeof(Block);
  pool.first->previous = nullptr;
  pool.first->next = nullptr;
  pool.capacity = bytes;
  pool.current = 0;
  pool.peak = 0;
  if (account_capacity)
    capacity += bytes;
}

void *allocate_from(Pool &pool, size_t bytes) {
  for (Block *block = pool.first; block != nullptr; block = block->next) {
    const size_t available = block_size(block);
    if (block_used(block) || available < bytes)
      continue;

    const size_t remainder = available - bytes;
    if (remainder >= sizeof(Block) + kAlignment) {
      auto *split = reinterpret_cast<Block *>(
          reinterpret_cast<uint8_t *>(block + 1) + bytes);
      split->size_flags = remainder - sizeof(Block);
      split->previous = block;
      split->next = block->next;
      if (split->next != nullptr)
        split->next->previous = split;
      block->next = split;
      block->size_flags = bytes;
    }
    block->size_flags |= kUsed;
    current += block_size(block) + sizeof(Block);
    pool.current += block_size(block) + sizeof(Block);
    if (current > peak)
      peak = current;
    if (pool.current > pool.peak)
      pool.peak = pool.current;
    ++allocations;
    void *result = block + 1;
    memset(result, 0, block_size(block));
    return result;
  }
  return nullptr;
}

bool contains(const Pool &pool, const Block *block) {
  const uintptr_t address = reinterpret_cast<uintptr_t>(block);
  return pool.first != nullptr && address >= reinterpret_cast<uintptr_t>(pool.first) &&
         pool.end >= sizeof(Block) && address <= pool.end - sizeof(Block);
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
  const size_t fast = largest_free(pools[0]);
  /* DREAM owns incompatible metadata while bulk is claimed.  Even a
     read-only allocator-stat query must not traverse it. */
  const size_t bulk = bulk_claimed ? 0 : largest_free(pools[1]);
  return fast > bulk ? fast : bulk;
}

uint32_t validate_pool(const Pool &pool, size_t *used_bytes) {
  *used_bytes = 0;
  if (pool.first == nullptr) {
    return pool.end == 0 && pool.capacity == 0 && pool.current == 0
               ? 0
               : FDK_CH32_HEAP_CORRUPT_BOUNDS;
  }

  const uintptr_t start = reinterpret_cast<uintptr_t>(pool.first);
  if ((start & (kAlignment - 1)) != 0 || pool.end <= start ||
      pool.capacity != pool.end - start ||
      pool.capacity < sizeof(Block) + kAlignment)
    return FDK_CH32_HEAP_CORRUPT_BOUNDS;

  uint32_t faults = 0;
  Block *previous = nullptr;
  Block *block = pool.first;
  bool previous_was_free = false;
  const size_t maximum_blocks = pool.capacity / sizeof(Block) + 1;
  size_t visited = 0;
  while (block != nullptr) {
    if (++visited > maximum_blocks)
      return faults | FDK_CH32_HEAP_CORRUPT_LINKS;
    const uintptr_t address = reinterpret_cast<uintptr_t>(block);
    if ((address & (kAlignment - 1)) != 0 || address < start ||
        address > pool.end - sizeof(Block))
      return faults | FDK_CH32_HEAP_CORRUPT_BOUNDS;
    if (block->previous != previous)
      faults |= FDK_CH32_HEAP_CORRUPT_LINKS;

    const size_t bytes = block_size(block);
    const uintptr_t payload = address + sizeof(Block);
    if (bytes < kAlignment || (bytes & (kAlignment - 1)) != 0 ||
        bytes > pool.end - payload)
      return faults | FDK_CH32_HEAP_CORRUPT_BLOCK;
    const uintptr_t next_address = payload + bytes;
    if (block->next != nullptr) {
      if (reinterpret_cast<uintptr_t>(block->next) != next_address ||
          next_address >= pool.end)
        return faults | FDK_CH32_HEAP_CORRUPT_LINKS;
    } else if (next_address != pool.end) {
      faults |= FDK_CH32_HEAP_CORRUPT_BOUNDS;
    }

    const bool used = block_used(block);
    if (!used && previous_was_free)
      faults |= FDK_CH32_HEAP_CORRUPT_COALESCING;
    if (used) {
      const size_t charged = bytes + sizeof(Block);
      if (*used_bytes > SIZE_MAX - charged)
        return faults | FDK_CH32_HEAP_CORRUPT_ACCOUNTING;
      *used_bytes += charged;
    }
    previous_was_free = !used;
    previous = block;
    block = block->next;
  }
  if (*used_bytes != pool.current)
    faults |= FDK_CH32_HEAP_CORRUPT_ACCOUNTING;
  return faults;
}

}  // namespace

extern "C" void fdk_ch32_allocator_init(void *fast_memory, size_t fast_bytes,
                                          void *bulk_memory,
                                          size_t bulk_bytes) {
  pools[0] = {nullptr, 0, 0, 0, 0};
  pools[1] = {nullptr, 0, 0, 0, 0};
  capacity = current = peak = allocations = failures = 0;
  bulk_claimed = false;
  last_failed_bytes = 0;
  last_failed_section = 0;
  last_failed_overlay_tag = UINT32_MAX;
  last_failure_while_bulk_claimed = false;
  memset(overlays, 0, sizeof(overlays));
#ifdef FDK_CH32_ALLOCATOR_PROFILE
  memset(live_meta, 0, sizeof(live_meta));
#endif
  initialize_pool(pools[0], fast_memory, fast_bytes);
  initialize_pool(pools[1], bulk_memory, bulk_bytes);
}

extern "C" void *FDK_port_calloc(unsigned int count, unsigned int size,
                                  int section) {
  size_t bytes = 0;
  if (!checked_allocation_bytes(count, size, &bytes)) {
    account_failure(SIZE_MAX, section);
    return nullptr;
  }

  const bool wants_fast = section == kSectDataL1 || section == kSectDataL1A ||
                          section == kSectDataL1B;
  const unsigned first = wants_fast ? 0 : 1;
  void *result = (first != 1 || !bulk_claimed)
      ? allocate_from(pools[first], bytes) : nullptr;
  if (result == nullptr && (1 - first != 1 || !bulk_claimed))
    result = allocate_from(pools[1 - first], bytes);
  if (result == nullptr)
    account_failure(bytes, section);
#ifdef FDK_CH32_ALLOCATOR_PROFILE
  remember(result, bytes,
           reinterpret_cast<uintptr_t>(__builtin_return_address(0)), section);
#endif
  return result;
}

extern "C" void FDK_port_free(void *ptr) {
  if (ptr == nullptr)
    return;
  auto *block = reinterpret_cast<Block *>(ptr) - 1;
  Pool *owner = nullptr;
  for (size_t i = 0; i < 2; ++i) {
    if (i == 1 && bulk_claimed)
      continue;
    Pool &pool = pools[i];
    if (contains(pool, block)) {
      owner = &pool;
      break;
    }
  }
  if (owner == nullptr || !block_used(block))
    return;

#ifdef FDK_CH32_ALLOCATOR_PROFILE
  forget(ptr);
#endif

  current -= block_size(block) + sizeof(Block);
  owner->current -= block_size(block) + sizeof(Block);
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
    previous->size_flags = block_size(previous) + sizeof(Block) + block_size(block);
    previous->next = block->next;
    if (previous->next != nullptr)
      previous->next->previous = previous;
  }
  (void)owner;
}

extern "C" int fdk_ch32_allocator_claim_bulk(void) {
  if (bulk_claimed)
    return 1;
  /* A codec that somehow retained only L1 allocations is still live.  Make
     that lifecycle bug fatal at the handoff instead of tolerating a partial
     decoder beside acquisition. */
  if (pools[1].first == nullptr || current != 0)
    return 0;
  for (const Overlay &overlay : overlays) {
    if (overlay.pointer != nullptr || overlay.references != 0)
      return 0;
  }
  bulk_claimed = true;
  return 1;
}

extern "C" int fdk_ch32_allocator_release_bulk(void) {
  if (!bulk_claimed)
    return 1;
  if (current != 0)
    return 0;
  void *memory = pools[1].first;
  const size_t bytes = pools[1].capacity;
  const size_t saved_peak = pools[1].peak;
  initialize_pool(pools[1], memory, bytes, false);
  pools[1].peak = saved_peak;
  bulk_claimed = false;
  return pools[1].first != nullptr;
}

extern "C" void *FDK_port_calloc_overlay(unsigned int count,
                                            unsigned int size, int section,
                                            unsigned int tag) {
  size_t bytes = 0;
  if (tag >= kOverlaySlots ||
      !checked_allocation_bytes(count, size, &bytes)) {
    account_failure(SIZE_MAX, section, tag);
    return nullptr;
  }
  Overlay &overlay = overlays[tag];
  if (overlay.pointer != nullptr) {
    if (bytes > overlay.bytes) {
      account_failure(bytes, section, tag);
      return nullptr;
    }
    ++overlay.references;
    memset(overlay.pointer, 0, overlay.bytes);
    return overlay.pointer;
  }
  overlay.pointer = FDK_port_calloc(1, static_cast<uint32_t>(bytes), section);
  if (overlay.pointer != nullptr) {
    overlay.bytes = bytes;
    overlay.references = 1;
#ifdef FDK_CH32_ALLOCATOR_PROFILE
    remember(overlay.pointer, bytes,
             reinterpret_cast<uintptr_t>(__builtin_return_address(0)), section,
             tag);
#endif
  }
  return overlay.pointer;
}

extern "C" void FDK_port_free_overlay(void *ptr, unsigned int tag) {
  if (ptr == nullptr || tag >= kOverlaySlots)
    return;
  Overlay &overlay = overlays[tag];
  if (overlay.pointer != ptr || overlay.references == 0)
    return;
  if (--overlay.references == 0) {
    FDK_port_free(overlay.pointer);
    overlay = {nullptr, 0, 0};
  }
}

extern "C" void
fdk_ch32_allocator_get_stats(fdk_ch32_allocator_stats *stats) {
  if (stats == nullptr)
    return;
  stats->capacity_bytes = capacity;
  stats->current_bytes = current;
  stats->peak_bytes = peak;
  stats->allocation_count = allocations;
  stats->failed_allocations = failures;
  stats->last_failed_bytes = last_failed_bytes;
  stats->last_failed_section = last_failed_section;
  stats->last_failed_overlay_tag = last_failed_overlay_tag;
  stats->last_failure_while_bulk_claimed =
      last_failure_while_bulk_claimed ? 1 : 0;
  stats->largest_free_block = largest_free();
  stats->fast_capacity_bytes = pools[0].capacity;
  stats->fast_peak_bytes = pools[0].peak;
  stats->fast_largest_free_block = largest_free(pools[0]);
  stats->bulk_capacity_bytes = pools[1].capacity;
  stats->bulk_peak_bytes = pools[1].peak;
  stats->bulk_largest_free_block = bulk_claimed ? 0 : largest_free(pools[1]);
  stats->bulk_claimed = bulk_claimed ? 1 : 0;
}

extern "C" uint32_t fdk_ch32_allocator_validate(void) {
  size_t fast_used = 0;
  size_t bulk_used = 0;
  uint32_t faults = validate_pool(pools[0], &fast_used);
  if (!bulk_claimed)
    faults |= validate_pool(pools[1], &bulk_used);
  else if (pools[1].current != 0)
    faults |= FDK_CH32_HEAP_CORRUPT_ACCOUNTING;

  if (capacity != pools[0].capacity + pools[1].capacity ||
      current != fast_used + bulk_used)
    faults |= FDK_CH32_HEAP_CORRUPT_ACCOUNTING;

  for (const Overlay &overlay : overlays) {
    if (overlay.pointer == nullptr) {
      if (overlay.bytes != 0 || overlay.references != 0)
        faults |= FDK_CH32_HEAP_CORRUPT_OVERLAY;
      continue;
    }
    if (overlay.bytes == 0 || overlay.references == 0 || bulk_claimed) {
      faults |= FDK_CH32_HEAP_CORRUPT_OVERLAY;
      continue;
    }
    const uintptr_t pointer = reinterpret_cast<uintptr_t>(overlay.pointer);
    if (pointer < sizeof(Block)) {
      faults |= FDK_CH32_HEAP_CORRUPT_OVERLAY;
      continue;
    }
    const Block *block = reinterpret_cast<const Block *>(pointer - sizeof(Block));
    const Pool *owner = contains(pools[0], block)
                            ? &pools[0]
                            : (contains(pools[1], block) ? &pools[1] : nullptr);
    if (owner == nullptr || !block_used(block) ||
        overlay.bytes > block_size(block))
      faults |= FDK_CH32_HEAP_CORRUPT_OVERLAY;
  }
  return faults;
}

extern "C" void fdk_ch32_allocator_get_usage(
    size_t *current_bytes, size_t *peak_bytes, size_t *failed_allocations) {
  if (current_bytes != nullptr)
    *current_bytes = current;
  if (peak_bytes != nullptr)
    *peak_bytes = peak;
  if (failed_allocations != nullptr)
    *failed_allocations = failures;
}

extern "C" size_t fdk_ch32_allocator_get_live_allocations(
    fdk_ch32_live_allocation *output, size_t output_capacity) {
  size_t count = 0;
  for (unsigned int pool_index = 0; pool_index < 2; ++pool_index) {
    if (pool_index == 1 && bulk_claimed)
      continue;
    for (Block *block = pools[pool_index].first; block != nullptr;
         block = block->next) {
      if (!block_used(block))
        continue;
      if (output != nullptr && count < output_capacity) {
        output[count].charged_bytes = block_size(block) + sizeof(Block);
        output[count].pool = pool_index;
#ifdef FDK_CH32_ALLOCATOR_PROFILE
        const LiveMeta *meta = metadata(block + 1);
        output[count].requested_bytes = meta != nullptr ? meta->requested : 0;
        output[count].caller = meta != nullptr ? meta->caller : 0;
        output[count].section = meta != nullptr ? meta->section : 0;
        output[count].overlay_tag =
            meta != nullptr ? meta->overlay_tag : UINT32_MAX;
#else
        output[count].requested_bytes = 0;
        output[count].caller = 0;
        output[count].section = 0;
        output[count].overlay_tag = UINT32_MAX;
#endif
      }
      ++count;
    }
  }
  return count;
}
