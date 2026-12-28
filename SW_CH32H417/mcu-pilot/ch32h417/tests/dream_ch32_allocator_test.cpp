#include "dream_ch32_allocator.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

alignas(16) static uint8_t target_primary[218 * 1024];
alignas(16) static uint8_t target_overlay[174 * 1024];
alignas(16) static uint8_t static_buffer[64];
static bool static_claimed;
extern "C" size_t dream_ch32_special_size(const void *pointer) {
  return pointer == static_buffer && static_claimed ? sizeof(static_buffer) : 0;
}
extern "C" int dream_ch32_special_free(void *pointer) {
  if (pointer != static_buffer) return 0;
  static_claimed = false;
  return 1;
}

struct alignas(16) DreamTestBlock {
  size_t size_flags;
  DreamTestBlock *previous;
  DreamTestBlock *next;
  uint16_t site;
  uint8_t phase;
  uint8_t reserved;
};

int main() {
  alignas(16) uint8_t arena[2048];
  alignas(16) uint8_t overlay[1024];
  dream_ch32_allocator_init(arena, sizeof(arena));
  assert(dream_ch32_allocator_validate() == 0);
  DreamTestBlock *initial = reinterpret_cast<DreamTestBlock *>(arena);
  const size_t intact_size = initial->size_flags;
  initial->size_flags -= 8;
  assert(dream_ch32_allocator_validate() != 0);
  initial->size_flags = intact_size;
  assert(dream_ch32_allocator_validate() == 0);

  dream_ch32_allocator_stats stats{};
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.capacity_bytes == sizeof(arena));
  assert(stats.current_bytes == 0);

  dream_ch32_allocator_set_phase(DREAM_ALLOC_RECEIVER_INIT);
  void *a = dream_ch32_malloc(101);
  void *b = dream_ch32_calloc(17, 3);
  assert(a != nullptr && b != nullptr);
  assert((reinterpret_cast<uintptr_t>(a) & 15U) == 0);
  assert((reinterpret_cast<uintptr_t>(b) & 15U) == 0);
  assert(dream_ch32_allocator_validate() == 0);
  for (size_t i = 0; i < 51; ++i)
    assert(static_cast<uint8_t *>(b)[i] == 0);
  memset(a, 0x5a, 101);

  /* Neither an unaligned pointer nor an aligned interior pointer may be
     mistaken for allocator metadata, even when payload bytes have bit zero
     set like a used-block flag. */
  dream_ch32_allocator_get_stats(&stats);
  const size_t current_before_invalid_free = stats.current_bytes;
  dream_ch32_free(static_cast<uint8_t *>(a) + 12);
  dream_ch32_free(static_cast<uint8_t *>(a) + 16);
  assert(dream_ch32_realloc(static_cast<uint8_t *>(a) + 16, 400) == nullptr);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.invalid_frees == 3);
  assert(stats.current_bytes == current_before_invalid_free);
  assert(dream_ch32_allocator_validate() == 0);

  a = dream_ch32_realloc(a, 301);
  assert(a != nullptr);
  for (size_t i = 0; i < 101; ++i)
    assert(static_cast<uint8_t *>(a)[i] == 0x5a);

  dream_ch32_allocator_get_stats(&stats);
  assert(stats.peak_bytes > stats.current_bytes);
  assert(stats.allocation_count == 3);
  assert(stats.free_count == 1);
  assert(stats.failed_allocations == 0);
  assert(stats.phase_allocation_count[DREAM_ALLOC_RECEIVER_INIT] == 3);
  assert(stats.phase_failed_allocation_count[DREAM_ALLOC_RECEIVER_INIT] == 0);
  assert(stats.phase_peak_bytes[DREAM_ALLOC_RECEIVER_INIT] != 0);

  dream_ch32_free(b);
  dream_ch32_free(a);
  assert(dream_ch32_allocator_validate() == 0);
  dream_ch32_allocator_checkpoint checkpoint{};
  dream_ch32_allocator_checkpoint_now(&checkpoint);
  assert(dream_ch32_allocator_checkpoint_is_quiet(&checkpoint) == 1);
  void *activity = dream_ch32_malloc(8);
  assert(activity != nullptr);
  assert(dream_ch32_allocator_checkpoint_is_quiet(&checkpoint) == 0);
  dream_ch32_free(activity);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.current_bytes == 0);
  assert(stats.largest_free_block + 16 <= stats.capacity_bytes);

  dream_ch32_allocator_freeze();
  assert(dream_ch32_malloc(8) == nullptr);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.frozen == 1);
  assert(stats.post_freeze_allocations == 1);
  assert(stats.failed_allocations == 1);
  assert(stats.phase_failed_allocation_count[DREAM_ALLOC_RECEIVER_INIT] == 1);
  dream_ch32_allocator_thaw();

  void *whole = dream_ch32_malloc(stats.largest_free_block);
  assert(whole != nullptr);
  assert(dream_ch32_malloc(8) == nullptr);
  dream_ch32_free(whole);

  assert(dream_ch32_allocator_begin_overlay(overlay, sizeof(overlay)) == 1);
  void *borrowed = dream_ch32_malloc(400);
  assert(borrowed != nullptr);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.overlay_current_bytes != 0);
  assert(stats.overlay_capacity_bytes == sizeof(overlay));
  assert(dream_ch32_allocator_release_overlay() == 0);

  /* A second acquisition engine may select the same arena while the first
     still owns live blocks. It must not reconstruct or replace metadata. */
  assert(dream_ch32_allocator_begin_overlay(overlay, sizeof(overlay)) == 1);
  void *borrowed_second = dream_ch32_malloc(128);
  assert(borrowed_second != nullptr);
  dream_ch32_free(borrowed_second);

  /* Overflow from the phase overlay uses otherwise-idle primary SRAM.  The
     handback must remain locked until these spilled blocks are also gone. */
  void *borrowed_spill = dream_ch32_malloc(700);
  assert(borrowed_spill != nullptr);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.overlay_spill_current_bytes != 0);
  assert(stats.overlay_current_bytes > stats.overlay_capacity_bytes);
  assert(dream_ch32_allocator_overlay_is_empty() == 0);

  dream_ch32_allocator_end_overlay_allocations();
  void *primary = dream_ch32_malloc(96);
  assert(primary != nullptr);
  dream_ch32_free(borrowed);  // owner lookup works while primary is active
  assert(dream_ch32_allocator_overlay_is_empty() == 0);
  dream_ch32_free(borrowed_spill);
  assert(dream_ch32_allocator_overlay_is_empty() == 1);
  assert(dream_ch32_allocator_release_overlay() == 1);
  assert(dream_ch32_allocator_validate() == 0);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.overlay_capacity_bytes == 0);
  assert(stats.primary_capacity_bytes == sizeof(arena));
  dream_ch32_free(primary);

  /* Model the CH32 4,096-point acquisition live set and its 174 KiB overlay.
     Host Block headers are wider than RV32; the radix-2 KISS plan and three
     4,096-sample histories fit without borrowing from the receiver heap. */
  dream_ch32_allocator_init(target_primary, sizeof(target_primary));
  assert(dream_ch32_allocator_begin_overlay(target_overlay,
                                             sizeof(target_overlay)) == 1);
  void *work[8] = {};
  work[0] = dream_ch32_malloc(49152);  // three 4096-sample histories
  work[1] = dream_ch32_malloc(8196);   // squared magnitude
  work[2] = dream_ch32_malloc(8196);   // filtered spectrum
  work[3] = dream_ch32_malloc(16384);  // KISS input
  work[4] = dream_ch32_malloc(16384);  // KISS output
  work[5] = dream_ch32_malloc(16656);  // KISS state + 2048 twiddles
  work[6] = dream_ch32_malloc(35248);  // concurrent TimeSync acquisition set
  work[7] = dream_ch32_malloc(8196);   // accumulated PSD
  for (void *pointer : work)
    assert(pointer != nullptr);
  dream_ch32_allocator_end_overlay_allocations();
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.overlay_peak_bytes > 158400);
  assert(stats.overlay_peak_bytes < 160000);
  assert(stats.overlay_spill_peak_bytes == 0);
  assert(stats.primary_peak_bytes < sizeof(target_primary));
  for (void *pointer : work)
    dream_ch32_free(pointer);
  assert(dream_ch32_allocator_release_overlay() == 1);
  assert(dream_ch32_allocator_validate() == 0);

  dream_ch32_alloc_site sites[24]{};
  assert(dream_ch32_allocator_get_sites(sites, 24) >= 1);

  /* Static malloc storage must support shrink, growth, failed growth and
     realloc-to-zero without passing a foreign pointer to heap metadata. */
  dream_ch32_allocator_init(arena, sizeof(arena));
  memset(static_buffer, 0x5a, sizeof(static_buffer));
  static_claimed = true;
  assert(dream_ch32_realloc(static_buffer, 32) == static_buffer);
  void *grown = dream_ch32_realloc(static_buffer, 128);
  assert(grown != nullptr && grown != static_buffer && !static_claimed);
  for (size_t i = 0; i < sizeof(static_buffer); ++i)
    assert(static_cast<uint8_t *>(grown)[i] == 0x5a);
  dream_ch32_free(grown);
  static_claimed = true;
  assert(dream_ch32_realloc(static_buffer, sizeof(arena) * 2) == nullptr);
  assert(static_claimed && static_buffer[0] == 0x5a);
  assert(dream_ch32_realloc(static_buffer, 0) == nullptr && !static_claimed);
  dream_ch32_allocator_get_stats(&stats);
  assert(stats.invalid_frees == 0 && stats.current_bytes == 0);
  assert(dream_ch32_allocator_validate() == 0);
  return 0;
}
