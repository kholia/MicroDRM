#ifndef FDK_CH32_ALLOCATOR_H
#define FDK_CH32_ALLOCATOR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  size_t capacity_bytes;
  size_t current_bytes;
  size_t peak_bytes;
  size_t allocation_count;
  size_t failed_allocations;
  size_t last_failed_bytes;
  int last_failed_section;
  unsigned int last_failed_overlay_tag;
  int last_failure_while_bulk_claimed;
  size_t largest_free_block;
  size_t fast_capacity_bytes;
  size_t fast_peak_bytes;
  size_t fast_largest_free_block;
  size_t bulk_capacity_bytes;
  size_t bulk_peak_bytes;
  size_t bulk_largest_free_block;
  int bulk_claimed;
} fdk_ch32_allocator_stats;

typedef struct {
  size_t charged_bytes;
  size_t requested_bytes;
  uintptr_t caller;
  int section;
  unsigned int overlay_tag;
  unsigned int pool;
} fdk_ch32_live_allocation;

enum {
  FDK_CH32_HEAP_CORRUPT_BOUNDS = 1u << 0,
  FDK_CH32_HEAP_CORRUPT_LINKS = 1u << 1,
  FDK_CH32_HEAP_CORRUPT_BLOCK = 1u << 2,
  FDK_CH32_HEAP_CORRUPT_ACCOUNTING = 1u << 3,
  FDK_CH32_HEAP_CORRUPT_COALESCING = 1u << 4,
  FDK_CH32_HEAP_CORRUPT_OVERLAY = 1u << 5,
};

/* Register the two discontiguous SRAM pools used by the CH32H417 port. */
void fdk_ch32_allocator_init(void *fast_memory, size_t fast_bytes,
                             void *bulk_memory, size_t bulk_bytes);

void fdk_ch32_allocator_get_stats(fdk_ch32_allocator_stats *stats);
/* Bounded, allocation-free structural audit for long-running firmware. The
   borrowed bulk pool is deliberately skipped while DREAM owns it. */
uint32_t fdk_ch32_allocator_validate(void);
/* Constant-time usage counters for real-time telemetry. */
void fdk_ch32_allocator_get_usage(size_t *current_bytes, size_t *peak_bytes,
                                  size_t *failed_allocations);
/* Enumerate currently live blocks for hosted memory forensics. The firmware
   does not call this routine, so --gc-sections removes it from the image. */
size_t fdk_ch32_allocator_get_live_allocations(
    fdk_ch32_live_allocation *allocations, size_t capacity);

/* Hand the bulk arena to the DRM acquisition phase.  Claiming fails while
   any FDK bulk/overlay allocation is live.  While claimed, FDK allocation
   never touches the bulk memory.  Releasing reconstructs its allocator
   metadata after the borrower has destroyed all of its objects. */
int fdk_ch32_allocator_claim_bulk(void);
int fdk_ch32_allocator_release_bulk(void);

/* FDK_CUSTOM_ALLOCATOR integration hooks. */
void *FDK_port_calloc(unsigned int count, unsigned int size, int section);
void FDK_port_free(void *ptr);
void *FDK_port_calloc_overlay(unsigned int count, unsigned int size,
                              int section, unsigned int tag);
void FDK_port_free_overlay(void *ptr, unsigned int tag);

#ifdef __cplusplus
}
#endif

#endif
