#include "dream_ch32_allocator.h"
#include "dream_ch32_native_profile.h"
#include "dream_esp32.h"
#include "dream_esp32_profile.h"
#include "fdk_ch32_allocator.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" void dream_ch32_fixture_ffmpeg_packet_mutate(
    uint32_t index, uint8_t *data, uint32_t bytes) {
  const char *spec = std::getenv("IQ_FFMPEG_AU_XOR");
  if (spec == nullptr) return;
  unsigned selected, offset, mask;
  char trailing;
  if (std::sscanf(spec, "%u:%u:%x%c", &selected, &offset, &mask, &trailing) != 3 ||
      mask > 255u) {
    std::fprintf(stderr, "invalid IQ_FFMPEG_AU_XOR; expected AU:byte:hex-mask\n");
    std::exit(2);
  }
  if (index != selected) return;
  if (offset >= bytes) {
    std::fprintf(stderr, "IQ_FFMPEG_AU_XOR offset exceeds packet\n");
    std::exit(2);
  }
  data[offset] ^= static_cast<uint8_t>(mask);
  std::fprintf(stderr, "AU_MUTATION index=%u offset=%u xor=%02x\n",
               index, offset, mask);
}

extern "C" int32_t dream_ch32_ffmpeg_decode_debug[18] __attribute__((weak));

