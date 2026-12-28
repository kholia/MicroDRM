#include "dream_ch32_native_profile.h"

#include "dream_ch32_allocator.h"
#include "dream_ch32_overlay.h"
#include "fdk_ch32_allocator.h"

#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <new>
#include <stdint.h>
#include <chrono>

extern "C" uint32_t dream_ch32_native_profile_clock(void) {
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

namespace {

constexpr size_t kFdkFastBytes = 9U * 1024U;
/* Enforce the same 190 KiB acquisition/FDK-bulk overlay as the linker. Host
   pointers and allocator headers are wider than RV32, so passing here is a
   conservative proof of the target overlay bound. */
constexpr size_t kAcquisitionMeasureBytes = 190U * 1024U;
constexpr size_t kFdkBulkMeasureBytes = 512U * 1024U;

alignas(16) uint8_t fdk_fast[kFdkFastBytes];
alignas(16) uint8_t fdk_bulk[kFdkBulkMeasureBytes];
bool profile_enabled;
uintptr_t image_base;

enum Owner : uint8_t { OWNER_FDK, OWNER_DREAM };
Owner owner = OWNER_FDK;
uint16_t claims;

[[noreturn]] void profile_panic(const char *reason, size_t request = 0,
                                uintptr_t caller = 0) {
  dream_ch32_allocator_stats stats{};
  dream_ch32_allocator_get_stats(&stats);
  std::fprintf(stderr,
               "bounded-heap panic: %s current=%zu primary=%zu overlay=%zu "
               "peak=%zu failed=%zu request=%zu caller=0x%zx offset=0x%zx "
               "phase-peaks=%zu/%zu/%zu/%zu/%zu/%zu\n",
               reason, stats.current_bytes, stats.primary_current_bytes,
               stats.overlay_current_bytes, stats.peak_bytes,
               stats.failed_allocations, request, static_cast<size_t>(caller),
               static_cast<size_t>(caller - image_base),
               stats.phase_peak_bytes[DREAM_ALLOC_BOOT],
               stats.phase_peak_bytes[DREAM_ALLOC_RECEIVER_INIT],
               stats.phase_peak_bytes[DREAM_ALLOC_ACQUISITION],
               stats.phase_peak_bytes[DREAM_ALLOC_STEADY_STATE],
               stats.phase_peak_bytes[DREAM_ALLOC_AUDIO],
               stats.phase_peak_bytes[DREAM_ALLOC_JOURNALINE]);
  std::abort();
}

void release_profile_or_system(void *pointer) noexcept {
  if (dream_ch32_allocator_owns(pointer))
    dream_ch32_free(pointer);
  else
    std::free(pointer);
}

}  // namespace

extern "C" void dream_ch32_native_profile_init(void *dream_memory,
                                                  size_t dream_bytes) {
  profile_enabled = false;
  owner = OWNER_FDK;
  claims = 0;
  Dl_info image{};
  if (dladdr(reinterpret_cast<void *>(&dream_ch32_native_profile_init),
             &image) != 0)
    image_base = reinterpret_cast<uintptr_t>(image.dli_fbase);
  dream_ch32_allocator_init(dream_memory, dream_bytes);
  fdk_ch32_allocator_init(fdk_fast, sizeof(fdk_fast), fdk_bulk,
                          kFdkBulkMeasureBytes);
}

extern "C" void dream_ch32_native_profile_enable(void) {
  profile_enabled = true;
}

extern "C" void dream_ch32_native_profile_disable(void) {
  profile_enabled = false;
}

extern "C" int dream_ch32_native_profile_enabled(void) {
  return profile_enabled;
}

extern "C" uintptr_t dream_ch32_native_profile_image_base(void) {
  return image_base;
}

extern "C" void dream_ch32_acquisition_overlay_begin(void) {
  dream_ch32_allocator_set_phase(DREAM_ALLOC_ACQUISITION);
  if (owner == OWNER_DREAM) {
    if (!dream_ch32_allocator_begin_overlay(fdk_bulk,
                                             kAcquisitionMeasureBytes))
      profile_panic("nested acquisition overlay");
    if (claims == UINT16_MAX)
      profile_panic("acquisition overlay claim overflow");
    ++claims;
    return;
  }
  if (!fdk_ch32_allocator_claim_bulk())
    profile_panic("FDK bulk still live at acquisition handoff");
  if (!dream_ch32_allocator_begin_overlay(fdk_bulk,
                                           kAcquisitionMeasureBytes)) {
    (void)fdk_ch32_allocator_release_bulk();
    profile_panic("Dream acquisition overlay initialization");
  }
  owner = OWNER_DREAM;
  claims = 1;
}

extern "C" void dream_ch32_acquisition_overlay_end_allocations(void) {
  if (owner != OWNER_DREAM)
    profile_panic("acquisition overlay owner");
  dream_ch32_allocator_end_overlay_allocations();
}

extern "C" void dream_ch32_acquisition_overlay_release(void) {
  if (owner != OWNER_DREAM || claims == 0)
    profile_panic("acquisition overlay claim underflow");
  if (--claims != 0) {
    dream_ch32_allocator_end_overlay_allocations();
    return;
  }
  if (!dream_ch32_allocator_overlay_is_empty())
    profile_panic("live Dream object at FDK bulk handback");
  if (!dream_ch32_allocator_release_overlay())
    profile_panic("Dream overlay release");
  if (!fdk_ch32_allocator_release_bulk())
    profile_panic("FDK bulk reconstruction");
  owner = OWNER_FDK;
  dream_ch32_allocator_set_phase(DREAM_ALLOC_STEADY_STATE);
}

extern "C" int dream_ch32_acquisition_overlay_active(void) {
  return owner == OWNER_DREAM;
}

void *operator new(size_t bytes) {
  if (!profile_enabled) {
    if (void *pointer = std::malloc(bytes == 0 ? 1 : bytes))
      return pointer;
    std::abort();
  }
  /* operator new's direct return address is usually libc++'s allocator,
     followed by vector::resize and CVector::Init. The profiler keeps frame
     pointers, so level three normally identifies the owning operation. Some
     direct-new paths have a shorter chain; retain a valid direct fallback. */
  void *const owner_frame = __builtin_return_address(3);
  const uintptr_t caller = reinterpret_cast<uintptr_t>(
      owner_frame != nullptr ? owner_frame : __builtin_return_address(0));
  void *pointer = dream_ch32_malloc_at(bytes, caller);
  if (pointer == nullptr)
    profile_panic("operator new exhausted Dream arena", bytes, caller);
  return pointer;
}

void *operator new[](size_t bytes) { return ::operator new(bytes); }

void *operator new(size_t bytes, const std::nothrow_t &) noexcept {
  if (!profile_enabled)
    return std::malloc(bytes == 0 ? 1 : bytes);
  return dream_ch32_malloc_at(
      bytes, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}

void *operator new[](size_t bytes, const std::nothrow_t &tag) noexcept {
  return ::operator new(bytes, tag);
}

void operator delete(void *pointer) noexcept {
  release_profile_or_system(pointer);
}
void operator delete[](void *pointer) noexcept {
  release_profile_or_system(pointer);
}
void operator delete(void *pointer, size_t) noexcept {
  release_profile_or_system(pointer);
}
void operator delete[](void *pointer, size_t) noexcept {
  release_profile_or_system(pointer);
}
void operator delete(void *pointer, const std::nothrow_t &) noexcept {
  release_profile_or_system(pointer);
}
void operator delete[](void *pointer, const std::nothrow_t &) noexcept {
  release_profile_or_system(pointer);
}
