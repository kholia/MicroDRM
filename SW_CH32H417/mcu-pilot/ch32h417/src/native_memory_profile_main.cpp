#include "dream_ch32_allocator.h"
#include "dream_ch32_native_profile.h"
#include "dream_esp32.h"
#include "fdk_ch32_allocator.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <execinfo.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern "C" int dream_ch32_streaming_demap_test(void);

namespace {

constexpr size_t kMaximumDreamBytes = 32U * 1024U * 1024U;
#if defined(DREAM_XHE_CODEC_FFMPEG)
constexpr size_t kLinkedDreamBytes = 296U * 1024U;
#else
constexpr size_t kLinkedDreamBytes = 180U * 1024U;
#endif
alignas(16) uint8_t dream_memory[kMaximumDreamBytes];

void crash_report(int signal_number) {
  dream_ch32_allocator_stats dream{};
  fdk_ch32_allocator_stats fdk{};
  const uint32_t dream_integrity = dream_ch32_allocator_validate();
  const uint32_t fdk_integrity = fdk_ch32_allocator_validate();
  if (dream_integrity == 0)
    dream_ch32_allocator_get_stats(&dream);
  if (fdk_integrity == 0)
    fdk_ch32_allocator_get_stats(&fdk);
  char message[640];
  const int length = std::snprintf(
      message, sizeof(message),
      "native replay signal=%d Dream current/peak=%zu/%zu primary=%zu "
      "(largest-free=%zu) overlay=%zu (largest-free=%zu) "
      "phase-peaks=%zu/%zu/%zu/%zu/%zu/%zu "
      "alloc/free/fail/invalid=%zu/%zu/%zu/%zu FDK current/peak/fail=%zu/%zu/%zu "
      "last=%zu section=0x%x tag=%u claimed=%d integrity=0x%x/0x%x\n",
      signal_number, dream.current_bytes, dream.peak_bytes,
      dream.primary_current_bytes, dream.primary_largest_free_block,
      dream.overlay_current_bytes, dream.overlay_largest_free_block,
      dream.phase_peak_bytes[DREAM_ALLOC_BOOT],
      dream.phase_peak_bytes[DREAM_ALLOC_RECEIVER_INIT],
      dream.phase_peak_bytes[DREAM_ALLOC_ACQUISITION],
      dream.phase_peak_bytes[DREAM_ALLOC_STEADY_STATE],
      dream.phase_peak_bytes[DREAM_ALLOC_AUDIO],
      dream.phase_peak_bytes[DREAM_ALLOC_JOURNALINE], dream.allocation_count,
      dream.free_count, dream.failed_allocations, dream.invalid_frees,
      fdk.current_bytes, fdk.peak_bytes, fdk.failed_allocations,
      fdk.last_failed_bytes, fdk.last_failed_section,
      fdk.last_failed_overlay_tag, fdk.last_failure_while_bulk_claimed,
      dream_integrity, fdk_integrity);
  if (length > 0)
    (void)write(STDERR_FILENO, message,
                std::min(static_cast<size_t>(length), sizeof(message)));
  void *frames[64];
  const int frame_count = backtrace(frames, 64);
  backtrace_symbols_fd(frames, frame_count, STDERR_FILENO);
  _exit(128 + signal_number);
}

const char *phase_name(uint8_t phase) {
  static const char *const names[DREAM_ALLOC_PHASE_COUNT] = {
      "boot", "receiver-init", "acquisition", "steady", "audio",
      "journaline"};
  return phase < DREAM_ALLOC_PHASE_COUNT ? names[phase] : "unknown";
}

int compare_sites(const void *left, const void *right) {
  const auto &a = *static_cast<const dream_ch32_alloc_site *>(left);
  const auto &b = *static_cast<const dream_ch32_alloc_site *>(right);
  if (a.peak_bytes != b.peak_bytes)
    return a.peak_bytes < b.peak_bytes ? 1 : -1;
  return a.allocation_count < b.allocation_count ? 1 : -1;
}

int compare_site_calls(const void *left, const void *right) {
  const auto &a = *static_cast<const dream_ch32_alloc_site *>(left);
  const auto &b = *static_cast<const dream_ch32_alloc_site *>(right);
  if (a.allocation_count != b.allocation_count)
    return a.allocation_count < b.allocation_count ? 1 : -1;
  return a.peak_bytes < b.peak_bytes ? 1 : -1;
}

int compare_peak_snapshot(const void *left, const void *right) {
  const auto &a = *static_cast<const dream_ch32_alloc_site *>(left);
  const auto &b = *static_cast<const dream_ch32_alloc_site *>(right);
  if (a.primary_peak_snapshot_bytes != b.primary_peak_snapshot_bytes)
    return a.primary_peak_snapshot_bytes < b.primary_peak_snapshot_bytes
               ? 1
               : -1;
  return compare_sites(left, right);
}

dream_ch32_alloc_phase snapshot_phase = DREAM_ALLOC_STEADY_STATE;

int compare_phase_snapshot(const void *left, const void *right) {
  const auto &a = *static_cast<const dream_ch32_alloc_site *>(left);
  const auto &b = *static_cast<const dream_ch32_alloc_site *>(right);
  const size_t a_bytes = a.phase_peak_snapshot_bytes[snapshot_phase];
  const size_t b_bytes = b.phase_peak_snapshot_bytes[snapshot_phase];
  if (a_bytes != b_bytes)
    return a_bytes < b_bytes ? 1 : -1;
  return compare_sites(left, right);
}

int compare_live_allocations(const void *left, const void *right) {
  const auto &a = *static_cast<const dream_ch32_live_allocation *>(left);
  const auto &b = *static_cast<const dream_ch32_live_allocation *>(right);
  return a.charged_bytes == b.charged_bytes
             ? 0
             : (a.charged_bytes < b.charged_bytes ? 1 : -1);
}

void print_sites(const dream_ch32_alloc_site *sites, size_t count,
                 uintptr_t image_base) {
  for (size_t i = 0; i < count; ++i) {
    std::printf("  %2zu phase=%-13s peak=%7zu at-primary-peak=%7zu "
                "current=%7zu largest=%7zu "
                "calls=%7zu caller=0x%zx image-offset=0x%zx\n",
                i + 1, phase_name(sites[i].phase), sites[i].peak_bytes,
                sites[i].primary_peak_snapshot_bytes, sites[i].current_bytes,
                sites[i].largest_request,
                sites[i].allocation_count,
                static_cast<size_t>(sites[i].caller),
                static_cast<size_t>(sites[i].caller - image_base));
  }
}

void print_phase_sites(const dream_ch32_alloc_site *sites, size_t count,
                       uintptr_t image_base) {
  for (size_t i = 0; i < count; ++i) {
    const size_t bytes = sites[i].phase_peak_snapshot_bytes[snapshot_phase];
    if (bytes == 0)
      break;
    std::printf("  %2zu allocated-in=%-13s live=%7zu peak=%7zu caller=0x%zx "
                "image-offset=0x%zx\n",
                i + 1, phase_name(sites[i].phase), bytes,
                sites[i].peak_bytes, static_cast<size_t>(sites[i].caller),
                static_cast<size_t>(sites[i].caller - image_base));
  }
}

size_t parse_capacity(const char *text) {
  if (text == nullptr || *text == '\0')
    return kMaximumDreamBytes;
  char *end = nullptr;
  errno = 0;
  const unsigned long kib = std::strtoul(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' || kib == 0 ||
      kib > kMaximumDreamBytes / 1024U)
    return 0;
  return static_cast<size_t>(kib) * 1024U;
}

size_t parse_sample_limit(const char *text) {
  if (text == nullptr || *text == '\0')
    return static_cast<size_t>(-1);
  char *end = nullptr;
  errno = 0;
  const unsigned long samples = std::strtoul(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' || samples == 0)
    return 0;
  return static_cast<size_t>(samples);
}

size_t parse_lifecycle_cycles(const char *text) {
  if (text == nullptr || *text == '\0')
    return 1;
  char *end = nullptr;
  errno = 0;
  const unsigned long cycles = std::strtoul(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' || cycles == 0 ||
      cycles > 100000)
    return 0;
  return static_cast<size_t>(cycles);
}

uint64_t monotonic_milliseconds() {
  struct timespec now{};
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    return 0;
  return static_cast<uint64_t>(now.tv_sec) * 1000U +
         static_cast<uint64_t>(now.tv_nsec) / 1000000U;
}

struct LifecycleSignature {
  size_t dream_current;
  size_t dream_primary_current;
  size_t dream_primary_largest_free;
  size_t dream_overlay_current;
  size_t dream_overlay_largest_free;
  size_t dream_live_blocks;
  size_t fdk_current;
  size_t fdk_largest_free;
  size_t fdk_fast_largest_free;
  size_t fdk_bulk_largest_free;
  int fdk_bulk_claimed;
};

LifecycleSignature lifecycle_signature(
    const dream_ch32_allocator_stats &dream,
    const fdk_ch32_allocator_stats &fdk) {
  return {dream.current_bytes,
          dream.primary_current_bytes,
          dream.primary_largest_free_block,
          dream.overlay_current_bytes,
          dream.overlay_largest_free_block,
          dream.allocation_count - dream.free_count,
          fdk.current_bytes,
          fdk.largest_free_block,
          fdk.fast_largest_free_block,
          fdk.bulk_largest_free_block,
          fdk.bulk_claimed};
}

bool same_signature(const LifecycleSignature &a,
                    const LifecycleSignature &b) {
  return a.dream_current == b.dream_current &&
         a.dream_primary_current == b.dream_primary_current &&
         a.dream_primary_largest_free == b.dream_primary_largest_free &&
         a.dream_overlay_current == b.dream_overlay_current &&
         a.dream_overlay_largest_free == b.dream_overlay_largest_free &&
         a.dream_live_blocks == b.dream_live_blocks &&
         a.fdk_current == b.fdk_current &&
         a.fdk_largest_free == b.fdk_largest_free &&
         a.fdk_fast_largest_free == b.fdk_fast_largest_free &&
         a.fdk_bulk_largest_free == b.fdk_bulk_largest_free &&
         a.fdk_bulk_claimed == b.fdk_bulk_claimed;
}

}  // namespace

int main(int argc, char **argv) {
  if (std::getenv("DREAM_PROFILE_DEBUG_CRASH") == nullptr) {
    signal(SIGSEGV, crash_report);
    signal(SIGBUS, crash_report);
    signal(SIGABRT, crash_report);
  }
  if (argc < 2 || argc > 6) {
    std::fprintf(stderr,
                 "usage: %s IQ.cs8 [dream-heap-KiB [complex-samples "
                 "[lifecycle-cycles [report-every-cycles]]]]\n",
                 argv[0]);
    return 2;
  }
  const size_t dream_bytes = parse_capacity(argc >= 3 ? argv[2] : nullptr);
  if (dream_bytes == 0) {
    std::fprintf(stderr, "invalid Dream heap capacity\n");
    return 2;
  }
  const size_t sample_limit = parse_sample_limit(argc >= 4 ? argv[3] : nullptr);
  if (sample_limit == 0) {
    std::fprintf(stderr, "invalid complex-sample limit\n");
    return 2;
  }
  const size_t lifecycle_cycles =
      parse_lifecycle_cycles(argc >= 5 ? argv[4] : nullptr);
  if (lifecycle_cycles == 0) {
    std::fprintf(stderr, "invalid lifecycle cycle count\n");
    return 2;
  }
  const size_t report_every = argc >= 6
                                  ? parse_lifecycle_cycles(argv[5])
                                  : lifecycle_cycles;
  if (report_every == 0) {
    std::fprintf(stderr, "invalid soak report interval\n");
    return 2;
  }

  const int input = open(argv[1], O_RDONLY);
  if (input < 0) {
    std::fprintf(stderr, "open %s: %s\n", argv[1], std::strerror(errno));
    return 2;
  }
  struct stat info{};
  if (fstat(input, &info) != 0 || info.st_size <= 0 ||
      (info.st_size & 1) != 0) {
    std::fprintf(stderr, "invalid even-length CS8 fixture: %s\n", argv[1]);
    close(input);
    return 2;
  }
  void *mapping = mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ,
                       MAP_PRIVATE, input, 0);
  close(input);
  if (mapping == MAP_FAILED) {
    std::fprintf(stderr, "mmap %s: %s\n", argv[1], std::strerror(errno));
    return 2;
  }

