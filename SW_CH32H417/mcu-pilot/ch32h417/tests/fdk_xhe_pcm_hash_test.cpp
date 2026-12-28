#include "aacdecoder_lib.h"
#include "fdk_ch32_allocator.h"
#include "fdk_ch32_decoder.h"

#include <ctype.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

constexpr size_t kFastBytes = 9U * 1024U;
constexpr size_t kBulkBytes = 190U * 1024U;
constexpr size_t kConfigBytes = 24U;
constexpr size_t kMaximumAccessUnitBytes = 512U;
/* First 4096 samples are PCM output; the same allocation is the decoder's
   16 KiB FIXP_DBL Core5 workspace while a frame is being produced. */
constexpr size_t kMaximumPcmSamples = 2U * 2U * 2048U;

constexpr uint64_t kExpectedFrames = UINT64_C(20813);
constexpr uint64_t kExpectedCompressedBytes = UINT64_C(2714982);
constexpr uint64_t kExpectedPcmSamples = UINT64_C(85250048);
/* Golden for FDK_FORCE_PORTABLE_ARITH, the arithmetic selected by V5F. */
constexpr uint64_t kExpectedPcmHash = UINT64_C(0xea672b8f0a83bcbc);

alignas(8) uint8_t fast_memory[kFastBytes];
alignas(8) uint8_t bulk_memory[kBulkBytes];
uint8_t access_unit[kMaximumAccessUnitBytes];

int fail(const char *message) {
  fprintf(stderr, "FDK xHE-AAC PCM regression: FAIL: %s\n", message);
  return 1;
}

uint64_t hash_pcm(uint64_t hash, const int16_t *samples, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    const uint16_t sample = static_cast<uint16_t>(samples[i]);
    hash = (hash ^ (sample & 0xffU)) * UINT64_C(1099511628211);
    hash = (hash ^ (sample >> 8)) * UINT64_C(1099511628211);
  }
  return hash;
}

