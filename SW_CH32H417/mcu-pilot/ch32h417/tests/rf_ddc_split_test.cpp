// Host qualification for the cross-core DDC split: running
// dream_ch32_rf_ddc_process_frontend on one state and feeding the emitted
// pairs through dream_ch32_rf_ddc_channel_filter on a second state must be
// bit-identical to the monolithic dream_ch32_rf_ddc_process, including the
// saturation counters. This is the contract the V3F (front end) and V5F
// (channel filter) images rely on.
#include "dream_ch32_rf_ddc.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

#ifndef DREAM_CH32_RF_ADC_SAMPLE_RATE
#define DREAM_CH32_RF_ADC_SAMPLE_RATE 2000000u
#endif
#ifndef DREAM_CH32_RF_CIC_DECIMATION
#define DREAM_CH32_RF_CIC_DECIMATION 1u
#endif
#ifndef DREAM_CH32_RF_INPUT_STRIDE
#define DREAM_CH32_RF_INPUT_STRIDE 8u
#endif
#ifndef DREAM_CH32_RF_DMA_BLOCK_SAMPLES
#define DREAM_CH32_RF_DMA_BLOCK_SAMPLES 800u
#endif

uint64_t fnv1a(const int16_t *samples, size_t count) {
  uint64_t hash = UINT64_C(1469598103934665603);
  for (size_t i = 0; i < count; ++i) {
    const uint16_t bits = static_cast<uint16_t>(samples[i]);
    hash = (hash ^ (bits & 0xffu)) * UINT64_C(1099511628211);
    hash = (hash ^ (bits >> 8)) * UINT64_C(1099511628211);
  }
  return hash;
}

// Deterministic blocker-plus-noise excitation in the 12-bit offset-binary
// domain: a strong 1 kHz tone at the ADC, a weaker off-channel tone, and an
// 8-bit LCB PRN sequence so every code path (rounding, saturation) is hit.
void fill_adc_block(uint16_t *block, size_t count, uint32_t *prng,
                    uint64_t sample_index) {
  for (size_t i = 0; i < count; ++i) {
    *prng = *prng * UINT32_C(1664525) + UINT32_C(1013904223);
    const int32_t noise = static_cast<int32_t>((*prng >> 24) & 0x1fu) - 16;
    const double t = static_cast<double>(sample_index + i) /
                     DREAM_CH32_RF_ADC_SAMPLE_RATE;
#ifdef DREAM_CH32_RF_PREFILTER_8X
    const double tone = 20.0 * std::sin(2.0 * 3.14159265358979323846 *
                                        781000.0 * t);
    const double blocker = 200.0 * std::sin(2.0 * 3.14159265358979323846 *
                                            792000.0 * t);
#else
    const double tone = 900.0 * std::sin(2.0 * 3.14159265358979323846 *
                                         12000.0 * t);
    const double blocker = 260.0 * std::sin(2.0 * 3.14159265358979323846 *
                                            71000.0 * t);
#endif
    double value = 2048.0 + tone + blocker + noise;
    if (value < 0.0)
      value = 0.0;
    if (value > 4095.0)
      value = 4095.0;
    block[i] = static_cast<uint16_t>(value);
  }
}

bool expect(bool condition, const char *message) {
  if (!condition) {
    std::printf("rf-ddc-split-test: FAIL: %s\n", message);
    return false;
  }
  return true;
}

}  // namespace

