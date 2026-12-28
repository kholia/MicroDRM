#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {
alignas(32) uint8_t sbr_arena[190U * 1024U];
bool sbr_claimed;
}

extern "C" void *ffmpeg_stm32_sbr_alloc(size_t bytes) {
  if (sbr_claimed || bytes > sizeof(sbr_arena))
    return nullptr;
  std::memset(sbr_arena, 0, bytes);
  sbr_claimed = true;
  return sbr_arena;
}

extern "C" void ffmpeg_stm32_sbr_free(void *pointer) {
  if (pointer == sbr_arena)
    sbr_claimed = false;
}