  dream_ch32_native_profile_init(dream_memory, dream_bytes);
  dream_ch32_native_profile_enable();
  dream_esp32_report report{};
  const size_t input_bytes = std::min(
      static_cast<size_t>(info.st_size),
      sample_limit > static_cast<size_t>(info.st_size) / 2U
          ? static_cast<size_t>(info.st_size)
          : sample_limit * 2U);
  int rc = 0;
  bool lifecycle_ok = true;
  size_t mismatch_cycle = 0;
  LifecycleSignature baseline{};
  LifecycleSignature mismatch{};
  int baseline_rc = 0;
  int mismatch_rc = 0;
  size_t baseline_failures = 0;
  size_t baseline_invalid_frees = 0;
  size_t baseline_fdk_failures = 0;
  size_t completed_cycles = 0;
  uint32_t dream_integrity = 0;
  uint32_t fdk_integrity = 0;
  const uint64_t soak_started_ms = monotonic_milliseconds();
  for (size_t cycle = 1; cycle <= lifecycle_cycles; ++cycle) {
    rc = dream_esp32_decode_cs8(static_cast<const uint8_t *>(mapping),
                               input_bytes, 48000, &report);
    dream_integrity = dream_ch32_allocator_validate();
    fdk_integrity = fdk_ch32_allocator_validate();
    dream_ch32_allocator_stats cycle_dream{};
    fdk_ch32_allocator_stats cycle_fdk{};
    if (dream_integrity == 0)
      dream_ch32_allocator_get_stats(&cycle_dream);
    if (fdk_integrity == 0)
      fdk_ch32_allocator_get_stats(&cycle_fdk);
    const LifecycleSignature signature =
        lifecycle_signature(cycle_dream, cycle_fdk);
    if (dream_integrity != 0 || fdk_integrity != 0) {
      lifecycle_ok = false;
      mismatch_cycle = cycle;
      mismatch = signature;
      mismatch_rc = rc;
    } else if (cycle == 1) {
      baseline = signature;
      baseline_rc = rc;
      baseline_failures = cycle_dream.failed_allocations;
      baseline_invalid_frees = cycle_dream.invalid_frees;
      baseline_fdk_failures = cycle_fdk.failed_allocations;
    } else if (lifecycle_ok &&
               (rc != baseline_rc || !same_signature(signature, baseline) ||
                cycle_dream.failed_allocations != baseline_failures ||
                cycle_dream.invalid_frees != baseline_invalid_frees ||
                cycle_fdk.failed_allocations != baseline_fdk_failures)) {
      lifecycle_ok = false;
      mismatch_cycle = cycle;
      mismatch = signature;
      mismatch_rc = rc;
    }
    completed_cycles = cycle;
    if (cycle == 1 || cycle == lifecycle_cycles || !lifecycle_ok ||
        cycle % report_every == 0) {
      const uint64_t elapsed_ms = monotonic_milliseconds() - soak_started_ms;
      std::printf(
          "SOAK,version=1,cycle=%zu,total=%zu,elapsed_ms=%llu,rc=%d,"
          "dream_current=%zu,dream_live=%zu,dream_largest=%zu,"
          "dream_failures=%zu,dream_invalid=%zu,dream_integrity=0x%x,"
          "fdk_current=%zu,fdk_largest=%zu,fdk_failures=%zu,"
          "fdk_integrity=0x%x,status=%s\n",
          cycle, lifecycle_cycles,
          static_cast<unsigned long long>(elapsed_ms), rc,
          cycle_dream.current_bytes,
          cycle_dream.allocation_count - cycle_dream.free_count,
          cycle_dream.primary_largest_free_block,
          cycle_dream.failed_allocations, cycle_dream.invalid_frees,
          dream_integrity, cycle_fdk.current_bytes,
          cycle_fdk.largest_free_block, cycle_fdk.failed_allocations,
          fdk_integrity, lifecycle_ok ? "PASS" : "FAIL");
      std::fflush(stdout);
    }
    if (!lifecycle_ok)
      break;
  }
  dream_ch32_allocator_stats dream{};
  fdk_ch32_allocator_stats fdk{};
  dream_ch32_allocator_get_stats(&dream);
  fdk_ch32_allocator_get_stats(&fdk);
  dream_ch32_alloc_site sites[256]{};
  const size_t site_count = std::min(
      dream_ch32_allocator_get_sites(sites, 256), static_cast<size_t>(256));
  dream_ch32_native_profile_disable();
  munmap(mapping, static_cast<size_t>(info.st_size));

