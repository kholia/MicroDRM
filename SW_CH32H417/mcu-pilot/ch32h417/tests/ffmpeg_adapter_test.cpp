// Replay real AUs through the firmware adapter, including its packet reuse,
// limiter, static allocations, and close/reopen ownership boundaries.
#include "sourcedecoders/ffmpeg_aac_codec.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef DREAM_FFMPEG_TEST_RF_SPILL
extern "C" uint32_t* dream_ch32_ffmpeg_rf_iq_spill(void);
extern "C" void* av_malloc(size_t);
#endif
extern "C" int32_t dream_ch32_ffmpeg_decode_debug[18];

int main(int argc, char **argv) {
  if (argc != 3) return 2;
  CAudioParam parameters;
  parameters.eAudioCoding = CAudioParam::AC_xHE_AAC;
  parameters.eAudioMode = CAudioParam::AM_MONO;
  parameters.eAudioSamplRate = CAudioParam::AS_32KHZ;
  // The saved FDK config includes the two-byte type-9 header.
  parameters.xHE_AAC_config = {0xe3, 0x2a, 0xea, 0x00, 0x00};
  FfmpegAacCodec codec;
#ifdef DREAM_FFMPEG_TEST_RF_SPILL
  uint32_t* spill = dream_ch32_ffmpeg_rf_iq_spill();
  for (unsigned i = 0; i < 4096; ++i) spill[i] = 0xa53c0000U + i;
#endif
  for (unsigned pass = 0; pass < 3; ++pass) {
    int rate = 0;
    if (!codec.DecOpen(parameters, rate) || rate != 32000) {
      std::fprintf(stderr, "adapter open: stage=%d status=%d rate=%d\n",
                   dream_ch32_ffmpeg_decode_debug[14],
                   dream_ch32_ffmpeg_decode_debug[15], rate);
      return 1;
    }
    FILE *raw = std::fopen(argv[1], "rb");
    FILE *sizes = std::fopen(argv[2], "r");
    assert(raw && sizes && std::fseek(raw, 9, SEEK_SET) == 0);
    size_t bytes, units = 0, samples = 0;
    int peak = 0;
    while (std::fscanf(sizes, "%zu", &bytes) == 1) {
      std::vector<uint8_t> packet(bytes);
      assert(std::fread(packet.data(), 1, bytes, raw) == bytes);
      const int16_t *pcm = nullptr;
      int frames = 0, channels = 0;
      assert(codec.DecodeInterleavedS16(packet, 0, pcm, frames, channels) ==
             CAudioCodec::DECODER_ERROR_OK);
      assert(pcm && frames == 4096 && channels == 1);
#ifdef DREAM_FFMPEG_TEST_RF_SPILL
      assert(av_malloc(16384) == nullptr);
      for (unsigned i = 0; i < 4096; ++i) assert(spill[i] == 0xa53c0000U + i);
#endif
      for (int i = 0; i < frames; ++i)
        if (std::abs(int(pcm[i])) > peak) peak = std::abs(int(pcm[i]));
      samples += frames;
      ++units;
    }
    assert(units == 49 && samples == 200704 && peak > 32);
    assert(std::feof(sizes) && std::fgetc(raw) == EOF);
    std::fclose(raw);
    std::fclose(sizes);
    codec.DecClose();
    std::printf("PASS adapter replay %u: AUs=%zu samples=%zu peak=%d\n",
                pass + 1, units, samples, peak);
  }
}
