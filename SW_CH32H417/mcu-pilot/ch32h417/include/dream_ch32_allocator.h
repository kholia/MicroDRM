#ifndef DREAM_CH32_ALLOCATOR_H
#define DREAM_CH32_ALLOCATOR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  DREAM_ALLOC_BOOT,
  DREAM_ALLOC_RECEIVER_INIT,
  DREAM_ALLOC_ACQUISITION,
  DREAM_ALLOC_STEADY_STATE,
  DREAM_ALLOC_AUDIO,
  DREAM_ALLOC_JOURNALINE,
  DREAM_ALLOC_PHASE_COUNT
} dream_ch32_alloc_phase;

typedef struct {
  size_t capacity_bytes;
  size_t current_bytes;
  size_t peak_bytes;
  size_t largest_free_block;
  size_t primary_capacity_bytes;
  size_t primary_current_bytes;
  size_t primary_peak_bytes;
  size_t primary_largest_free_block;
  size_t overlay_capacity_bytes;
  size_t overlay_current_bytes;
  size_t overlay_peak_bytes;
  size_t overlay_spill_current_bytes;
  size_t overlay_spill_peak_bytes;
  size_t overlay_largest_free_block;
  size_t allocation_count;
  size_t free_count;
  size_t failed_allocations;
  size_t last_failed_request;
  size_t largest_failed_request;
  uintptr_t last_failed_caller;
  size_t invalid_frees;
  size_t post_freeze_allocations;
  size_t phase_allocation_count[DREAM_ALLOC_PHASE_COUNT];
  size_t phase_failed_allocation_count[DREAM_ALLOC_PHASE_COUNT];
  size_t phase_peak_bytes[DREAM_ALLOC_PHASE_COUNT];
  int frozen;
} dream_ch32_allocator_stats;

typedef struct {
  size_t allocation_count;
  size_t free_count;
  size_t failed_allocations;
} dream_ch32_allocator_checkpoint;

typedef struct {
  uintptr_t caller;
  size_t current_bytes;
  size_t peak_bytes;
  size_t primary_peak_snapshot_bytes;
  size_t phase_peak_snapshot_bytes[DREAM_ALLOC_PHASE_COUNT];
  size_t largest_request;
  size_t allocation_count;
  uint8_t phase;
} dream_ch32_alloc_site;

typedef struct {
  uintptr_t caller;
  size_t charged_bytes;
  uint8_t phase;
} dream_ch32_live_allocation;

enum {
  DREAM_CH32_HEAP_CORRUPT_BOUNDS = 1u << 0,
  DREAM_CH32_HEAP_CORRUPT_LINKS = 1u << 1,
  DREAM_CH32_HEAP_CORRUPT_BLOCK = 1u << 2,
  DREAM_CH32_HEAP_CORRUPT_ACCOUNTING = 1u << 3,
  DREAM_CH32_HEAP_CORRUPT_COALESCING = 1u << 4,
  DREAM_CH32_HEAP_CORRUPT_PHASE = 1u << 5,
};

/* The arena contains both allocator metadata and payload. */
void dream_ch32_allocator_init(void *memory, size_t bytes);

/* Temporarily add a discontiguous arena and direct new allocations into it.
   If that arena fills, allocation may spill into free primary-arena space.
   Existing allocations in either arena remain valid and free() discovers
   their owner. release_overlay() succeeds only after every overlay-backed or
   spilled object has been destroyed, making phase overlap a checked invariant. */
int dream_ch32_allocator_begin_overlay(void *memory, size_t bytes);
void dream_ch32_allocator_end_overlay_allocations(void);
int dream_ch32_allocator_overlay_is_empty(void);
int dream_ch32_allocator_release_overlay(void);
void dream_ch32_allocator_get_stats(dream_ch32_allocator_stats *stats);
/* Bounded, allocation-free structural audit for long-running firmware. A
   nonzero bitmask means allocator metadata or accounting was corrupted. */
uint32_t dream_ch32_allocator_validate(void);
/* Constant-time hot-path snapshot: unlike get_stats(), this does not walk the
   free lists to calculate largest extents. */
void dream_ch32_allocator_get_usage(size_t *current_bytes, size_t *peak_bytes,
                                    size_t *failed_allocations);
size_t dream_ch32_allocator_get_sites(dream_ch32_alloc_site *sites,
                                      size_t capacity);
/* Native profiling builds retain the individual primary-arena blocks that
   were live at the primary high-water mark. Target builds return zero. */
size_t dream_ch32_allocator_get_primary_peak_live_allocations(
    dream_ch32_live_allocation *allocations, size_t capacity);

dream_ch32_alloc_phase
dream_ch32_allocator_set_phase(dream_ch32_alloc_phase phase);

/* Take a cheap monotonic-counter snapshot.  A quiet checkpoint proves that a
   bounded section performed no allocation, free, or failed allocation without
   changing allocator behavior (unlike freeze(), which deliberately rejects
   allocations). */
void dream_ch32_allocator_checkpoint_now(
    dream_ch32_allocator_checkpoint *checkpoint);
int dream_ch32_allocator_checkpoint_is_quiet(
    const dream_ch32_allocator_checkpoint *checkpoint);

/* Reject subsequent allocations. Useful after the service configuration has
   stabilized to prove that the steady-state receiver is allocation-free. */
void dream_ch32_allocator_freeze(void);
void dream_ch32_allocator_thaw(void);

void *dream_ch32_malloc(size_t bytes);
/* Same allocation path with an explicit call site, used by the native
   bounded-heap replay's global operator new. */
void *dream_ch32_malloc_at(size_t bytes, uintptr_t caller);
void *dream_ch32_calloc(size_t count, size_t bytes);
void *dream_ch32_realloc(void *pointer, size_t bytes);
void dream_ch32_free(void *pointer);
int dream_ch32_allocator_owns(const void *pointer);

#ifdef __cplusplus
}
#endif

#endif
