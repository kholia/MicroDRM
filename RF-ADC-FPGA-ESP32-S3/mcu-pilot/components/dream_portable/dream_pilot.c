#include "dream_pilot.h"

#include <limits.h>
#include <string.h>

enum {
  DRM_SYNC_STEP = 4,
  DRM_SYNC_MAX_PHASES = 320,
  DRM_SYNC_MAX_SAMPLES = 4 * 48000,
};

typedef struct {
  dream_drm_mode mode;
  uint16_t useful;
  uint16_t guard;
} drm_mode_shape;

static const drm_mode_shape drm_modes[] = {
    {DREAM_DRM_MODE_A, 1152, 128},
    {DREAM_DRM_MODE_B, 1024, 256},
    {DREAM_DRM_MODE_C, 704, 256},
    {DREAM_DRM_MODE_D, 448, 352},
};

typedef struct {
  uint16_t length;
  int32_t re;
  int32_t im;
} fft_twiddle_step;

/* round((cos(-2*pi/N), sin(-2*pi/N)) * (2^31-1)) */
static const fft_twiddle_step fft_steps[] = {
    {1152, 2147451706, -11712648}, {384, 2147196180, -35136551},
    {128, 2144896909, -105372028}, {64, 2137142926, -210490206},
    {32, 2106220351, -418953276},  {16, 1984016188, -821806413},
    {8, 1518500249, -1518500249},  {4, 0, -2147483647},
    {2, -2147483647, 0},
};

static uint32_t crc32_update(uint32_t crc, uint8_t byte) {
  crc ^= byte;
  for (unsigned bit = 0; bit < 8; ++bit)
    crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  return crc;
}

static uint32_t integer_sqrt_u64(uint64_t value) {
  uint64_t result = 0;
  uint64_t bit = (uint64_t)1 << 62;
  while (bit > value)
    bit >>= 2;
  while (bit != 0) {
    if (value >= result + bit) {
      value -= result + bit;
      result = (result >> 1) + bit;
    } else {
      result >>= 1;
    }
    bit >>= 2;
  }
  return (uint32_t)result;
}

int dream_iq_analyze_cs8(const uint8_t *bytes, size_t byte_count,
                         uint32_t sample_rate_hz, dream_iq_report *report) {
  if (bytes == NULL || report == NULL || sample_rate_hz == 0 ||
      byte_count < 2 || (byte_count & 1u) != 0)
    return -1;

  memset(report, 0, sizeof(*report));
  const size_t samples = byte_count / 2;
  if (samples > UINT32_MAX)
    return -2;

  int64_t sum_i = 0;
  int64_t sum_q = 0;
  uint64_t energy = 0;
  int peak = 0;
  uint32_t crc = UINT32_MAX;

  for (size_t i = 0; i < byte_count; i += 2) {
    const int32_t in_phase = (int8_t)bytes[i];
    const int32_t quadrature = (int8_t)bytes[i + 1];
    sum_i += in_phase;
    sum_q += quadrature;
    energy += (uint64_t)(in_phase * in_phase + quadrature * quadrature);
    const int abs_i = in_phase < 0 ? -in_phase : in_phase;
    const int abs_q = quadrature < 0 ? -quadrature : quadrature;
    if (abs_i > peak)
      peak = abs_i;
    if (abs_q > peak)
      peak = abs_q;
    crc = crc32_update(crc, bytes[i]);
    crc = crc32_update(crc, bytes[i + 1]);
  }

  report->crc32 = crc ^ UINT32_MAX;
  report->complex_samples = (uint32_t)samples;
  report->duration_ms = (uint32_t)(((uint64_t)samples * 1000u) / sample_rate_hz);
  report->dc_i = (int16_t)(sum_i / (int64_t)samples);
  report->dc_q = (int16_t)(sum_q / (int64_t)samples);
  report->peak_abs = (int16_t)peak;
  report->rms_q8 = integer_sqrt_u64((energy << 16) / samples);
  return peak == 0 ? -3 : 0;
}

static void cp_sample_product(const void *input, int input_q15, size_t first,
                              size_t second, int64_t *corr_re,
                              int64_t *corr_im, int64_t *energy_first,
                              int64_t *energy_second, int sign) {
  int32_t ai;
  int32_t aq;
  int32_t bi;
  int32_t bq;
  if (input_q15) {
    const int16_t *iq = input;
    ai = iq[2 * first];
    aq = iq[2 * first + 1];
    bi = iq[2 * second];
    bq = iq[2 * second + 1];
  } else {
    const uint8_t *bytes = input;
    ai = (int8_t)bytes[2 * first];
    aq = (int8_t)bytes[2 * first + 1];
    bi = (int8_t)bytes[2 * second];
    bq = (int8_t)bytes[2 * second + 1];
  }
  *corr_re += sign * ((int64_t)ai * bi + (int64_t)aq * bq);
  *corr_im += sign * ((int64_t)aq * bi - (int64_t)ai * bq);
  *energy_first += sign * ((int64_t)ai * ai + (int64_t)aq * aq);
  *energy_second += sign * ((int64_t)bi * bi + (int64_t)bq * bq);
}