  const int streaming_test = dream_ch32_streaming_demap_test();
  if (streaming_test != 0)
    std::printf("streaming-demap-test: FAIL rc=%d\n", streaming_test);

  std::printf(
      "decode rc=%d lifecycle=%zu/%zu calls=%u input=%u pcm=%u rate=%u "
      "journaline=%u/%u "
      "items=%u heap-process quiet/active=%u/%u max-alloc/free=%u/%u "
      "heap-fail=%u title=\"%s\"\n",
      rc, lifecycle_ok ? completed_cycles : mismatch_cycle, lifecycle_cycles,
      report.process_calls, report.input_complex_samples,
      report.pcm_samples, report.sample_rate, report.journaline_service,
      report.journaline_valid, report.journaline_items,
      report.heap_quiet_process_calls, report.heap_active_process_calls,
      report.heap_max_allocations_per_process,
      report.heap_max_frees_per_process, report.heap_failed_allocations,
      report.journaline_title);
  std::printf(
      "Dream capacity=%zu linked-budget=%zu current=%zu peak=%zu "
      "live-blocks=%zu primary-current=%zu primary-peak=%zu "
      "primary-largest-free=%zu overlay-peak=%zu overlay-largest-free=%zu "
      "overlay-spill-peak=%zu "
      "alloc/free/fail/invalid=%zu/%zu/%zu/%zu\n",
      dream.capacity_bytes, kLinkedDreamBytes, dream.current_bytes,
      dream.peak_bytes, dream.allocation_count - dream.free_count,
      dream.primary_current_bytes, dream.primary_peak_bytes,
      dream.primary_largest_free_block, dream.overlay_peak_bytes,
      dream.overlay_largest_free_block, dream.overlay_spill_peak_bytes,
      dream.allocation_count, dream.free_count, dream.failed_allocations,
      dream.invalid_frees);
  if (!lifecycle_ok) {
    std::printf(
        "Lifecycle mismatch cycle=%zu rc=%d/%d baseline "
        "dream-current/primary/largest/overlay/overlay-largest/live="
        "%zu/%zu/%zu/%zu/%zu/%zu observed=%zu/%zu/%zu/%zu/%zu/%zu "
        "FDK-current/largest/fast/bulk/claimed=%zu/%zu/%zu/%zu/%d "
        "observed=%zu/%zu/%zu/%zu/%d\n",
        mismatch_cycle, baseline_rc, mismatch_rc, baseline.dream_current,
        baseline.dream_primary_current, baseline.dream_primary_largest_free,
        baseline.dream_overlay_current, baseline.dream_overlay_largest_free,
        baseline.dream_live_blocks, mismatch.dream_current,
        mismatch.dream_primary_current, mismatch.dream_primary_largest_free,
        mismatch.dream_overlay_current, mismatch.dream_overlay_largest_free,
        mismatch.dream_live_blocks, baseline.fdk_current,
        baseline.fdk_largest_free, baseline.fdk_fast_largest_free,
        baseline.fdk_bulk_largest_free, baseline.fdk_bulk_claimed,
        mismatch.fdk_current, mismatch.fdk_largest_free,
        mismatch.fdk_fast_largest_free, mismatch.fdk_bulk_largest_free,
        mismatch.fdk_bulk_claimed);
  }
  std::printf(
      "Dream phase peaks: boot=%zu init=%zu acquisition=%zu steady=%zu "
      "audio=%zu journaline=%zu\n",
      dream.phase_peak_bytes[DREAM_ALLOC_BOOT],
      dream.phase_peak_bytes[DREAM_ALLOC_RECEIVER_INIT],
      dream.phase_peak_bytes[DREAM_ALLOC_ACQUISITION],
      dream.phase_peak_bytes[DREAM_ALLOC_STEADY_STATE],
      dream.phase_peak_bytes[DREAM_ALLOC_AUDIO],
      dream.phase_peak_bytes[DREAM_ALLOC_JOURNALINE]);
  std::printf(
      "Dream phase allocations: boot=%zu init=%zu acquisition=%zu "
      "steady=%zu audio=%zu journaline=%zu\n",
      dream.phase_allocation_count[DREAM_ALLOC_BOOT],
      dream.phase_allocation_count[DREAM_ALLOC_RECEIVER_INIT],
      dream.phase_allocation_count[DREAM_ALLOC_ACQUISITION],
      dream.phase_allocation_count[DREAM_ALLOC_STEADY_STATE],
      dream.phase_allocation_count[DREAM_ALLOC_AUDIO],
      dream.phase_allocation_count[DREAM_ALLOC_JOURNALINE]);
  std::printf(
      "FDK capacity=%zu current=%zu peak=%zu fast-peak=%zu bulk-peak=%zu "
      "target-fast/bulk=%zu/%zu alloc/fail=%zu/%zu claimed=%d\n",
      fdk.capacity_bytes, fdk.current_bytes, fdk.peak_bytes,
      fdk.fast_peak_bytes, fdk.bulk_peak_bytes, static_cast<size_t>(9 * 1024),
      static_cast<size_t>(190 * 1024), fdk.allocation_count,
      fdk.failed_allocations, fdk.bulk_claimed);
  const uintptr_t image_base = dream_ch32_native_profile_image_base();
  std::qsort(sites, site_count, sizeof(sites[0]), compare_sites);
  std::printf("Top Dream allocation sites (symbolize addresses from the native binary):\n");
  const size_t shown = std::min(site_count, static_cast<size_t>(32));
  print_sites(sites, shown, image_base);
  std::qsort(sites, site_count, sizeof(sites[0]), compare_site_calls);
  std::printf("Hottest Dream allocation sites:\n");
  print_sites(sites, std::min(site_count, static_cast<size_t>(20)), image_base);
  std::qsort(sites, site_count, sizeof(sites[0]), compare_peak_snapshot);
  std::printf("Live allocation sites at the primary-heap peak:\n");
  print_sites(sites, std::min(site_count, static_cast<size_t>(32)), image_base);
  snapshot_phase = DREAM_ALLOC_STEADY_STATE;
  std::qsort(sites, site_count, sizeof(sites[0]), compare_phase_snapshot);
  std::printf("Live allocation sites at the steady-state phase peak:\n");
  print_phase_sites(sites, std::min(site_count, static_cast<size_t>(48)),
                    image_base);
  dream_ch32_live_allocation live[1024]{};
  const size_t live_count = std::min(
      dream_ch32_allocator_get_primary_peak_live_allocations(live, 1024),
      static_cast<size_t>(1024));
  std::qsort(live, live_count, sizeof(live[0]), compare_live_allocations);
  std::printf("Largest individual allocations live at the primary-heap peak:\n");
  for (size_t i = 0; i < std::min(live_count, static_cast<size_t>(48)); ++i) {
    std::printf("  %2zu phase=%-13s charged=%7zu caller=0x%zx "
                "image-offset=0x%zx\n",
                i + 1, phase_name(live[i].phase), live[i].charged_bytes,
                static_cast<size_t>(live[i].caller),
                static_cast<size_t>(live[i].caller - image_base));
  }
  /* The short RF fixture is intentionally acquisition-focused and may end
     before producing PCM (-3). That is still a successful heap proof. */
  return lifecycle_ok && completed_cycles == lifecycle_cycles &&
                 dream_integrity == 0 && fdk_integrity == 0 &&
                 (rc == 0 || rc == -3) &&
                 dream.failed_allocations == 0 && dream.invalid_frees == 0 &&
                 fdk.failed_allocations == 0
                 && streaming_test == 0
             ? 0
             : 1;
}
