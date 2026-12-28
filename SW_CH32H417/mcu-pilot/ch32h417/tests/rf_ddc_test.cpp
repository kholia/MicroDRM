#include "dream_ch32_rf_ddc.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;

bool expect(bool condition, const char *message) {
  if (!condition)
    std::fprintf(stderr, "rf-ddc-test: %s\n", message);
  return condition;
}

}  // namespace

int main() {
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u || \
    DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u
  constexpr uint32_t kStationHz = 778000;
#else
  constexpr uint32_t kStationHz = 1000000;
#endif
  constexpr uint32_t kToneHz = 3000;
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  constexpr double kToneAmplitude = 300.0;
  constexpr double kMinimumRms = 15000.0;
  constexpr double kMaximumRms = 19000.0;
#elif defined(DREAM_CH32_RF_PREFILTER_8X)
  constexpr double kToneAmplitude = 200.0;
  constexpr double kMinimumRms = 22000.0;
  constexpr double kMaximumRms = 28000.0;
  /* This profile runs a much smaller ADC tone to exercise its live gain.
     Quantization of out-of-channel tones sets the measured noise floor. */
  constexpr double kMinimumFarBlockerRejectionDb = 40.0;
#else
  constexpr double kToneAmplitude = 1200.0;
  constexpr double kMinimumRms = 4000.0;
  constexpr double kMaximumRms = 5500.0;
#endif
#if !defined(DREAM_CH32_RF_PREFILTER_8X)
  constexpr double kMinimumFarBlockerRejectionDb = 45.0;
#endif
  constexpr size_t kRawSamples = 300000;
  constexpr size_t kBlockSamples = DREAM_CH32_RF_DMA_BLOCK_SAMPLES;

  dream_ch32_rf_ddc ddc{};
  if (!expect(dream_ch32_rf_ddc_init(&ddc, kStationHz, 0) == 0,
              "initialization failed") ||
      !expect(ddc.channel_profile == DREAM_CH32_RF_CHANNEL_NARROW_9K,
              "narrow channel profile is not the reset default") ||
      !expect(dream_ch32_rf_ddc_set_channel_profile(&ddc, 3u) != 0,
              "invalid channel profile was accepted") ||
      !expect(dream_ch32_rf_ddc_set_frequency(
                  &ddc, DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u) != 0,
              "Nyquist-edge tune was accepted"))
    return 1;

  for (uint32_t hz =
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
           DREAM_CH32_RF_ADC_SAMPLE_RATE / 4u + 1u;
#else
           0;
#endif
       hz < DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u; ++hz) {
    dream_ch32_rf_ddc exact{};
    dream_ch32_rf_ddc_set_frequency(&exact, hz);
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
    const uint32_t alias_hz = DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u - hz;
    const uint32_t reference = 0u - static_cast<uint32_t>(
        ((static_cast<uint64_t>(alias_hz) << 32) +
         DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u) /
        DREAM_CH32_RF_ADC_SAMPLE_RATE);
#else
    const uint32_t reference = static_cast<uint32_t>(
        ((static_cast<uint64_t>(hz) << 32) +
         DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u) /
        DREAM_CH32_RF_ADC_SAMPLE_RATE);
#endif
    if (!expect(exact.phase_increment == reference,
                "32-bit tuning reduction disagrees with exact division"))
      return 1;
  }

  std::vector<int16_t> iq;
  iq.reserve(kRawSamples * DREAM_CH32_RF_IQ_SAMPLE_RATE /
             DREAM_CH32_RF_ADC_SAMPLE_RATE * 2u + 128u);
  uint16_t raw[kBlockSamples];
  int16_t converted[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
  /* The live capture primes one DMA bank before enabling the ADC, then
     resets the DDC. Its first real bank must still match the cold-start
     sample-exact vector below. */
  for (size_t i = 0; i < kBlockSamples; ++i)
    raw[i] = 2048u;
  if (!expect(dream_ch32_rf_ddc_process(
                  &ddc, raw, kBlockSamples, converted,
                  DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK) > 0u,
              "DDC warm-up produced no output") ||
      !expect(dream_ch32_rf_ddc_init(&ddc, kStationHz, 0) == 0,
              "DDC reset after warm-up failed"))
    return 1;
  size_t raw_offset = 0;
  while (raw_offset < kRawSamples) {
    const size_t count =
        kRawSamples - raw_offset < kBlockSamples
            ? kRawSamples - raw_offset
            : kBlockSamples;
    for (size_t i = 0; i < count; ++i) {
      const double phase =
          2.0 * kPi * (kStationHz + kToneHz) * (raw_offset + i) /
          DREAM_CH32_RF_ADC_SAMPLE_RATE;
      int value = static_cast<int>(std::lround(2048.0 + kToneAmplitude *
                                               std::cos(phase)));
      if (value < 0)
        value = 0;
      if (value > 4095)
        value = 4095;
      raw[i] = static_cast<uint16_t>(value);
    }
    const size_t pairs = dream_ch32_rf_ddc_process(
        &ddc, raw, count, converted,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    if (!expect(pairs <= DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK,
                "DMA-bank output bound exceeded"))
      return 1;
    iq.insert(iq.end(), converted, converted + 2u * pairs);
    raw_offset += count;
  }

  const size_t pairs = iq.size() / 2u;
  const size_t ideal_pairs =
      kRawSamples * DREAM_CH32_RF_IQ_SAMPLE_RATE /
      DREAM_CH32_RF_ADC_SAMPLE_RATE;
  if (!expect(pairs <= ideal_pairs && pairs + 16u >= ideal_pairs,
              "unexpected RF-to-IQ rate conversion count") ||
      !expect(ddc.cic_clip_samples == 0u,
              "CIC unexpectedly clipped the nominal regression vector") ||
      !expect(ddc.resampler_clip_samples == 0u,
              "resampler unexpectedly clipped the nominal regression vector") ||
      !expect(ddc.output_clip_samples == 0u,
              "channel output unexpectedly clipped the nominal regression vector"))
    return 1;

  uint64_t iq_hash = UINT64_C(1469598103934665603);
  for (const int16_t signed_sample : iq) {
    const uint16_t sample = static_cast<uint16_t>(signed_sample);
    iq_hash ^= sample & 0xffu;
    iq_hash *= UINT64_C(1099511628211);
    iq_hash ^= sample >> 8;
    iq_hash *= UINT64_C(1099511628211);
  }
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 5000000u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x20a40228a7e4a7ff);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 4000000u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x819f05a8afd0bd5c);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 8u
#if defined(DREAM_CH32_RF_PREFILTER_8X)
#if DREAM_CH32_RF_PREFILTER_FRACTION_BITS == 2u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xa26376d7596fa6b2);
#else
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x27ee9dbb6f9d0456);
#endif
#elif defined(DREAM_CH32_RF_SHORT_NARROW_FIR) && \
    defined(DREAM_CH32_RF_TRIM_RESAMPLER)
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x9591cb45981e3d80);
#elif defined(DREAM_CH32_RF_SHORT_NARROW_FIR)
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xd82eb34e58603d77);
#else
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x5c8413c35afdd113);
#endif
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 4u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x3f1734a389afc4c6);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 2u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xa01fbc0576acb514);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xa8cf14c3d64411f9);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u
#if defined(DREAM_CH32_RF_SHORT_NARROW_FIR) && defined(DREAM_CH32_RF_TRIM_RESAMPLER)
  constexpr uint64_t kExpectedIqHash = UINT64_C(0x1dd1032ca7087e5d);