static uint32_t normalized_cp_metric_q20(int64_t corr_re, int64_t corr_im,
                                         int64_t energy_first,
                                         int64_t energy_second,
                                         int input_q15) {
  if (energy_first <= 0 || energy_second <= 0)
    return 0;

  /* Preserve the established CS8 fingerprint; Q15 needs adaptive headroom. */
  if (!input_q15) {
    corr_re /= 256;
    corr_im /= 256;
    energy_first /= 256;
    energy_second /= 256;
  }
  uint64_t maximum = (uint64_t)energy_first;
  if ((uint64_t)energy_second > maximum)
    maximum = (uint64_t)energy_second;
  const uint64_t abs_re = corr_re < 0 ? (uint64_t)-corr_re : (uint64_t)corr_re;
  const uint64_t abs_im = corr_im < 0 ? (uint64_t)-corr_im : (uint64_t)corr_im;
  if (abs_re > maximum)
    maximum = abs_re;
  if (abs_im > maximum)
    maximum = abs_im;
  unsigned shift = 0;
  while (input_q15 && maximum > ((UINT64_C(1) << 21) - 1)) {
    maximum >>= 1;
    ++shift;
  }
  const int64_t divisor = INT64_C(1) << shift;
  const int64_t re = corr_re / divisor;
  const int64_t im = corr_im / divisor;
  const uint64_t first = (uint64_t)(energy_first >> shift);
  const uint64_t second = (uint64_t)(energy_second >> shift);
  const uint64_t denominator = first * second;
  if (denominator == 0)
    return 0;
  const uint64_t numerator = (uint64_t)(re * re + im * im);
  uint64_t metric = (numerator << 20) / denominator;
  if (metric > (UINT32_C(1) << 20))
    metric = UINT32_C(1) << 20;
  return (uint32_t)metric;
}

static int dream_drm_cp_sync_samples(const void *input, size_t available_samples,
                                     int input_q15, uint32_t sample_rate_hz,
                                     dream_drm_sync_report *report) {
  if (input == NULL || report == NULL)
    return -1;
  if (sample_rate_hz != 48000)
    return -2;

  if (available_samples < 4u * 1280u)
    return -3;
  const size_t samples = available_samples < DRM_SYNC_MAX_SAMPLES
                             ? available_samples
                             : DRM_SYNC_MAX_SAMPLES;
  dream_drm_sync_report best = {0};
  uint32_t best_prominence = 0;

  for (size_t mode_index = 0;
       mode_index < sizeof(drm_modes) / sizeof(drm_modes[0]); ++mode_index) {
    const drm_mode_shape shape = drm_modes[mode_index];
    const size_t symbol = (size_t)shape.useful + shape.guard;
    const size_t phase_count = symbol / DRM_SYNC_STEP;
    uint64_t phase_scores[DRM_SYNC_MAX_PHASES] = {0};
    uint32_t phase_observations[DRM_SYNC_MAX_PHASES] = {0};
    int64_t corr_re = 0;
    int64_t corr_im = 0;
    int64_t energy_first = 0;
    int64_t energy_second = 0;

    for (size_t k = 0; k < shape.guard; ++k)
      cp_sample_product(input, input_q15, k, k + shape.useful, &corr_re,
                        &corr_im, &energy_first, &energy_second, 1);

    const size_t last_start = samples - shape.useful - shape.guard;
    for (size_t start = 0; start <= last_start; start += DRM_SYNC_STEP) {
      const size_t phase = (start % symbol) / DRM_SYNC_STEP;
      phase_scores[phase] += normalized_cp_metric_q20(
          corr_re, corr_im, energy_first, energy_second, input_q15);
      phase_observations[phase]++;

      if (start + DRM_SYNC_STEP > last_start)
        break;
      for (size_t k = 0; k < DRM_SYNC_STEP; ++k) {
        cp_sample_product(input, input_q15, start + k,
                          start + k + shape.useful, &corr_re, &corr_im,
                          &energy_first, &energy_second, -1);
        cp_sample_product(input, input_q15, start + shape.guard + k,
                          start + shape.guard + k + shape.useful, &corr_re,
                          &corr_im, &energy_first, &energy_second, 1);
      }
    }

    uint64_t sum_average = 0;
    uint32_t peak_average = 0;
    size_t peak_phase = 0;
    for (size_t phase = 0; phase < phase_count; ++phase) {
      const uint32_t average = phase_observations[phase] == 0
                                   ? 0
                                   : (uint32_t)(phase_scores[phase] /
                                                phase_observations[phase]);
      sum_average += average;
      if (average > peak_average) {
        peak_average = average;
        peak_phase = phase;
      }
    }
    const uint32_t mean_average = (uint32_t)(sum_average / phase_count);
    const uint32_t prominence =
        mean_average == 0 ? 0 : (peak_average * UINT32_C(256)) / mean_average;
    if (prominence > best_prominence) {
      best_prominence = prominence;
      best.mode = shape.mode;
      best.analyzed_samples = (uint32_t)samples;
      best.symbols_observed = (uint32_t)(samples / symbol);
      best.peak_metric_q20 = peak_average;
      best.mean_metric_q20 = mean_average;
      best.useful_samples = shape.useful;
      best.guard_samples = shape.guard;
      best.symbol_samples = (uint16_t)symbol;
      best.guard_start = (uint16_t)(peak_phase * DRM_SYNC_STEP);
      best.fft_start = (uint16_t)((best.guard_start + shape.guard) % symbol);
      best.prominence_q8 =
          prominence > UINT16_MAX ? UINT16_MAX : (uint16_t)prominence;
    }
  }

  *report = best;
  return best.mode == DREAM_DRM_MODE_UNKNOWN ? -4 : 0;
}