namespace {

/* This long recording exercises service changes absent from the short
   acquisition fixture. Measure its live set before imposing the RV32 limit. */
alignas(16) uint8_t dream_memory[1024U * 1024U];
dream_ch32_live_allocation peak_live[512];

uint16_t le16(const uint8_t *p) {
  return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t le32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

struct Source {
  const uint8_t *data;
  size_t bytes;
  size_t offset;
};

struct PcmResult {
  uint64_t hash = UINT64_C(1469598103934665603);
  uint32_t samples = 0;
  uint32_t nonzero = 0;
  uint32_t peak = 0;
  uint32_t rate = 0;
  uint32_t channels = 0;
  bool prefix_logged = false;
  int dump_fd = -1;
  uint32_t dump_start = 3670016u;
  uint32_t dump_samples = 262144u;
  dream_esp32_status last_status{};
};

int hash_pcm(const int16_t *samples, size_t count, uint32_t rate,
             uint32_t channels, void *context) {
  PcmResult &pcm = *static_cast<PcmResult *>(context);
  if (pcm.dump_fd >= 0) {
    const uint32_t kDumpStart = pcm.dump_start;
    const uint32_t kDumpEnd = kDumpStart + pcm.dump_samples;
    const uint32_t begin = pcm.samples;
    const uint32_t end = begin + static_cast<uint32_t>(count);
    const uint32_t from = begin > kDumpStart ? begin : kDumpStart;
    const uint32_t to = end < kDumpEnd ? end : kDumpEnd;
    if (from < to) {
      const uint8_t *data = reinterpret_cast<const uint8_t *>(
          samples + from - begin);
      size_t bytes = static_cast<size_t>(to - from) * sizeof(int16_t);
      while (bytes != 0) {
        const ssize_t written = write(pcm.dump_fd, data, bytes);
        if (written <= 0) {
          std::perror("PCM dump write");
          pcm.dump_fd = -1;
          break;
        }
        data += written;
        bytes -= static_cast<size_t>(written);
      }
    }
  }
  if (!pcm.prefix_logged && std::getenv("IQ_PCM_PREFIX") != nullptr &&
      count >= 16) {
    for (size_t start = 0; start + 16 <= count; ++start) {
      if (samples[start] == 0) continue;
      std::printf("IQ_PCM_PREFIX index=%u samples=", pcm.samples +
                  static_cast<uint32_t>(start));
      for (size_t i = 0; i < 16; ++i)
        std::printf("%d%s", samples[start + i], i == 15 ? "\n" : ",");
      pcm.prefix_logged = true;
      break;
    }
  }
  for (size_t i = 0; i < count; ++i) {
    const uint16_t value = static_cast<uint16_t>(samples[i]);
    const int32_t signed_value = samples[i];
    const uint32_t magnitude = static_cast<uint32_t>(
        signed_value < 0 ? -signed_value : signed_value);
    pcm.nonzero += signed_value != 0;
    if (magnitude > pcm.peak) pcm.peak = magnitude;
    pcm.hash ^= value & 0xffu;
    pcm.hash *= UINT64_C(1099511628211);
    pcm.hash ^= value >> 8;
    pcm.hash *= UINT64_C(1099511628211);
    if (std::getenv("IQ_PCM_CKPT") != nullptr &&
        ((pcm.samples + i + 1u) & 0x3ffffu) == 0u)
      std::printf("PCM_CKPT samples=%u hash=%016llx\n",
                  pcm.samples + static_cast<uint32_t>(i) + 1u,
                  static_cast<unsigned long long>(pcm.hash));
  }
  pcm.samples += static_cast<uint32_t>(count);
  pcm.rate = rate;
  pcm.channels = channels;
  return 0;
}

void status_update(const dream_esp32_status *status, void *context) {
  static_cast<PcmResult *>(context)->last_status = *status;
  if (const char* selected = std::getenv("IQ_AUDIO_SERVICE")) {
    const int service = std::atoi(selected);
    if (service >= 0 && service < DREAM_EMBEDDED_MAX_SERVICES &&
        status->services[service].active && status->services[service].audio &&
        status->selected_audio_service != service)
      dream_esp32_select_audio_service(service);
  }
  if (std::getenv("IQ_STATUS_TRACE")) {
    if (dream_ch32_ffmpeg_decode_debug != nullptr)
      std::fprintf(stderr, "IQ_CODEC open=%d/%d mask=%d\n",
          int(dream_ch32_ffmpeg_decode_debug[14]), int(dream_ch32_ffmpeg_decode_debug[15]),
          int(dream_ch32_ffmpeg_decode_debug[17]));
    std::fprintf(stderr, "IQ_STATUS seq=%u lock=%u%u%u%u%u snr=%.2f "
                 "overlay=%u payload=%u msc=%u/%u au=%u/%u pcm=%u label=%s\n",
                 status->sequence, status->acquisition, status->frame_sync,
                 status->fac, status->sdc, status->msc, status->snr_db,
                 status->acquisition_overlay_active, status->msc_payload_enabled,
                 status->msc_mlc_blocks, status->msc_demux_blocks,
                 status->audio_correct_access_units, status->audio_access_units,
                 status->audio_produced_samples, status->services[0].label);
  }
  if (std::getenv("IQ_VALIDATE_EACH_STATUS")) {
    const uint32_t faults = dream_ch32_allocator_validate();
    if (faults) {
      std::fprintf(stderr, "IQ_HEAP_FAULT sequence=%u faults=0x%08x\n",
                   status->sequence, faults);
      std::exit(3);
    }
  }
}

int read_iq(int16_t *samples, size_t sample_count, void *context) {
  Source &source = *static_cast<Source *>(context);
  if (sample_count > (source.bytes - source.offset) / sizeof(int16_t))
    return 1;
  const size_t bytes = sample_count * sizeof(int16_t);
  std::memcpy(samples, source.data + source.offset, bytes);
  source.offset += bytes;
  return 0;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc > 3) {
    std::fprintf(stderr, "usage: %s stereo-48k-s16-IQ.wav [heap-KiB]\n",
                 argv[0]);
    return 2;
  }
  const unsigned long heap_kib = argc == 3 ? std::strtoul(argv[2], nullptr, 10)
                                             : 184UL;
  if (heap_kib < 64 || heap_kib > sizeof(dream_memory) / 1024U) {
    std::fprintf(stderr, "invalid heap-KiB\n");
    return 2;
  }
  const int fd = open(argv[1], O_RDONLY);
  struct stat statbuf{};
  if (fd < 0 || fstat(fd, &statbuf) != 0 || statbuf.st_size < 44) {
    std::fprintf(stderr, "cannot open IQ WAV: %s\n", argv[1]);
    if (fd >= 0) close(fd);
    return 2;
  }
  const size_t file_bytes = static_cast<size_t>(statbuf.st_size);
  void *mapped = mmap(nullptr, file_bytes, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (mapped == MAP_FAILED) {
    std::fprintf(stderr, "cannot map IQ WAV\n");
    return 2;
  }
  const uint8_t *file = static_cast<const uint8_t *>(mapped);
  Source source{};
  bool format_ok = false;
  if (std::memcmp(file, "RIFF", 4) != 0 ||
      std::memcmp(file + 8, "WAVE", 4) != 0) {
    std::fprintf(stderr, "not a RIFF/WAVE file\n");
    munmap(mapped, file_bytes);
    return 2;
  }
  for (size_t pos = 12; pos <= file_bytes - 8;) {
    const uint32_t length = le32(file + pos + 4);
    const size_t payload = pos + 8;
    if (length > file_bytes - payload) break;
    if (std::memcmp(file + pos, "fmt ", 4) == 0 && length >= 16) {
      const uint8_t *fmt = file + payload;
      format_ok = le16(fmt) == 1 && le16(fmt + 2) == 2 &&
                  le32(fmt + 4) == 48000 && le16(fmt + 12) == 4 &&
                  le16(fmt + 14) == 16;
    } else if (std::memcmp(file + pos, "data", 4) == 0) {
      source.data = file + payload;
      source.bytes = length;
    }
    pos = payload + length + (length & 1U);
  }
  if (!format_ok || source.data == nullptr || (source.bytes & 3U) != 0) {
    std::fprintf(stderr, "expected stereo 48 kHz S16 I/Q WAV\n");
    munmap(mapped, file_bytes);
    return 2;
  }

  dream_ch32_native_profile_init(dream_memory,
                                 static_cast<size_t>(heap_kib) * 1024U);
  dream_ch32_native_profile_enable();
  PcmResult pcm{};
  if (const char *dump_start = std::getenv("IQ_PCM_DUMP_START")) {
    char *end = nullptr;
    const unsigned long parsed = std::strtoul(dump_start, &end, 0);
    if (end == dump_start || *end != '\0' || parsed > UINT32_MAX - 262144u) {
      std::fprintf(stderr, "invalid IQ_PCM_DUMP_START\n");
      munmap(mapped, file_bytes);
      return 2;
    }
    pcm.dump_start = static_cast<uint32_t>(parsed);
  }
  if (const char *dump_path = std::getenv("IQ_PCM_DUMP")) {
    if (const char *length = std::getenv("IQ_PCM_DUMP_SAMPLES")) {
      char *end = nullptr;
      const unsigned long parsed = std::strtoul(length, &end, 0);
      if (end == length || *end != '\0' || parsed > UINT32_MAX - pcm.dump_start) {
        std::fprintf(stderr, "invalid IQ_PCM_DUMP_SAMPLES\n");
        munmap(mapped, file_bytes);
        return 2;
      }
      pcm.dump_samples = static_cast<uint32_t>(parsed);
    }
    pcm.dump_fd = open(dump_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (pcm.dump_fd < 0) {
      std::perror("PCM dump open");
      munmap(mapped, file_bytes);
      return 2;
    }
  }
  dream_esp32_set_pcm_sink(hash_pcm, &pcm);
  dream_esp32_set_status_sink(status_update, &pcm);
  dream_esp32_report report{};
  const dream_esp32_iq_input_mode input_mode = std::getenv("IQ_INPUT_USB")
      ? DREAM_IQ_INPUT_USB : DREAM_IQ_INPUT_ZERO_IF;
  const int result = dream_esp32_decode_live_s16_profile(
      read_iq, &source, 48000, input_mode, 0, &report);
  if (pcm.dump_fd >= 0) close(pcm.dump_fd);
  const uint32_t dream_integrity = dream_ch32_allocator_validate();
  const uint32_t fdk_integrity = fdk_ch32_allocator_validate();
  dream_ch32_allocator_stats dream_stats{};
  dream_ch32_allocator_get_stats(&dream_stats);
  std::printf("IQ_PCM_HASH heap_kib=%lu result=%d "
              "input_bytes=%zu consumed_bytes=%zu "
              "iq_samples=%u pcm_samples=%u pcm_nonzero=%u pcm_peak=%u "
              "rate=%u channels=%u hash=%016llx "
              "lock=%u%u%u%u%u audio=%u/%u/%u/%u "
              "heap_current=%zu heap_peak=%zu heap_largest=%zu "
              "overlay_peak=%zu/%zu heap_fail=%zu/%zu "
              "integrity=%08x/%08x\n",
              heap_kib, result, source.bytes, source.offset,
              report.input_complex_samples, pcm.samples,
              pcm.nonzero, pcm.peak,
              pcm.rate, pcm.channels,
              static_cast<unsigned long long>(pcm.hash),
              pcm.last_status.acquisition, pcm.last_status.frame_sync,
              pcm.last_status.fac, pcm.last_status.sdc,
              pcm.last_status.msc,
              pcm.last_status.audio_superframes,
              pcm.last_status.audio_good_superframes,
              pcm.last_status.audio_access_units,
              pcm.last_status.audio_correct_access_units,
              dream_stats.primary_current_bytes,
              dream_stats.primary_peak_bytes,
              dream_stats.primary_largest_free_block,
              dream_stats.overlay_peak_bytes,
              dream_stats.overlay_spill_peak_bytes,
              dream_stats.failed_allocations,
              dream_stats.last_failed_request,
              dream_integrity, fdk_integrity);
  const size_t live_count = dream_ch32_allocator_get_primary_peak_live_allocations(
      peak_live, sizeof(peak_live) / sizeof(peak_live[0]));
  std::sort(peak_live, peak_live + live_count,
            [](const dream_ch32_live_allocation &a,
               const dream_ch32_live_allocation &b) {
              return a.charged_bytes > b.charged_bytes;
            });
  const uintptr_t image_base = dream_ch32_native_profile_image_base();
  for (size_t i = 0; i < live_count && i < 16; ++i)
    std::printf("IQ_HEAP_PEAK rank=%zu bytes=%zu caller_offset=0x%zx "
                "phase=%u\n", i + 1, peak_live[i].charged_bytes,
                static_cast<size_t>(peak_live[i].caller - image_base),
                peak_live[i].phase);
  if (std::getenv("IQ_PROFILE_TIMING")) {
    for (int stage = 0; stage < DREAM_PROFILE_STAGE_COUNT; ++stage) {
      dream_profile_stats stats{};
      dream_profile_get_stats(static_cast<dream_esp32_profile_stage>(stage), &stats);
      std::printf("HOST_PROFILE stage=%d nanoseconds=%llu calls=%u\n", stage,
                  (unsigned long long)stats.cycles, stats.calls);
    }
  }
  munmap(mapped, file_bytes);
  return pcm.samples != 0 && pcm.nonzero != 0 &&
                 dream_integrity == 0 && fdk_integrity == 0
             ? 0 : 1;
}
