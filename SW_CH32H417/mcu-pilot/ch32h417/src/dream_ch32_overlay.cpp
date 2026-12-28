#include "dream_ch32_overlay.h"

#include "dream_ch32_allocator.h"
#include "fdk_ch32_allocator.h"

#include <stddef.h>
#include <stdint.h>

extern "C" uint8_t __fdk_bulk_start[];
extern "C" uint8_t __fdk_bulk_end[];
#ifdef DREAM_XHE_CODEC_FFMPEG
extern "C" int dream_ch32_ffmpeg_sbr_claimed(void);
#endif

namespace {

enum Owner : uint8_t { OWNER_FDK, OWNER_DREAM };
Owner owner = OWNER_FDK;
uint16_t claims = 0;

[[noreturn]] void overlay_panic() {
  __asm__ volatile("ebreak");
  for (;;)
    __asm__ volatile("wfi");
}

size_t bulk_bytes() {
  return static_cast<size_t>(__fdk_bulk_end - __fdk_bulk_start);
}

}  // namespace

extern "C" void dream_ch32_acquisition_overlay_begin(void) {
#ifdef DREAM_XHE_CODEC_FFMPEG
  /* SetInStartMode() closes the codec before any reacquisition work can
     borrow its SBR bank.  Trap if a future call path violates that order. */
  if (dream_ch32_ffmpeg_sbr_claimed())
    overlay_panic();
#endif
  dream_ch32_allocator_set_phase(DREAM_ALLOC_ACQUISITION);
  if (owner == OWNER_DREAM) {
    if (!dream_ch32_allocator_begin_overlay(__fdk_bulk_start, bulk_bytes()))
      overlay_panic();
    if (claims == UINT16_MAX)
      overlay_panic();
    ++claims;
    return;
  }
#ifndef DREAM_XHE_CODEC_FFMPEG
  if (!fdk_ch32_allocator_claim_bulk())
    overlay_panic();
#endif
  if (!dream_ch32_allocator_begin_overlay(__fdk_bulk_start, bulk_bytes())) {
#ifndef DREAM_XHE_CODEC_FFMPEG
    (void)fdk_ch32_allocator_release_bulk();
#endif
    overlay_panic();
  }
  owner = OWNER_DREAM;
  claims = 1;
}

extern "C" void dream_ch32_acquisition_overlay_end_allocations(void) {
  if (owner != OWNER_DREAM)
    overlay_panic();
  dream_ch32_allocator_end_overlay_allocations();
}

extern "C" void dream_ch32_acquisition_overlay_release(void) {
  if (owner != OWNER_DREAM || claims == 0)
    overlay_panic();
  if (--claims != 0) {
    dream_ch32_allocator_end_overlay_allocations();
    return;
  }
  if (!dream_ch32_allocator_overlay_is_empty())
    overlay_panic();
  if (!dream_ch32_allocator_release_overlay())
    overlay_panic();
#ifndef DREAM_XHE_CODEC_FFMPEG
  if (!fdk_ch32_allocator_release_bulk())
    overlay_panic();
#endif
  owner = OWNER_FDK;
  dream_ch32_allocator_set_phase(DREAM_ALLOC_STEADY_STATE);
}

extern "C" int dream_ch32_acquisition_overlay_active(void) {
  return owner == OWNER_DREAM;
}
