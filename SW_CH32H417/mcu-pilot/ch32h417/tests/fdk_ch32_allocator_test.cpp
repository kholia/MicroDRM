#include "fdk_ch32_allocator.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>

struct alignas(8) FdkTestBlock {
  size_t size_flags;
  FdkTestBlock *previous;
  FdkTestBlock *next;
};

int main() {
  alignas(8) uint8_t fast[512];
  alignas(8) uint8_t bulk[2048];
  fdk_ch32_allocator_init(fast, sizeof(fast), bulk, sizeof(bulk));
  assert(fdk_ch32_allocator_validate() == 0);
  FdkTestBlock *initial = reinterpret_cast<FdkTestBlock *>(fast);
  const size_t intact_size = initial->size_flags;
  initial->size_flags -= 8;
  assert(fdk_ch32_allocator_validate() != 0);
  initial->size_flags = intact_size;
  assert(fdk_ch32_allocator_validate() == 0);

  /* Alignment must never turn a near-UINT_MAX request into a tiny block.
     The overlay case also catches 64-bit host-to-32-bit delegation truncation. */
  assert(FDK_port_calloc(1, UINT_MAX, 0) == nullptr);
  assert(FDK_port_calloc_overlay(UINT_MAX, UINT_MAX, 0, 0) == nullptr);
  assert(fdk_ch32_allocator_validate() == 0);

  void *live_bulk = FDK_port_calloc(1, 800, 0);
  assert(live_bulk != nullptr);
  assert(fdk_ch32_allocator_claim_bulk() == 0);
  FDK_port_free(live_bulk);

  void *live_fast = FDK_port_calloc(1, 64, 0x2000);
  assert(live_fast != nullptr);
  assert(fdk_ch32_allocator_claim_bulk() == 0);
  FDK_port_free(live_fast);

  assert(fdk_ch32_allocator_claim_bulk() == 1);
  assert(fdk_ch32_allocator_validate() == 0);
  fdk_ch32_allocator_stats stats{};
  fdk_ch32_allocator_get_stats(&stats);
  assert(stats.bulk_claimed == 1);
  assert(stats.bulk_largest_free_block == 0);

  /* Bulk requests may use fast as a last resort, but never borrowed SRAM. */
  void *small = FDK_port_calloc(1, 64, 0);
  assert(small != nullptr);
  void *too_large = FDK_port_calloc(1, 1024, 0);
  assert(too_large == nullptr);
  FDK_port_free(small);

  /* Simulate the borrower's incompatible allocator metadata. */
  for (size_t i = 0; i < 64; ++i)
    bulk[i] = 0xa5;
  assert(fdk_ch32_allocator_validate() == 0);
  fdk_ch32_allocator_get_stats(&stats);  // must not traverse borrowed metadata
  assert(stats.bulk_largest_free_block == 0);
  assert(fdk_ch32_allocator_release_bulk() == 1);
  void *after_handoff = FDK_port_calloc(1, 1200, 0);
  assert(after_handoff != nullptr);
  FDK_port_free(after_handoff);
  assert(fdk_ch32_allocator_validate() == 0);
  return 0;
}
