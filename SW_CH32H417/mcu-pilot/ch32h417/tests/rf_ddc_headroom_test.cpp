#include "dream_ch32_rf_ddc.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace {
constexpr double kPi = 3.14159265358979323846;

bool expect(bool condition, const char *message) {
  if (!condition)
    std::fprintf(stderr, "rf-ddc-headroom-test: %s\n", message);
  return condition;
}
}  // namespace

int main() {
  constexpr uint32_t kTuneHz = 778000u;
  constexpr size_t kBlockSamples = DREAM_CH32_RF_DMA_BLOCK_SAMPLES;
  constexpr size_t kRawSamples = 400000u;

  dream_ch32_rf_ddc ddc{};
  if (!expect(dream_ch32_rf_ddc_init(&ddc, kTuneHz, 0) == 0,
              "initialization failed"))
    return 1;

  uint16_t raw[kBlockSamples];
  int16_t iq[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
  uint64_t power = 0;
  uint32_t peak = 0;
  size_t pairs = 0;
  size_t measured_pairs = 0;
  for (size_t offset = 0; offset < kRawSamples; offset += kBlockSamples) {
    const size_t count = kRawSamples - offset < kBlockSamples
                             ? kRawSamples - offset
                             : kBlockSamples;
    for (size_t n = 0; n < count; ++n) {
      const double time = static_cast<double>(offset + n) /
                          DREAM_CH32_RF_ADC_SAMPLE_RATE;
      /* The 792 kHz component is 20 dB stronger than the wanted tone. The
         filtered stride-8 profile also exercises its 950 kHz notch with a
         large measured out-of-band blocker. All remain inside ADC rails. */
      const double sample =
          2048.0 + 20.0 * std::cos(2.0 * kPi * 781000.0 * time) +
          200.0 * std::cos(2.0 * kPi * 792000.0 * time)
#if defined(DREAM_CH32_RF_PREFILTER_8X)
          + 800.0 * std::cos(2.0 * kPi * 950000.0 * time)
#endif
          ;
      raw[n] = static_cast<uint16_t>(std::lround(sample));
    }
    const size_t made = dream_ch32_rf_ddc_process(
        &ddc, raw, count, iq, DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    for (size_t n = 0; n < made; ++n) {
      if (pairs + n < 256u) continue;
      const int32_t i = iq[2u * n];
      const int32_t q = iq[2u * n + 1u];
      power += static_cast<uint64_t>(i * i) +
               static_cast<uint64_t>(q * q);
      const uint32_t abs_i = i < 0 ? static_cast<uint32_t>(-i) : i;
      const uint32_t abs_q = q < 0 ? static_cast<uint32_t>(-q) : q;
      if (abs_i > peak) peak = abs_i;
      if (abs_q > peak) peak = abs_q;
      ++measured_pairs;
    }
    pairs += made;
  }

  const double rms = std::sqrt(static_cast<double>(power) / measured_pairs);
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  constexpr double kMinimumRms = 4400.0;
  constexpr double kMaximumRms = 4700.0;
#elif defined(DREAM_CH32_RF_PREFILTER_8X)
  constexpr double kMinimumRms = 2400.0;
  constexpr double kMaximumRms = 2600.0;
#else
  constexpr double kMinimumRms = 5000.0;
  constexpr double kMaximumRms = 5300.0;
#endif
  std::printf(
      "rf-ddc-headroom-test: %zu pairs, RMS %.1f, peak %u, clips %u/%u/%u\n",
      pairs, rms, peak, ddc.cic_clip_samples, ddc.resampler_clip_samples,
      ddc.output_clip_samples);
  if (!expect(ddc.cic_clip_samples == 0u, "CIC clipped the adjacent carrier") ||
      !expect(ddc.resampler_clip_samples == 0u,
              "resampler clipped the adjacent carrier") ||
      !expect(ddc.output_clip_samples == 0u,
              "channel output clipped the recovered wanted signal") ||
      !expect(rms > kMinimumRms && rms < kMaximumRms,
              "wanted-signal gain left its deterministic bound") ||
      !expect(peak < 6000u, "unexpected output peak"))
    return 1;
  return 0;
}