int dream_drm_cp_sync_cs8(const uint8_t *bytes, size_t byte_count,
                          uint32_t sample_rate_hz,
                          dream_drm_sync_report *report) {
  if ((byte_count & 1u) != 0)
    return -1;
  return dream_drm_cp_sync_samples(bytes, byte_count / 2, 0, sample_rate_hz,
                                   report);
}

int dream_drm_cp_sync_q15(const int16_t *iq, size_t complex_samples,
                          uint32_t sample_rate_hz,
                          dream_drm_sync_report *report) {
  return dream_drm_cp_sync_samples(iq, complex_samples, 1, sample_rate_hz,
                                   report);
}

static int32_t round_q31(int64_t value) {
  if (value >= 0)
    return (int32_t)((value + (INT64_C(1) << 30)) / (INT64_C(1) << 31));
  return (int32_t)(-((-value + (INT64_C(1) << 30)) /
                     (INT64_C(1) << 31)));
}

static dream_complex_i32 multiply_q31(dream_complex_i32 value,
                                       dream_complex_i32 twiddle) {
  dream_complex_i32 result;
  result.re = round_q31((int64_t)value.re * twiddle.re -
                        (int64_t)value.im * twiddle.im);
  result.im = round_q31((int64_t)value.re * twiddle.im +
                        (int64_t)value.im * twiddle.re);
  return result;
}

static dream_complex_i32 twiddle_step(size_t length) {
  for (size_t i = 0; i < sizeof(fft_steps) / sizeof(fft_steps[0]); ++i) {
    if (fft_steps[i].length == length) {
      const dream_complex_i32 value = {fft_steps[i].re, fft_steps[i].im};
      return value;
    }
  }
  const dream_complex_i32 invalid = {0, 0};
  return invalid;
}

