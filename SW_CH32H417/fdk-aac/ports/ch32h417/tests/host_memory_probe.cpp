#include "aacdecoder_lib.h"
#include "fdk_ch32_allocator.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

#ifndef FDK_PROBE_FAST_KIB
#define FDK_PROBE_FAST_KIB 9
#endif
#ifndef FDK_PROBE_BULK_KIB
#define FDK_PROBE_BULK_KIB 190
#endif
constexpr size_t kFastBytes = FDK_PROBE_FAST_KIB * 1024;
constexpr size_t kBulkBytes = FDK_PROBE_BULK_KIB * 1024;
alignas(8) uint8_t fast_memory[kFastBytes];
alignas(8) uint8_t bulk_memory[kBulkBytes];
uint8_t access_unit[8192];

int fail(const char *message) {
  fprintf(stderr, "host_memory_probe: %s\n", message);
  return 1;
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
    return fail("cannot open fixture");

  uint8_t config[24];
  if (fread(config, 1, sizeof(config), raw) != sizeof(config))
    return fail("truncated AudioSpecificConfig");

  fdk_ch32_allocator_init(fast_memory, sizeof(fast_memory), bulk_memory,
                          sizeof(bulk_memory));
  HANDLE_AACDECODER drm_decoder = aacDecoder_Open(TT_DRM, 3);
  if (drm_decoder == nullptr)
    return fail("bounded arena cannot open a three-layer DRM decoder");
  fdk_ch32_allocator_stats drm_stats{};
  fdk_ch32_allocator_get_stats(&drm_stats);
  aacDecoder_Close(drm_decoder);

  fdk_ch32_allocator_init(fast_memory, sizeof(fast_memory), bulk_memory,
                          sizeof(bulk_memory));
  HANDLE_AACDECODER decoder = aacDecoder_Open(TT_MP4_RAW, 1);
  if (decoder == nullptr)
    return fail("bounded arena cannot open the decoder");
  auto *pcm = static_cast<INT_PCM *>(
      FDK_port_calloc(8192, sizeof(INT_PCM), 0));
  if (pcm == nullptr)
    return fail("shared Core5/PCM workspace does not fit");
  if (aacDecoder_SetExternalWorkBufferCore5(
          decoder, pcm, static_cast<UINT>(8192 * sizeof(*pcm))) != AAC_DEC_OK)
    return fail("external PCM workspace rejected");

  UCHAR *config_ptr = config;
  UINT config_bytes = sizeof(config);
  AAC_DECODER_ERROR error =
      aacDecoder_ConfigRaw(decoder, &config_ptr, &config_bytes);
  if (error != AAC_DEC_OK)
    return fail("AudioSpecificConfig rejected");

  size_t au_bytes = 0;
  unsigned frames = 0;
  uint64_t pcm_hash = UINT64_C(1469598103934665603);
  while (fscanf(sizes, "%zu", &au_bytes) == 1) {
    if (au_bytes > sizeof(access_unit) ||
        fread(access_unit, 1, au_bytes, raw) != au_bytes)
      return fail("bad access-unit fixture");
    UCHAR *input = access_unit;
    UINT input_bytes = (UINT)au_bytes;
    UINT valid_bytes = input_bytes;
    error = aacDecoder_Fill(decoder, &input, &input_bytes, &valid_bytes);
    if (error != AAC_DEC_OK || valid_bytes != 0)
      return fail("decoder input buffer rejected an access unit");
    error = aacDecoder_DecodeFrame(decoder, pcm, 8192, 0);
    if (error != AAC_DEC_OK)
      return fail("xHE-AAC decode failed");
    CStreamInfo *frame_info = aacDecoder_GetStreamInfo(decoder);
    if (frame_info == nullptr || frame_info->numChannels <= 0 ||
        frame_info->frameSize <= 0)
      return fail("decoder returned invalid frame dimensions");
    const size_t samples = static_cast<size_t>(frame_info->numChannels) *
                           static_cast<size_t>(frame_info->frameSize);
    if (samples > 8192)
      return fail("decoder returned an oversized PCM frame");
    for (size_t i = 0; i < samples; ++i) {
      const uint16_t sample = static_cast<uint16_t>(pcm[i]);
      pcm_hash = (pcm_hash ^ (sample & 0xffu)) * UINT64_C(1099511628211);
      pcm_hash = (pcm_hash ^ (sample >> 8)) * UINT64_C(1099511628211);
    }
    ++frames;
  }

  fdk_ch32_allocator_stats stats{};
  fdk_ch32_allocator_get_stats(&stats);
  CStreamInfo *info = aacDecoder_GetStreamInfo(decoder);
  printf("frames=%u rate=%d channels=%d frame=%d pcm_hash=%016llx "
         "drm_open_peak=%zu "
         "capacity=%zu peak=%zu "
         "current=%zu largest_free=%zu fast_peak=%zu fast_free=%zu "
         "bulk_peak=%zu bulk_free=%zu allocations=%zu failures=%zu\n",
         frames, info == nullptr ? 0 : info->sampleRate,
         info == nullptr ? 0 : info->numChannels,
         info == nullptr ? 0 : info->frameSize,
         static_cast<unsigned long long>(pcm_hash), drm_stats.peak_bytes,
         stats.capacity_bytes,
         stats.peak_bytes, stats.current_bytes, stats.largest_free_block,
         stats.fast_peak_bytes, stats.fast_largest_free_block,
         stats.bulk_peak_bytes, stats.bulk_largest_free_block,
         stats.allocation_count, stats.failed_allocations);

  aacDecoder_Close(decoder);
  FDK_port_free(pcm);
  fdk_ch32_allocator_stats closed_stats{};
  fdk_ch32_allocator_get_stats(&closed_stats);
  fclose(sizes);
  fclose(raw);
  if (closed_stats.current_bytes != 0)
    return fail("decoder close leaked arena allocations");
  return frames == 0 || stats.failed_allocations != 0 ? 1 : 0;
}
