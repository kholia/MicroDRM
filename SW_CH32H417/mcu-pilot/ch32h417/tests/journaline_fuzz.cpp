#include "datadecoding/journaline/newssvcdec.h"
#include "dream_ch32_allocator.h"
#include "dream_tiny_inflate.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr size_t kMaximumObjectBytes = 4092;
constexpr unsigned long kCacheBytes = 12U * 1024U;
constexpr unsigned long kMaximumObjects = 3;
alignas(16) uint8_t allocator_arena[32U * 1024U];

void exercise_object(NEWS_SVC_DEC_decoder_t decoder, const uint8_t *data,
                     size_t size) {
  if (size < 3 || size > kMaximumObjectBytes)
    return;
  (void)NEWS_SVC_DEC_putData(decoder, static_cast<unsigned long>(size), data);

  const unsigned short object_id =
      static_cast<unsigned short>((static_cast<unsigned>(data[0]) << 8) |
                                  static_cast<unsigned>(data[1]));
  unsigned char copy[kMaximumObjectBytes];
  unsigned long extended_header = 0;
  unsigned long copied = 0;
  (void)NEWS_SVC_DEC_get_news_object(decoder, object_id, &extended_header,
                                     &copied, copy);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  dream_ch32_allocator_init(allocator_arena, sizeof(allocator_arena));
  dream_ch32_allocator_set_phase(DREAM_ALLOC_JOURNALINE);
  unsigned long maximum_objects = kMaximumObjects;
  NEWS_SVC_DEC_decoder_t decoder = NEWS_SVC_DEC_createDec(
      nullptr, kCacheBytes, &maximum_objects, 0, nullptr);
  if (decoder == nullptr)
    return 0;

  exercise_object(decoder, data, size);

  uint8_t inflated[kMaximumObjectBytes];
  size_t inflated_size = 0;
  if (dream_tiny_inflate_raw(inflated, sizeof(inflated), &inflated_size, data,
                             size) == 0)
    exercise_object(decoder, inflated, inflated_size);

  NEWS_SVC_DEC_deleteDec(decoder);
  dream_ch32_allocator_stats stats{};
  dream_ch32_allocator_get_stats(&stats);
  const uint32_t faults = dream_ch32_allocator_validate();
  if (faults != 0 || stats.current_bytes != 0) {
    std::fprintf(stderr,
                 "Journaline allocator invariant: current=%zu peak=%zu "
                 "allocs=%zu frees=%zu failures=%zu faults=0x%x\n",
                 stats.current_bytes, stats.peak_bytes,
                 stats.allocation_count, stats.free_count,
                 stats.failed_allocations, static_cast<unsigned>(faults));
    std::abort();
  }
  return 0;
}