int main() {
  constexpr uint32_t kBlocks = 250;
  constexpr size_t kBlockSize = DREAM_CH32_RF_DMA_BLOCK_SAMPLES;
  constexpr uint32_t kTuneHz = 778000u;

  uint16_t adc[kBlockSize];
  int16_t monolithic[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
  int16_t frontend[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
  int16_t filtered[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];

  dream_ch32_rf_ddc whole{};
  dream_ch32_rf_ddc front{};
  dream_ch32_rf_ddc channel{};
  if (!expect(dream_ch32_rf_ddc_init(&whole, kTuneHz, 0) == 0, "init whole") ||
      !expect(dream_ch32_rf_ddc_init(&front, kTuneHz, 0) == 0, "init front") ||
      !expect(dream_ch32_rf_ddc_init(&channel, kTuneHz, 0) == 0,
              "init channel"))
    return 1;

  uint64_t accumulated_whole = UINT64_C(1469598103934665603);
  uint64_t accumulated_split = UINT64_C(1469598103934665603);
  size_t total_pairs = 0;
  uint32_t prng = UINT32_C(0x12345678);
  uint64_t sample_index = 0;

  for (uint32_t block = 0; block < kBlocks; ++block) {
    fill_adc_block(adc, kBlockSize, &prng, sample_index);
    sample_index += kBlockSize;

    const size_t whole_pairs = dream_ch32_rf_ddc_process(
        &whole, adc, kBlockSize, monolithic,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);

    const size_t front_pairs = dream_ch32_rf_ddc_process_frontend(
        &front, adc, kBlockSize, frontend,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    dream_ch32_rf_ddc_channel_filter(&channel, frontend, front_pairs,
                                     filtered);

    if (!expect(whole_pairs == front_pairs, "pair count mismatch"))
      return 1;
    if (!expect(std::memcmp(monolithic, filtered,
                            2 * whole_pairs * sizeof(int16_t)) == 0,
                "split output diverged from monolithic"))
      return 1;

    accumulated_whole = fnv1a(monolithic, 2 * whole_pairs) *
                            UINT64_C(1099511628211) ^ accumulated_whole;
    accumulated_split = fnv1a(filtered, 2 * whole_pairs) *
                            UINT64_C(1099511628211) ^ accumulated_split;
    total_pairs += whole_pairs;
  }

  // The split point must actually be inside the signal path: the front-end
  // (pre-channel-filter) stream has to differ from the filtered stream.
  bool differs = false;
  prng = UINT32_C(0x12345678);
  sample_index = 0;
  dream_ch32_rf_ddc probe_front{};
  dream_ch32_rf_ddc probe_channel{};
  dream_ch32_rf_ddc_init(&probe_front, kTuneHz, 0);
  dream_ch32_rf_ddc_init(&probe_channel, kTuneHz, 0);
  for (uint32_t block = 0; block < 40 && !differs; ++block) {
    fill_adc_block(adc, kBlockSize, &prng, sample_index);
    sample_index += kBlockSize;
    const size_t pairs = dream_ch32_rf_ddc_process_frontend(
        &probe_front, adc, kBlockSize, frontend,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    dream_ch32_rf_ddc_channel_filter(&probe_channel, frontend, pairs,
                                     filtered);
    differs = std::memcmp(frontend, filtered,
                          2 * pairs * sizeof(int16_t)) != 0;
  }
  if (!expect(differs, "front-end stream unexpectedly equals filtered stream"))
    return 1;

  // Saturation counters must partition, not duplicate: the whole path counts
  // cic+resampler+output clips in one state; the split accumulates the same
  // three counters across the two states.
  const uint32_t whole_clips = whole.cic_clip_samples +
                               whole.resampler_clip_samples +
                               whole.output_clip_samples;
  const uint32_t split_clips = front.cic_clip_samples +
                               front.resampler_clip_samples +
                               channel.output_clip_samples;
  if (!expect(whole_clips == split_clips, "clip counters disagree"))
    return 1;
  if (!expect(front.channel_index == 0 && channel.channel_index != 0,
              "channel state must live on the filter stage"))
    return 1;

  std::printf("rf-ddc-split-test: %zu pairs, whole=%016" PRIx64
              " split=%016" PRIx64 ", clips %u/%u: PASS\n",
              total_pairs, accumulated_whole, accumulated_split, whole_clips,
              split_clips);
  return 0;
}