int compare_live_blocks(const void *left, const void *right) {
  const auto *a = static_cast<const fdk_ch32_live_allocation *>(left);
  const auto *b = static_cast<const fdk_ch32_live_allocation *>(right);
  if (a->charged_bytes < b->charged_bytes)
    return 1;
  if (a->charged_bytes > b->charged_bytes)
    return -1;
  return 0;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: %s stream.raw access-unit-sizes.txt\n", argv[0]);
    return 2;
  }

  FILE *raw = fopen(argv[1], "rb");
  FILE *sizes = fopen(argv[2], "r");
  if (raw == nullptr || sizes == nullptr)
    return fail("cannot open the regression fixture");

  uint8_t config[kConfigBytes];
  if (fread(config, 1, sizeof(config), raw) != sizeof(config))
    return fail("truncated AudioSpecificConfig");

  /* The production graph uses a three-layer TT_DRM decoder. Verify that its
     baseline state fits and that the lifecycle returns every arena byte. */
  fdk_ch32_allocator_init(fast_memory, sizeof(fast_memory), bulk_memory,
                          sizeof(bulk_memory));
  fdk_ch32_decoder decoder{};
  if (fdk_ch32_decoder_open(&decoder, TT_DRM, 3) != FDK_CH32_OK)
    return fail("three-layer DRM decoder did not fit the target arenas");
  fdk_ch32_allocator_stats drm_open_stats{};
  fdk_ch32_allocator_get_stats(&drm_open_stats);
  fdk_ch32_decoder_close(&decoder);
  fdk_ch32_allocator_stats drm_closed_stats{};
  fdk_ch32_allocator_get_stats(&drm_closed_stats);
  if (drm_closed_stats.current_bytes != 0 ||
      drm_closed_stats.failed_allocations != 0 ||
      fdk_ch32_allocator_validate() != 0)
    return fail("DRM decoder open/close leaked or exhausted its arena");

  /* The stored fixture contains a standard MPEG USAC AudioSpecificConfig and
     raw access units. TT_MP4_RAW reaches the same FDK USAC synthesis path as
     TT_DRM after transport/config parsing, without involving the RF graph. */
  fdk_ch32_allocator_init(fast_memory, sizeof(fast_memory), bulk_memory,
                          sizeof(bulk_memory));
  decoder = {};
  if (fdk_ch32_decoder_open(&decoder, TT_MP4_RAW, 1) != FDK_CH32_OK)
    return fail("raw xHE-AAC decoder did not fit the target arenas");
  fdk_ch32_allocator_stats raw_open_stats{};
  fdk_ch32_allocator_get_stats(&raw_open_stats);
  auto *pcm = static_cast<int16_t *>(FDK_port_calloc(
      kMaximumPcmSamples, sizeof(int16_t), 0));
  if (pcm == nullptr)
    return fail("shared Core5/PCM workspace did not fit the target arenas");
  if (fdk_ch32_decoder_set_pcm_workspace(
          &decoder, pcm, kMaximumPcmSamples) != FDK_CH32_OK)
    return fail("xHE-AAC PCM workspace was rejected");
  if (fdk_ch32_decoder_configure(&decoder, config, sizeof(config)) !=
      FDK_CH32_OK)
    return fail("xHE-AAC AudioSpecificConfig was rejected");

  uint64_t frames = 0;
  uint64_t compressed_bytes = 0;
  uint64_t pcm_samples = 0;
  uint64_t pcm_hash = UINT64_C(1469598103934665603);
  fdk_ch32_frame_info final_frame{};
  size_t access_unit_bytes = 0;
  while (fscanf(sizes, "%zu", &access_unit_bytes) == 1) {
    if (access_unit_bytes == 0 ||
        access_unit_bytes > sizeof(access_unit) ||
        fread(access_unit, 1, access_unit_bytes, raw) != access_unit_bytes)
      return fail("invalid or truncated access unit");

    fdk_ch32_frame_info frame{};
    const int status = fdk_ch32_decoder_decode(
        &decoder, access_unit, access_unit_bytes, pcm,
        kMaximumPcmSamples, &frame);
    if (status != FDK_CH32_OK)
      return fail("xHE-AAC access-unit decode failed");
    const size_t samples = static_cast<size_t>(frame.channels) *
                           static_cast<size_t>(frame.samples_per_channel);
    if (samples == 0 || samples > kMaximumPcmSamples)
      return fail("decoder returned invalid PCM dimensions");

    pcm_hash = hash_pcm(pcm_hash, pcm, samples);
    ++frames;
    compressed_bytes += access_unit_bytes;
    pcm_samples += samples;
    final_frame = frame;
    /* Roughly every 10.9 seconds of decoded audio, audit every block/link and
       allocator counter. This fixture represents about 14.8 minutes of PCM. */
    if ((frames & 255U) == 0 && fdk_ch32_allocator_validate() != 0)
      return fail("FDK arena metadata corrupted during xHE-AAC decode");
  }
  /* ffprobe's CSV writer leaves a comma after this fixture's final value. */
  for (int trailing = fgetc(sizes); trailing != EOF;
       trailing = fgetc(sizes)) {
    if (trailing != ',' && !isspace(static_cast<unsigned char>(trailing)))
      return fail("malformed access-unit size table");
  }
  if (fgetc(raw) != EOF)
    return fail("raw fixture has bytes missing from the size table");

  fdk_ch32_allocator_stats decode_stats{};
  fdk_ch32_allocator_get_stats(&decode_stats);
  fdk_ch32_live_allocation live[192]{};
  const size_t live_count = fdk_ch32_allocator_get_live_allocations(live, 192);
  qsort(live, live_count < 192 ? live_count : 192, sizeof(live[0]),
        compare_live_blocks);
  fdk_ch32_decoder_close(&decoder);
  FDK_port_free(pcm);
  const uint32_t closed_integrity = fdk_ch32_allocator_validate();
  fdk_ch32_allocator_stats closed_stats{};
  fdk_ch32_allocator_get_stats(&closed_stats);
  fclose(sizes);
  fclose(raw);

  printf("FDK xHE-AAC PCM regression: frames=%" PRIu64
         " compressed=%" PRIu64 " pcm_samples=%" PRIu64
         " rate=%u channels=%u frame=%u hash=%016" PRIx64
         " drm/raw_open_peak=%zu/%zu decode_peak=%zu fast_peak=%zu"
         " bulk_peak=%zu"
         " live=%zu/%zu allocations=%zu failures=%zu\n",
         frames, compressed_bytes, pcm_samples, final_frame.sample_rate,
         final_frame.channels, final_frame.samples_per_channel, pcm_hash,
         drm_open_stats.peak_bytes, raw_open_stats.peak_bytes,
         decode_stats.peak_bytes,
         decode_stats.fast_peak_bytes, decode_stats.bulk_peak_bytes,
         decode_stats.current_bytes, live_count, decode_stats.allocation_count,
         decode_stats.failed_allocations);
  printf("FDK largest live blocks:\n");
  for (size_t i = 0; i < live_count && i < 20; ++i) {
    Dl_info symbol{};
    const char *name = dladdr(reinterpret_cast<void *>(live[i].caller),
                              &symbol) != 0 && symbol.dli_sname != nullptr
                           ? symbol.dli_sname
                           : "?";
    printf("  %c charged=%zu request=%zu section=0x%x tag=%u owner=%s\n",
           live[i].pool == 0 ? 'F' : 'B', live[i].charged_bytes,
           live[i].requested_bytes, live[i].section, live[i].overlay_tag,
           name);
  }

  if (frames != kExpectedFrames ||
      compressed_bytes != kExpectedCompressedBytes ||
      pcm_samples != kExpectedPcmSamples || final_frame.sample_rate != 48000 ||
      final_frame.channels != 2 || final_frame.samples_per_channel != 2048)
    return fail("decoded PCM structure differs from the golden result");
  if (pcm_hash != kExpectedPcmHash)
    return fail("decoded PCM hash differs from the golden result");
  if (decode_stats.failed_allocations != 0 || closed_stats.current_bytes != 0 ||
      closed_integrity != 0)
    return fail("decoder exhausted or leaked the fixed FDK arenas");

  puts("FDK xHE-AAC PCM regression: PASS");
  return 0;
}