static void fft_cs8_recursive(dream_complex_i32 *output, const uint8_t *bytes,
                              size_t sample_offset, size_t stride,
                              size_t length) {
  if (length == 1) {
    output[0].re = (int8_t)bytes[2 * sample_offset];
    output[0].im = (int8_t)bytes[2 * sample_offset + 1];
    return;
  }

  const size_t radix = length % 3 == 0 ? 3 : 2;
  const size_t branch_length = length / radix;
  for (size_t branch = 0; branch < radix; ++branch)
    fft_cs8_recursive(output + branch * branch_length, bytes,
                      sample_offset + branch * stride, stride * radix,
                      branch_length);

  const dream_complex_i32 step = twiddle_step(length);
  dream_complex_i32 twiddle = {INT32_MAX, 0};
  const dream_complex_i32 omega3 = {-1073741824, -1859775393};
  const dream_complex_i32 omega3_squared = {-1073741824, 1859775393};
  for (size_t k = 0; k < branch_length; ++k) {
    const dream_complex_i32 a = output[k];
    const dream_complex_i32 b =
        multiply_q31(output[branch_length + k], twiddle);
    if (radix == 2) {
      output[k].re = a.re + b.re;
      output[k].im = a.im + b.im;
      output[branch_length + k].re = a.re - b.re;
      output[branch_length + k].im = a.im - b.im;
    } else {
      const dream_complex_i32 twiddle_squared =
          multiply_q31(twiddle, twiddle);
      const dream_complex_i32 c =
          multiply_q31(output[2 * branch_length + k], twiddle_squared);
      const dream_complex_i32 b_omega = multiply_q31(b, omega3);
      const dream_complex_i32 c_omega_squared =
          multiply_q31(c, omega3_squared);
      const dream_complex_i32 b_omega_squared =
          multiply_q31(b, omega3_squared);
      const dream_complex_i32 c_omega = multiply_q31(c, omega3);
      output[k].re = a.re + b.re + c.re;
      output[k].im = a.im + b.im + c.im;
      output[branch_length + k].re =
          a.re + b_omega.re + c_omega_squared.re;
      output[branch_length + k].im =
          a.im + b_omega.im + c_omega_squared.im;
      output[2 * branch_length + k].re =
          a.re + b_omega_squared.re + c_omega.re;
      output[2 * branch_length + k].im =
          a.im + b_omega_squared.im + c_omega.im;
    }
    twiddle = multiply_q31(twiddle, step);
  }
}

int dream_drm_fft_1152_cs8(const uint8_t *bytes, size_t byte_count,
                           size_t sample_offset, dream_complex_i32 *bins,
                           size_t bin_count) {
  if (bytes == NULL || bins == NULL || bin_count < DREAM_DRM_MODE_A_FFT_SIZE)
    return -1;
  const size_t samples = byte_count / 2;
  if ((byte_count & 1u) != 0 || sample_offset > samples ||
      samples - sample_offset < DREAM_DRM_MODE_A_FFT_SIZE)
    return -2;
  fft_cs8_recursive(bins, bytes, sample_offset, 1,
                    DREAM_DRM_MODE_A_FFT_SIZE);
  return 0;
}

static uint64_t hash_u32_le(uint64_t hash, uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    hash ^= (value >> shift) & UINT32_C(0xff);
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

int dream_drm_ofdm_mode_a_cs8(const uint8_t *bytes, size_t byte_count,
                              const dream_drm_sync_report *sync,
                              uint32_t max_symbols,
                              dream_complex_i32 *workspace,
                              size_t workspace_count,
                              dream_drm_ofdm_report *report) {
  if (bytes == NULL || sync == NULL || workspace == NULL || report == NULL ||
      workspace_count < DREAM_DRM_MODE_A_FFT_SIZE || max_symbols == 0)
    return -1;
  if (sync->mode != DREAM_DRM_MODE_A ||
      sync->useful_samples != DREAM_DRM_MODE_A_FFT_SIZE ||
      sync->symbol_samples != 1280)
    return -2;

  dream_drm_ofdm_report result = {
      .first_symbol_hash = UINT64_C(1469598103934665603),
      .all_symbols_hash = UINT64_C(1469598103934665603),
  };
  const size_t sample_count = byte_count / 2;
  for (uint32_t symbol = 0; symbol < max_symbols; ++symbol) {
    const size_t offset = (size_t)sync->fft_start +
                          (size_t)symbol * sync->symbol_samples;
    if (offset > sample_count ||
        sample_count - offset < DREAM_DRM_MODE_A_FFT_SIZE)
      break;
    const int rc = dream_drm_fft_1152_cs8(bytes, byte_count, offset, workspace,
                                          workspace_count);
    if (rc != 0)
      return rc;
    for (size_t bin = 0; bin < DREAM_DRM_MODE_A_FFT_SIZE; ++bin) {
      const uint64_t power = (uint64_t)((int64_t)workspace[bin].re *
                                            workspace[bin].re +
                                        (int64_t)workspace[bin].im *
                                            workspace[bin].im);
      result.all_symbols_hash =
          hash_u32_le(result.all_symbols_hash, (uint32_t)workspace[bin].re);
      result.all_symbols_hash =
          hash_u32_le(result.all_symbols_hash, (uint32_t)workspace[bin].im);
      if (symbol == 0) {
        result.first_symbol_hash = hash_u32_le(
            result.first_symbol_hash, (uint32_t)workspace[bin].re);
        result.first_symbol_hash = hash_u32_le(
            result.first_symbol_hash, (uint32_t)workspace[bin].im);
      }
      if (power > result.peak_power) {
        result.peak_power = power;
        result.peak_bin = (uint16_t)bin;
      }
    }
    result.symbols_transformed++;
  }
  *report = result;
  return result.symbols_transformed == 0 ? -3 : 0;
}
