#include "dream_ch32_allocator.h"
#include "datadecoding/journaline/newssvcdec.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {

#ifndef DREAM_JOURNALINE_TEST_HEAP_KIB
#define DREAM_JOURNALINE_TEST_HEAP_KIB 218
#endif
#ifndef DREAM_JOURNALINE_CACHE_BYTES
#define DREAM_JOURNALINE_CACHE_BYTES (12U * 1024U)
#endif
#ifndef DREAM_JOURNALINE_MAX_OBJECTS
#define DREAM_JOURNALINE_MAX_OBJECTS 3
#endif

constexpr size_t kHeapBytes = DREAM_JOURNALINE_TEST_HEAP_KIB * 1024U;
constexpr size_t kObservedSteadyBytes = 208960U;
constexpr size_t kAllocatorHeaderBytes = 32U;
constexpr size_t kJournalineBudget = DREAM_JOURNALINE_CACHE_BYTES;
constexpr unsigned long kJournalineObjects = DREAM_JOURNALINE_MAX_OBJECTS;

alignas(16) uint8_t heap[kHeapBytes];
bool use_dream_heap;

void *allocate(size_t bytes) {
  if (!use_dream_heap)
    return std::malloc(bytes == 0 ? 1 : bytes);
  return dream_ch32_malloc(bytes);
}

void release(void *pointer) noexcept {
  if (dream_ch32_allocator_owns(pointer))
    dream_ch32_free(pointer);
  else
    std::free(pointer);
}

}  // namespace

void *operator new(size_t bytes) {
  if (void *pointer = allocate(bytes)) return pointer;
  throw std::bad_alloc();
}

void *operator new[](size_t bytes) { return ::operator new(bytes); }

void *operator new(size_t bytes, const std::nothrow_t &) noexcept {
  return allocate(bytes);
}

void *operator new[](size_t bytes, const std::nothrow_t &) noexcept {
  return allocate(bytes);
}

void operator delete(void *pointer) noexcept { release(pointer); }
void operator delete[](void *pointer) noexcept { release(pointer); }
void operator delete(void *pointer, size_t) noexcept { release(pointer); }
void operator delete[](void *pointer, size_t) noexcept { release(pointer); }

int main() {
  dream_ch32_allocator_init(heap, sizeof(heap));
  /* One allocation charged to the exact worst steady-state replay peak. */
  void *steady = dream_ch32_malloc(kObservedSteadyBytes-kAllocatorHeaderBytes);
  if (steady == nullptr) return 1;
  dream_ch32_allocator_stats before{};
  dream_ch32_allocator_get_stats(&before);
  if (before.current_bytes != kObservedSteadyBytes) return 2;

  use_dream_heap = true;
  dream_ch32_allocator_set_phase(DREAM_ALLOC_JOURNALINE);
  unsigned long max_objects = kJournalineObjects;
  NEWS_SVC_DEC_decoder_t decoder = NEWS_SVC_DEC_createDec(
      nullptr, kJournalineBudget, &max_objects, 0, nullptr);
  if (decoder == nullptr || max_objects != kJournalineObjects) return 3;

  unsigned char object[4092];
  std::memset(object, 'x', sizeof(object));
  for (unsigned id = 1; id <= 32; ++id) {
    object[0] = static_cast<unsigned char>(id >> 8);
    object[1] = static_cast<unsigned char>(id);
    object[2] = static_cast<unsigned char>(0x40U | (id & 7U));
    if (NEWS_SVC_DEC_putData(decoder, sizeof(object), object) != 1)
      return 4;
  }

  unsigned char copy[4096];
  unsigned long extended = 0;
  unsigned long length = 0;
  if (!NEWS_SVC_DEC_get_news_object(decoder, 32, &extended, &length, copy) ||
      extended != 0 || length != sizeof(object) || copy[1] != 32)
    return 5;
  /* At least the two newest maximum-sized objects must coexist. The exact
     number retained is intentionally budget-dependent. */
  if (!NEWS_SVC_DEC_get_news_object(decoder, 31, &extended, &length, copy) ||
      length != sizeof(object) || copy[1] != 31)
    return 8;
  if (NEWS_SVC_DEC_get_news_object(decoder, 1, &extended, &length, copy))
    return 6;

  dream_ch32_allocator_stats before_repeat{};
  dream_ch32_allocator_get_stats(&before_repeat);
  if (NEWS_SVC_DEC_putData(decoder, sizeof(object), object) != 1)
    return 9;
  dream_ch32_allocator_stats after_repeat{};
  dream_ch32_allocator_get_stats(&after_repeat);
  if (after_repeat.allocation_count != before_repeat.allocation_count ||
      after_repeat.free_count != before_repeat.free_count ||
      after_repeat.current_bytes != before_repeat.current_bytes)
    return 10;

  dream_ch32_allocator_stats full{};
  dream_ch32_allocator_get_stats(&full);
  NEWS_SVC_DEC_deleteDec(decoder);
  dream_ch32_allocator_stats released{};
  dream_ch32_allocator_get_stats(&released);
  use_dream_heap = false;
  dream_ch32_free(steady);

  const size_t journaline_peak = full.primary_peak_bytes-kObservedSteadyBytes;
  std::printf("Journaline cache: peak=%zu bytes final=%zu failures=%zu\n",
              journaline_peak, released.current_bytes,
              full.failed_allocations);
  return full.primary_peak_bytes <= kHeapBytes &&
                 released.current_bytes == kObservedSteadyBytes &&
                 full.failed_allocations == 0
             ? 0
             : 7;
}