#elif defined(DREAM_CH32_RF_SHORT_NARROW_FIR)
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xd9930974e4a227d8);
#elif defined(DREAM_CH32_RF_TRIM_RESAMPLER)
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xe1a8034e7274c483);
#else
  constexpr uint64_t kExpectedIqHash = UINT64_C(0xfc1eea6a8f88fdde);
#endif
#else
#error "Add the sample-exact hash for this tested RF sample rate"
#endif
  if (iq_hash != kExpectedIqHash)
    std::fprintf(stderr,
                 "rf-ddc-test: sample-exact I/Q hash changed: %016llx\n",
                 static_cast<unsigned long long>(iq_hash));
  if (!expect(iq_hash == kExpectedIqHash, "sample-exact I/Q hash changed"))
    return 1;

#if defined(DREAM_CH32_RF_PREFILTER_8X) && DREAM_CH32_RF_PREFILTER_FRACTION_BITS == 2u
  /* A strong nominal tone misses the rounding loss that affected reception.
     Exercise a two-ADC-code wanted tone beside a twenty-code 792 kHz carrier.
     Removing the fractional bits reduces this case from about 14 to 3 dB SNR. */
  dream_ch32_rf_ddc weak_ddc{};
  dream_ch32_rf_ddc_init(&weak_ddc, 778000, 0);
  size_t weak_pairs = 0;
  size_t weak_used = 0;
  double weak_re = 0, weak_im = 0, weak_power = 0;
  constexpr size_t weak_raw_samples = 400000;
  for (size_t offset = 0; offset < weak_raw_samples;) {
    const size_t count = weak_raw_samples - offset < kBlockSamples
        ? weak_raw_samples - offset : kBlockSamples;
    for (size_t i = 0; i < count; ++i) {
      const double time = double(offset + i) / DREAM_CH32_RF_ADC_SAMPLE_RATE;
      raw[i] = static_cast<uint16_t>(std::lround(2048.0 +
          2.0 * std::cos(2.0 * kPi * 781234.0 * time) +
          20.0 * std::cos(2.0 * kPi * 792000.0 * time)));
    }
    const size_t count_iq = dream_ch32_rf_ddc_process(
        &weak_ddc, raw, count, converted, DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    for (size_t n = 0; n < count_iq; ++n, ++weak_pairs) {
      if (weak_pairs < 256) continue;
      const double angle = 2.0 * kPi * 3234.0 * weak_pairs /
                           DREAM_CH32_RF_IQ_SAMPLE_RATE;
      const double a = converted[2 * n], b = converted[2 * n + 1];
      weak_re += a * std::cos(angle) + b * std::sin(angle);
      weak_im += b * std::cos(angle) - a * std::sin(angle);
      weak_power += a * a + b * b;
      ++weak_used;
    }
    offset += count;
  }
  const double weak_signal = (weak_re * weak_re + weak_im * weak_im) /
                             (double(weak_used) * weak_used);
  const double weak_noise = weak_power / weak_used - weak_signal;
  const double weak_snr = 10.0 * std::log10(weak_signal / weak_noise);
  std::printf("rf-ddc-test: two-code wanted tone SNR %.1f dB\n", weak_snr);
  if (!expect(weak_snr > 10.0, "weak RF loses precision before amplification"))
    return 1;
#endif

  double wanted_re = 0.0;
  double wanted_im = 0.0;
  double image_re = 0.0;
  double image_im = 0.0;
  double power = 0.0;
  const size_t discard = 128;
  for (size_t n = discard; n < pairs; ++n) {
    const double i = iq[2u * n];
    const double q = iq[2u * n + 1u];
    const double angle =
        2.0 * kPi * kToneHz * static_cast<double>(n - discard) /
        DREAM_CH32_RF_IQ_SAMPLE_RATE;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    wanted_re += i * cosine + q * sine;
    wanted_im += q * cosine - i * sine;
    image_re += i * cosine - q * sine;
    image_im += q * cosine + i * sine;
    power += i * i + q * q;
  }
  const double wanted = std::hypot(wanted_re, wanted_im);
  const double image = std::hypot(image_re, image_im);
  const double rms = std::sqrt(power / (pairs - discard));
  const double rejection_db = 20.0 * std::log10(wanted / image);

  const auto tone_rms = [&](int32_t offset_hz, uint32_t profile,
                            uint32_t tune_hz) {
    dream_ch32_rf_ddc tone_ddc{};
    dream_ch32_rf_ddc_init(&tone_ddc, tune_hz, 0);
    if (dream_ch32_rf_ddc_set_channel_profile(&tone_ddc, profile) != 0)
      return std::make_pair(0.0, 0.0);
    size_t tone_raw_offset = 0;
    size_t tone_pairs = 0;
    double tone_power = 0.0;
    double tone_re = 0.0;
    double tone_im = 0.0;
    while (tone_raw_offset < kRawSamples) {
      const size_t count =
          kRawSamples - tone_raw_offset < kBlockSamples
              ? kRawSamples - tone_raw_offset
              : kBlockSamples;
      for (size_t i = 0; i < count; ++i) {
        const double phase =
            2.0 * kPi * (static_cast<int32_t>(tune_hz) + offset_hz) *
            (tone_raw_offset + i) / DREAM_CH32_RF_ADC_SAMPLE_RATE;
        raw[i] = static_cast<uint16_t>(std::lround(
            2048.0 + kToneAmplitude * std::cos(phase)));
      }
      const size_t converted_pairs = dream_ch32_rf_ddc_process(
          &tone_ddc, raw, count, converted,
          DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
      for (size_t n = 0; n < converted_pairs; ++n) {
        if (tone_pairs >= discard) {
          const double i = converted[2u * n];
          const double q = converted[2u * n + 1u];
          const double angle =
              2.0 * kPi * offset_hz * (tone_pairs - discard) /
              DREAM_CH32_RF_IQ_SAMPLE_RATE;
          const double cosine = std::cos(angle);
          const double sine = std::sin(angle);
          tone_re += i * cosine + q * sine;
          tone_im += q * cosine - i * sine;
          tone_power += i * i + q * q;
        }
        ++tone_pairs;
      }
      tone_raw_offset += count;
    }
    const double samples = tone_pairs - discard;
    return std::make_pair(std::sqrt(tone_power / samples),
                          std::hypot(tone_re, tone_im) / samples);
  };

#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u
  /* The 2 Msps ADC would alias these two RF tones together at Nyquist.
     Both must have similar gain and preserve their offset sign. */
  const auto lower = tone_rms(-4800, DREAM_CH32_RF_CHANNEL_NARROW_9K,
                              1000000u);
  const auto upper = tone_rms(4800, DREAM_CH32_RF_CHANNEL_NARROW_9K,
                              1000000u);
  if (!expect(lower.second > 0.98 * lower.first &&
                  upper.second > 0.98 * upper.first,
              "centered 1 MHz sidebands did not retain their offset signs") ||
      !expect(lower.second > 3000.0 && upper.second > 3000.0 &&
                  std::abs(20.0 * std::log10(lower.second / upper.second)) < 0.5,
              "centered 1 MHz sideband gain is weak or asymmetric"))
    return 1;
#endif

  const double blocker_rms = tone_rms(
      38000u, DREAM_CH32_RF_CHANNEL_NARROW_9K, kStationHz).first;
  const double blocker_rejection_db =
      20.0 * std::log10(rms / blocker_rms);
  /* Reproduce the observed 656 kHz carrier against Pune's 778 kHz USB edge,
     using the same tune for wanted and blocker measurements. */
  const double pune_reference = tone_rms(
      3000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).second;
  const double low_blocker_rms = tone_rms(
      -122000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double low_blocker_rejection_db =
      20.0 * std::log10(pune_reference / low_blocker_rms);
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 8u && \
    !defined(DREAM_CH32_RF_PREFILTER_8X)
  /* Sampling every eighth ADC conversion folds a 531 kHz carrier onto the
     wanted 781 kHz carrier. This deliberately checks the limitation rather
     than pretending that the digital channel filter rejects this blocker. */
  const double wanted_rf_rms = tone_rms(
      3000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_rf_rms = tone_rms(
      -247000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_relative_db =
      20.0 * std::log10(folded_rf_rms / wanted_rf_rms);
  std::printf("rf-ddc-test: preselector-dependent 531 kHz fold %.1f dB\n",
              folded_relative_db);
  if (!expect(folded_relative_db > -3.0 && folded_relative_db < 3.0,
              "preselected profile alias behavior changed"))
    return 1;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 8u && \
    defined(DREAM_CH32_RF_PREFILTER_8X)
  const double wanted_rf_rms = tone_rms(
      3000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_rf_rms = tone_rms(
      -247000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_relative_db =
      20.0 * std::log10(folded_rf_rms / wanted_rf_rms);
  std::printf("rf-ddc-test: filtered 531 kHz fold %.1f dB\n",
              folded_relative_db);
  if (!expect(folded_relative_db < -55.0,
              "filtered 531 kHz image rejection changed"))
    return 1;
  /* The measured 521 kHz signal is wider than the old single-frequency
     notch. The low and high edges of the 500-550 kHz stopband must also
     remain below the wanted channel after stride-8 aliasing. */
  const double low_fold_rms = tone_rms(
      -256760, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double high_fold_rms = tone_rms(
      -241000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double low_fold_db =
      20.0 * std::log10(low_fold_rms / wanted_rf_rms);
  const double high_fold_db =
      20.0 * std::log10(high_fold_rms / wanted_rf_rms);
  std::printf("rf-ddc-test: filtered 521/537 kHz fold %.1f/%.1f dB\n",
              low_fold_db, high_fold_db);
  if (!expect(low_fold_db < -55.0 && high_fold_db < -55.0,
              "filtered alias-band rejection changed"))
    return 1;
  /* Every real-RF image that aliases to the wanted 781 kHz tone after 8:1
     sampling must be attenuated. Testing only 531 kHz missed a roughly
     8 dB folding-noise penalty from the remaining bands. */
  for (const int image_hz : {31000, 219000, 281000, 469000, 531000,
                             719000, 969000}) {
    const double image_rms = tone_rms(
        image_hz - 778000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
    const double image_db = 20.0 * std::log10(image_rms / wanted_rf_rms);
    std::printf("rf-ddc-test: %d Hz alias %.1f dB\n", image_hz, image_db);
    if (!expect(image_db < -25.0, "an unfiltered RF alias folds into the channel"))
      return 1;
  }
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u && \
    DREAM_CH32_RF_INPUT_STRIDE == 2u
  /* Decimation folds a 222 kHz carrier onto the 778 kHz channel. The
     three-tap high-pass must attenuate this image before sampling at 1 Msps. */
  const double wanted_rf_rms = tone_rms(
      3000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_rf_rms = tone_rms(
      -556000, DREAM_CH32_RF_CHANNEL_NARROW_9K, 778000u).first;
  const double folded_relative_db =
      20.0 * std::log10(folded_rf_rms / wanted_rf_rms);
  std::printf("rf-ddc-test: filtered 222 kHz fold %.1f dB\n",
              folded_relative_db);
  if (!expect(folded_relative_db < -16.0 && folded_relative_db > -21.0,
              "filtered 222 kHz image rejection changed"))
    return 1;
#endif
  const double pass_edge_rms = tone_rms(
      9000u, DREAM_CH32_RF_CHANNEL_NARROW_9K, kStationHz).first;
  const std::pair<double, double> adjacent_am = tone_rms(
      14000u, DREAM_CH32_RF_CHANNEL_NARROW_9K, kStationHz);
  const double adjacent_am_rms = adjacent_am.first;
  const double adjacent_tone = adjacent_am.second;
  const double adjacent_rejection_db =
      20.0 * std::log10(pass_edge_rms / adjacent_tone);
  const double adjacent_broadband_rejection_db =
      20.0 * std::log10(pass_edge_rms / adjacent_am_rms);

  const double wide_reference = tone_rms(
      3000u, DREAM_CH32_RF_CHANNEL_WIDE_12K_USB, kStationHz).second;
  const double wide_edge = tone_rms(
      12000u, DREAM_CH32_RF_CHANNEL_WIDE_12K_USB, kStationHz).second;
  const double wide_adjacent = tone_rms(
      14060u, DREAM_CH32_RF_CHANNEL_WIDE_12K_USB, kStationHz).second;
  const double wide_edge_relative_db =
      20.0 * std::log10(wide_edge / wide_reference);
  const double wide_adjacent_rejection_db =
      20.0 * std::log10(wide_edge / wide_adjacent);

  std::printf("rf-ddc-test: pass-edge %.2f, adjacent tone %.3f/RMS %.2f, "
              "rejection %.1f/%.1f dB; alias edge %.1f dB; low blocker %.1f dB; "
              "wide edge %.2f dB/adjacent %.1f dB\n",
              pass_edge_rms, adjacent_tone, adjacent_am_rms,
              adjacent_rejection_db, adjacent_broadband_rejection_db,
              blocker_rejection_db, low_blocker_rejection_db,
              wide_edge_relative_db, wide_adjacent_rejection_db);

#if defined(DREAM_CH32_RF_PREFILTER_8X)
  constexpr double kMinimumWideEdgeDb = -1.4;
#else
  constexpr double kMinimumWideEdgeDb = -0.75;
#endif
  if (!expect(rms > kMinimumRms && rms < kMaximumRms,
              "baseband gain is outside its fixed-point bound") ||
      !expect(rejection_db > 55.0,
              "mixer/CIC image rejection is below 55 dB") ||
      !expect(adjacent_rejection_db > 65.0,
              "14 kHz adjacent-channel rejection is below 65 dB") ||
      !expect(adjacent_broadband_rejection_db > 40.0,
              "14 kHz blocker-derived noise rejection is below 40 dB") ||
      /* The RF notch filter adds edge loss to the resampler/channel path;
         keep a separate bound for the filtered stride-8 profile. */
      !expect(wide_edge_relative_db > kMinimumWideEdgeDb,
              "complete wide path attenuates its 12 kHz edge excessively") ||
      !expect(wide_adjacent_rejection_db > 65.0,
              "wide profile does not reject the 792.06 kHz AM carrier") ||
      !expect(blocker_rejection_db > kMinimumFarBlockerRejectionDb,
              "38 kHz alias-edge rejection is below its bound") ||
      !expect(low_blocker_rejection_db > kMinimumFarBlockerRejectionDb,
              "122 kHz low-side blocker rejection is below its bound"))
    return 1;

  std::printf("rf-ddc-test: %zu pairs, hash=%016llx, rms %.1f, "
              "image %.1f dB, adjacent %.1f dB, alias edge %.1f dB, "
              "wide edge %.2f dB/adjacent %.1f dB\n",
              pairs, static_cast<unsigned long long>(iq_hash), rms,
              rejection_db, adjacent_rejection_db, blocker_rejection_db,
              wide_edge_relative_db, wide_adjacent_rejection_db);
  return 0;
}
