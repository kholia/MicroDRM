// Route FFmpeg's host allocations through the actual firmware static hooks.
// Ordinary allocations retain ASan's bounds/lifetime tracking.
#include <cstddef>
#include <cstring>
extern "C" {
void *__real_malloc(size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);
int __real_posix_memalign(void **, size_t, size_t);
void *dream_ch32_special_malloc(size_t);
size_t dream_ch32_special_size(const void *);
int dream_ch32_special_free(void *);
int dream_ch32_special_required(size_t);

void *__wrap_malloc(size_t bytes) {
  void *special = dream_ch32_special_malloc(bytes);
  if (!special && dream_ch32_special_required(bytes)) return nullptr;
  return special ? special : __real_malloc(bytes);
}
int __wrap_posix_memalign(void **pointer, size_t alignment, size_t bytes) {
  *pointer = dream_ch32_special_malloc(bytes);
  if (!*pointer && dream_ch32_special_required(bytes)) return 12;
  return *pointer ? 0 : __real_posix_memalign(pointer, alignment, bytes);
}
void __wrap_free(void *pointer) {
  if (!dream_ch32_special_free(pointer)) __real_free(pointer);
}
void *__wrap_realloc(void *pointer, size_t bytes) {
  size_t old = dream_ch32_special_size(pointer);
  if (!old) return __real_realloc(pointer, bytes);
  if (!bytes) { dream_ch32_special_free(pointer); return nullptr; }
  if (bytes <= old) return pointer;
  void *result = __real_malloc(bytes);
  if (!result) return nullptr;
  std::memcpy(result, pointer, old);
  dream_ch32_special_free(pointer);
  return result;
}
}
