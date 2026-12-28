#include "dream_fixed.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "dsps_fft2r.h"
#include "esp_chip_info.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#ifndef DREAM_FIXED_FORCE_ANSI
#define DREAM_FIXED_FORCE_ANSI 0
#endif

#ifndef DREAM_FIXED_P4_FFT_REV1_REPAIR
#define DREAM_FIXED_P4_FFT_REV1_REPAIR 0
#endif

#ifdef ESP_PLATFORM
static const char *DREAM_FIXED_TAG = "dream-fixed";
#endif

#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32P4)
#if defined(CONFIG_DSP_OPTIMIZED) && CONFIG_DSP_OPTIMIZED && \
    !DREAM_FIXED_FORCE_ANSI
/* ESP-DSP's ARP4 FIR and FFT assembly uses the P4 zero-overhead loop CSRs.
 * A rev-1.3 hardware-loop interruption has been observed to resume at the
 * upper halfword of a 32-bit PIE instruction (illegal-instruction panic).
 * Keep each short hardware-loop kernel non-preemptible. PIE kernels without
 * esp.lp.setup, such as our Viterbi ACS, retain normal context switching. */
static portMUX_TYPE p4_hwloop_lock = portMUX_INITIALIZER_UNLOCKED;

static __attribute__((noinline)) int32_t p4_fird_s16_guarded(
    fir_s16_t *fir, const int16_t *input, int16_t *output, int32_t len) {
  portENTER_CRITICAL(&p4_hwloop_lock);
  const int32_t status = dsps_fird_s16(fir, input, output, len);
  portEXIT_CRITICAL(&p4_hwloop_lock);
  return status;
}
#endif

static __attribute__((noinline)) esp_err_t p4_fft2r_sc16_guarded(
    int16_t *data, int n, int16_t *table) {
#if defined(CONFIG_DSP_OPTIMIZED) && CONFIG_DSP_OPTIMIZED && \
    !DREAM_FIXED_FORCE_ANSI
  portENTER_CRITICAL(&p4_hwloop_lock);
  const esp_err_t status = dsps_fft2r_sc16_arp4_(data, n, table);
  portEXIT_CRITICAL(&p4_hwloop_lock);
  return status;
#else
  return dsps_fft2r_sc16_arp4_(data, n, table);
#endif
}
#endif

/*
 * 64-tap, unity-DC-gain, Q15 low-pass for 192 -> 48 ksample/s decimation.
 * It is a Kaiser-windowed sinc (beta 8, 10 kHz midpoint). At 192 ksample/s
 * it is about -0.25 dB at 5 kHz, -41 dB at 16 kHz and <= -75 dB from 18 kHz.
 * A multiple of eight selects ESP-DSP's P4 PIE/SIMD assembly kernel.
 */
static int16_t fir_coefficients[DREAM_Q15_FIR_TAPS]
    __attribute__((aligned(16))) = {
        -1,  -1,  -1,  1,    4,    9,    18,   27,   37,   45,   45,
        35,  11,  -31, -90,  -162, -240, -312, -360, -368, -316, -188,
        25,  328, 712, 1160, 1647, 2137, 2592, 2975, 3251, 3395, 3395,
        3251, 2975, 2592, 2137, 1647, 1160, 712, 328, 25, -188, -316,
        -368, -360, -312, -240, -162, -90, -31, 11, 35, 45, 45, 37,
        27, 18, 9, 4, 1, -1, -1, -1};

/* sin(phase * 2*pi/192), first quadrant, Q15. */
static const int16_t sine_quarter_q15[49] = {
    0,     1072,  2143,  3212,  4277,  5338,  6393,  7441,  8481,  9512,
    10533, 11542, 12539, 13523, 14492, 15446, 16383, 17303, 18204, 19086,
    19947, 20787, 21605, 22399, 23170, 23915, 24636, 25329, 25996, 26635,
    27245, 27826, 28377, 28898, 29388, 29846, 30273, 30667, 31028, 31356,
    31650, 31911, 32137, 32329, 32487, 32609, 32697, 32749, 32767};

static int16_t sine_q15(uint16_t phase) {
  phase %= DREAM_Q15_MIX_PHASES;
  const uint16_t quadrant = phase / 48;
  const uint16_t position = phase % 48;
  switch (quadrant) {
    case 0:
      return sine_quarter_q15[position];
    case 1:
      return sine_quarter_q15[48 - position];
    case 2:
      return (int16_t)-sine_quarter_q15[position];
    default:
      return (int16_t)-sine_quarter_q15[48 - position];
  }
}

static int16_t saturate_q15(int32_t value, uint32_t *saturations) {
  if (value > INT16_MAX) {
    ++*saturations;
    return INT16_MAX;
  }
  if (value < INT16_MIN) {
    ++*saturations;
    return INT16_MIN;
  }
  return (int16_t)value;
}

static int16_t mix_component_q15(int32_t value, uint32_t *saturations) {
  /* Symmetric round-to-nearest for a Q15 complex multiplication. */
  value += value >= 0 ? (1 << 14) : -(1 << 14);
  return saturate_q15(value / (1 << 15), saturations);
}

static void mix_one(dream_q15_frontend *frontend, int16_t in_i, int16_t in_q,
                    int16_t *out_i, int16_t *out_q) {
  const int16_t sine = sine_q15(frontend->mix_phase);
  const int16_t cosine =
      sine_q15((uint16_t)(frontend->mix_phase + DREAM_Q15_MIX_PHASES / 4));
  const int32_t mixed_i = (int32_t)in_i * cosine + (int32_t)in_q * sine;
  const int32_t mixed_q = (int32_t)in_q * cosine - (int32_t)in_i * sine;
  *out_i = mix_component_q15(mixed_i, &frontend->report.saturated_samples);
  *out_q = mix_component_q15(mixed_q, &frontend->report.saturated_samples);

  int32_t next = (int32_t)frontend->mix_phase + frontend->mix_step;
  while (next < 0)
    next += DREAM_Q15_MIX_PHASES;
  while (next >= DREAM_Q15_MIX_PHASES)
    next -= DREAM_Q15_MIX_PHASES;
  frontend->mix_phase = (uint16_t)next;
}

#ifndef ESP_PLATFORM
static int16_t scalar_fir_one(dream_q15_frontend *frontend,
                              const int16_t *delay, uint16_t newest) {
  int64_t accumulator = 0;
  uint16_t position = newest;
  for (size_t tap = 0; tap < DREAM_Q15_FIR_TAPS; ++tap) {
    accumulator += (int32_t)fir_coefficients[tap] * delay[position];
    position = position == 0 ? DREAM_Q15_FIR_TAPS - 1 : position - 1;
  }
  const unsigned right_shift = 15u - frontend->output_shift;
  accumulator += (INT64_C(1) << right_shift) - 1;
  return saturate_q15((int32_t)(accumulator >> right_shift),
                      &frontend->report.saturated_samples);
}

static void scalar_decimate(dream_q15_frontend *frontend, const int16_t *input_i,
                            const int16_t *input_q, size_t output_count) {
  size_t input_position = 0;
  for (size_t output = 0; output < output_count; ++output) {
    for (unsigned sample = 0; sample < DREAM_Q15_DECIMATION; ++sample) {
      frontend->delay_i[frontend->delay_pos] = input_i[input_position];
      frontend->delay_q[frontend->delay_pos] = input_q[input_position];
      frontend->delay_pos =
          (uint16_t)((frontend->delay_pos + 1) % DREAM_Q15_FIR_TAPS);
      ++input_position;
    }
    const uint16_t newest = frontend->delay_pos == 0
                                ? DREAM_Q15_FIR_TAPS - 1
                                : frontend->delay_pos - 1;
    frontend->filtered_i[output] =
        scalar_fir_one(frontend, frontend->delay_i, newest);
    frontend->filtered_q[output] =
        scalar_fir_one(frontend, frontend->delay_q, newest);
  }
}
#endif

int dream_q15_frontend_init(dream_q15_frontend *frontend, int32_t offset_hz,
                            uint8_t output_shift) {
  if (frontend == NULL || output_shift > 4 || offset_hz < -96000 ||
      offset_hz > 96000)
    return -1;
  memset(frontend, 0, sizeof(*frontend));

  const int32_t rounded_step =
      offset_hz >= 0 ? (offset_hz + 500) / 1000 : (offset_hz - 500) / 1000;
  frontend->mix_step = (int16_t)rounded_step;
  frontend->output_shift = output_shift;
  frontend->report.requested_offset_hz = offset_hz;
  frontend->report.actual_offset_hz = rounded_step * 1000;
  frontend->report.output_shift = output_shift;

#ifdef ESP_PLATFORM
  int status = dsps_fird_init_s16(
      &frontend->fir_i, fir_coefficients, frontend->delay_i,
      DREAM_Q15_FIR_TAPS, DREAM_Q15_DECIMATION, 0, output_shift);
  if (status != ESP_OK)
    return -2;
  status = dsps_fird_init_s16(&frontend->fir_q, fir_coefficients,
                              frontend->delay_q, DREAM_Q15_FIR_TAPS,
                              DREAM_Q15_DECIMATION, 0, output_shift);
  if (status != ESP_OK) {
    dsps_fird_s16_aexx_free(&frontend->fir_i);
    return -2;
  }
#if defined(CONFIG_IDF_TARGET_ESP32P4) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED && !DREAM_FIXED_FORCE_ANSI
  frontend->accelerated = 1;
#endif
#endif

  frontend->report.accelerated = frontend->accelerated;
  frontend->initialized = 1;
  return 0;
}

void dream_q15_frontend_deinit(dream_q15_frontend *frontend) {
  if (frontend == NULL || !frontend->initialized)
    return;
#ifdef ESP_PLATFORM
  dsps_fird_s16_aexx_free(&frontend->fir_i);
  dsps_fird_s16_aexx_free(&frontend->fir_q);
#endif
  frontend->initialized = 0;
}

int32_t dream_q15_frontend_process(dream_q15_frontend *frontend,
                                   const int16_t *input_iq,
                                   size_t input_complex_samples,
                                   int16_t *output_iq,
                                   size_t output_capacity) {
  if (frontend == NULL || !frontend->initialized ||
      (input_complex_samples != 0 && (input_iq == NULL || output_iq == NULL)))
    return -1;
  const size_t required =
      (frontend->pending_count + input_complex_samples) / DREAM_Q15_DECIMATION;
  if (required > output_capacity || required > INT32_MAX)
    return -2;

  size_t input_position = 0;
  size_t output_position = 0;
  while (input_position < input_complex_samples) {
    size_t mixed_count = frontend->pending_count;
    for (size_t i = 0; i < frontend->pending_count; ++i) {
      frontend->mixed_i[i] = frontend->pending_i[i];
      frontend->mixed_q[i] = frontend->pending_q[i];
    }

    const size_t available = DREAM_Q15_BLOCK_INPUT - mixed_count;
    const size_t remaining = input_complex_samples - input_position;
    const size_t take = remaining < available ? remaining : available;
    for (size_t i = 0; i < take; ++i) {
      mix_one(frontend, input_iq[2 * (input_position + i)],
              input_iq[2 * (input_position + i) + 1],
              &frontend->mixed_i[mixed_count + i],
              &frontend->mixed_q[mixed_count + i]);
    }
    input_position += take;
    mixed_count += take;

    const size_t block_outputs = mixed_count / DREAM_Q15_DECIMATION;
    const size_t consumed = block_outputs * DREAM_Q15_DECIMATION;
    if (block_outputs != 0) {
#ifdef ESP_PLATFORM
#if DREAM_FIXED_FORCE_ANSI
      (void)dsps_fird_s16_ansi(&frontend->fir_i, frontend->mixed_i,
                               frontend->filtered_i,
                               (int32_t)block_outputs);
      (void)dsps_fird_s16_ansi(&frontend->fir_q, frontend->mixed_q,
                               frontend->filtered_q,
                               (int32_t)block_outputs);
#else
#if defined(CONFIG_IDF_TARGET_ESP32P4) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED
      (void)p4_fird_s16_guarded(&frontend->fir_i, frontend->mixed_i,
                                frontend->filtered_i,
                                (int32_t)block_outputs);
      (void)p4_fird_s16_guarded(&frontend->fir_q, frontend->mixed_q,
                                frontend->filtered_q,
                                (int32_t)block_outputs);
#else
      (void)dsps_fird_s16(&frontend->fir_i, frontend->mixed_i,
                          frontend->filtered_i, (int32_t)block_outputs);
      (void)dsps_fird_s16(&frontend->fir_q, frontend->mixed_q,
                          frontend->filtered_q, (int32_t)block_outputs);
#endif
#endif
#else
      scalar_decimate(frontend, frontend->mixed_i, frontend->mixed_q,
                      block_outputs);
#endif
      for (size_t i = 0; i < block_outputs; ++i) {
        output_iq[2 * (output_position + i)] = frontend->filtered_i[i];
        output_iq[2 * (output_position + i) + 1] = frontend->filtered_q[i];
      }
      output_position += block_outputs;
    }

    frontend->pending_count = (uint8_t)(mixed_count - consumed);
    for (size_t i = 0; i < frontend->pending_count; ++i) {
      frontend->pending_i[i] = frontend->mixed_i[consumed + i];
      frontend->pending_q[i] = frontend->mixed_q[consumed + i];
    }
  }

  frontend->report.input_complex_samples += input_complex_samples;
  frontend->report.output_complex_samples += output_position;
  return (int32_t)output_position;
}

void dream_q15_frontend_get_report(const dream_q15_frontend *frontend,
                                    dream_q15_report *report) {
  if (frontend != NULL && report != NULL)
    *report = frontend->report;
}

int dream_q15_mixer_init(dream_q15_mixer *mixer, uint32_t input_rate,
                         int32_t offset_hz, uint8_t output_shift) {
  if (mixer == NULL || input_rate == 0 || output_shift > 4 ||
      offset_hz < -(int32_t)(input_rate / 2) ||
      offset_hz > (int32_t)(input_rate / 2))
    return -1;
  memset(mixer, 0, sizeof(*mixer));
  const int64_t numerator = (int64_t)offset_hz * DREAM_Q15_MIX_PHASES;
  const int64_t half_rate = input_rate / 2;
  const int32_t step = (int32_t)(numerator >= 0
                                     ? (numerator + half_rate) / input_rate
                                     : (numerator - half_rate) / input_rate);
  mixer->mix_step = (int16_t)step;
  mixer->output_shift = output_shift;
  mixer->report.requested_offset_hz = offset_hz;
  mixer->report.actual_offset_hz =
      (int32_t)(((int64_t)step * input_rate) / DREAM_Q15_MIX_PHASES);
  mixer->report.output_shift = output_shift;
  mixer->initialized = 1;
  return 0;
}

int32_t dream_q15_mixer_process(dream_q15_mixer *mixer,
                                const int16_t *input_iq,
                                size_t input_complex_samples,
                                int16_t *output_iq, size_t output_capacity) {
  if (mixer == NULL || !mixer->initialized ||
      (input_complex_samples != 0 && (input_iq == NULL || output_iq == NULL)))
    return -1;
  if (input_complex_samples > output_capacity ||
      input_complex_samples > INT32_MAX)
    return -2;

  for (size_t i = 0; i < input_complex_samples; ++i) {
    const int16_t sine = sine_q15(mixer->mix_phase);
    const int16_t cosine = sine_q15(
        (uint16_t)(mixer->mix_phase + DREAM_Q15_MIX_PHASES / 4));
    const int32_t product_i =
        (int32_t)input_iq[2 * i] * cosine +
        (int32_t)input_iq[2 * i + 1] * sine;
    const int32_t product_q =
        (int32_t)input_iq[2 * i + 1] * cosine -
        (int32_t)input_iq[2 * i] * sine;
    const int16_t mixed_i = mix_component_q15(
        product_i, &mixer->report.saturated_samples);
    const int16_t mixed_q = mix_component_q15(
        product_q, &mixer->report.saturated_samples);
    const int32_t gain = 1 << mixer->output_shift;
    output_iq[2 * i] = saturate_q15((int32_t)mixed_i * gain,
                                    &mixer->report.saturated_samples);
    output_iq[2 * i + 1] =
        saturate_q15((int32_t)mixed_q * gain,
                     &mixer->report.saturated_samples);
    int32_t next = (int32_t)mixer->mix_phase + mixer->mix_step;
    while (next < 0)
      next += DREAM_Q15_MIX_PHASES;
    while (next >= DREAM_Q15_MIX_PHASES)
      next -= DREAM_Q15_MIX_PHASES;
    mixer->mix_phase = (uint16_t)next;
  }
  mixer->report.input_complex_samples += input_complex_samples;
  mixer->report.output_complex_samples += input_complex_samples;
  return (int32_t)input_complex_samples;
}

void dream_q15_mixer_get_report(const dream_q15_mixer *mixer,
                                dream_q15_report *report) {
  if (mixer != NULL && report != NULL)
    *report = mixer->report;
}

static uint64_t hash_sample(uint64_t hash, int16_t sample) {
  const uint16_t value = (uint16_t)sample;
  hash ^= value & UINT16_C(0xff);
  hash *= UINT64_C(1099511628211);
  hash ^= value >> 8;
  hash *= UINT64_C(1099511628211);
  return hash;
}

static int32_t rounded_divide_i64(int64_t value, int64_t denominator) {
  const int64_t half = denominator / 2;
  if (value >= 0)
    return (int32_t)((value + half) / denominator);
  return (int32_t)-((-value + half) / denominator);
}

static int32_t q31_from_angle(double angle, int imaginary) {
  const double unit = imaginary ? sin(angle) : cos(angle);
  return (int32_t)llround(unit * 2147483647.0);
}

static void multiply_q15_q31(int32_t ar, int32_t ai, int32_t br, int32_t bi,
                             int32_t *out_r, int32_t *out_i) {
  *out_r = rounded_divide_i64((int64_t)ar * br - (int64_t)ai * bi,
                             INT64_C(2147483648));
  *out_i = rounded_divide_i64((int64_t)ar * bi + (int64_t)ai * br,
                             INT64_C(2147483648));
}

static void multiply_q31(int32_t ar, int32_t ai, int32_t br, int32_t bi,
                         int32_t *out_r, int32_t *out_i) {
  *out_r = rounded_divide_i64((int64_t)ar * br - (int64_t)ai * bi,
                             INT64_C(2147483648));
  *out_i = rounded_divide_i64((int64_t)ar * bi + (int64_t)ai * br,
                             INT64_C(2147483648));
}

static int16_t clamp_q15_no_report(int32_t value) {
  if (value > INT16_MAX)
    return INT16_MAX;
  if (value < INT16_MIN)
    return INT16_MIN;
  return (int16_t)value;
}

static int16_t quantize_q15_coefficient(float value) {
  const long quantized = lroundf(value * 32768.0f);
  if (quantized > INT16_MAX)
    return INT16_MAX;
  if (quantized < INT16_MIN)
    return INT16_MIN;
  return (int16_t)quantized;
}

#ifndef ESP_PLATFORM
static int16_t timesync_scalar_lane(const int16_t *coefficients,
                                    const int16_t *delay, uint16_t newest,
                                    uint8_t taps) {
  int64_t accumulator = INT16_MAX;
  uint16_t position = newest;
  for (uint8_t tap = 0; tap < taps; ++tap) {
    accumulator += (int32_t)coefficients[tap] * delay[position];
    position = position == 0 ? (uint16_t)(taps - 1) : position - 1;
  }
  /* Match ESP-DSP's Q15 FIR, including its deliberately non-saturating
     narrowing. The time-sync kernel combines the two lanes in Q31. */
  return (int16_t)(accumulator >> 15);
}

static void timesync_scalar_decimate(dream_q15_timesync_fir *fir,
                                     const int16_t *input_i,
                                     const int16_t *input_q,
                                     size_t output_count) {
  size_t input_position = 0;
  for (size_t output = 0; output < output_count; ++output) {
    for (unsigned sample = 0; sample < DREAM_Q15_TIMESYNC_DECIMATION;
         ++sample) {
      fir->delay_rr[fir->delay_pos] = input_i[input_position];
      fir->delay_qi[fir->delay_pos] = input_q[input_position];
      fir->delay_iq[fir->delay_pos] = input_q[input_position];
      fir->delay_ri[fir->delay_pos] = input_i[input_position];
      fir->delay_pos =
          (uint16_t)((fir->delay_pos + 1) % fir->taps);
      ++input_position;
    }
    const uint16_t newest =
        fir->delay_pos == 0 ? (uint16_t)(fir->taps - 1) : fir->delay_pos - 1;
    fir->output_rr[output] = timesync_scalar_lane(
        fir->coefficients_r, fir->delay_rr, newest, fir->taps);
    fir->output_qi[output] = timesync_scalar_lane(
        fir->coefficients_i, fir->delay_qi, newest, fir->taps);
    fir->output_iq[output] = timesync_scalar_lane(
        fir->coefficients_r, fir->delay_iq, newest, fir->taps);
    fir->output_ri[output] = timesync_scalar_lane(
        fir->coefficients_i, fir->delay_ri, newest, fir->taps);
  }
}
#endif

int dream_q15_timesync_fir_init(dream_q15_timesync_fir *fir,
                                const float *coefficients_r,
                                const float *coefficients_i, size_t taps) {
  if (fir == NULL || coefficients_r == NULL || coefficients_i == NULL ||
      taps < 2 || taps > DREAM_Q15_TIMESYNC_MAX_TAPS)
    return -1;

  memset(fir, 0, sizeof(*fir));
  const size_t padded_taps = (taps + 7u) & ~7u;
  if (padded_taps > DREAM_Q15_TIMESYNC_MAX_TAPS)
    return -1;
  fir->taps = (uint8_t)padded_taps;
  for (size_t tap = 0; tap < taps; ++tap) {
    fir->coefficients_r[tap] = quantize_q15_coefficient(coefficients_r[tap]);
    fir->coefficients_i[tap] = quantize_q15_coefficient(coefficients_i[tap]);
  }

  /* FirFiltDec emits x[0], x[4], ... . ESP-DSP consumes four samples before
     its first output, so three virtual zero samples preserve that phase. */
  fir->pending_count = DREAM_Q15_TIMESYNC_DECIMATION - 1;

#ifdef ESP_PLATFORM
  int status = dsps_fird_init_s16(
      &fir->fir_rr, fir->coefficients_r, fir->delay_rr, fir->taps,
      DREAM_Q15_TIMESYNC_DECIMATION, 0, 0);
  if (status != ESP_OK)
    return -2;
  status = dsps_fird_init_s16(&fir->fir_qi, fir->coefficients_i,
                              fir->delay_qi, fir->taps,
                              DREAM_Q15_TIMESYNC_DECIMATION, 0, 0);
  if (status != ESP_OK)
    goto fail_qi;
  status = dsps_fird_init_s16(&fir->fir_iq, fir->coefficients_r,
                              fir->delay_iq, fir->taps,
                              DREAM_Q15_TIMESYNC_DECIMATION, 0, 0);
  if (status != ESP_OK)
    goto fail_iq;
  status = dsps_fird_init_s16(&fir->fir_ri, fir->coefficients_i,
                              fir->delay_ri, fir->taps,
                              DREAM_Q15_TIMESYNC_DECIMATION, 0, 0);
  if (status != ESP_OK)
    goto fail_ri;
#if defined(CONFIG_IDF_TARGET_ESP32P4) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED && !DREAM_FIXED_FORCE_ANSI
  fir->accelerated = 1;
#endif
#endif

  fir->initialized = 1;
  return 0;

#ifdef ESP_PLATFORM
fail_ri:
  dsps_fird_s16_aexx_free(&fir->fir_iq);
fail_iq:
  dsps_fird_s16_aexx_free(&fir->fir_qi);
fail_qi:
  dsps_fird_s16_aexx_free(&fir->fir_rr);
  return -2;
#endif
}

void dream_q15_timesync_fir_deinit(dream_q15_timesync_fir *fir) {
  if (fir == NULL || !fir->initialized)
    return;
#ifdef ESP_PLATFORM
  dsps_fird_s16_aexx_free(&fir->fir_rr);
  dsps_fird_s16_aexx_free(&fir->fir_qi);
  dsps_fird_s16_aexx_free(&fir->fir_iq);
  dsps_fird_s16_aexx_free(&fir->fir_ri);
#endif
  fir->initialized = 0;
}

int32_t dream_q15_timesync_fir_process(dream_q15_timesync_fir *fir,
                                       const int16_t *input_iq,
                                       size_t input_complex_samples,
                                       int32_t *output_iq,
                                       size_t output_capacity) {
  if (fir == NULL || !fir->initialized ||
      (input_complex_samples != 0 && (input_iq == NULL || output_iq == NULL)))
    return -1;
  const size_t required =
      (fir->pending_count + input_complex_samples) /
      DREAM_Q15_TIMESYNC_DECIMATION;
  if (required > output_capacity || required > INT32_MAX)
    return -2;

  size_t input_position = 0;
  size_t output_position = 0;
  while (input_position < input_complex_samples) {
    size_t buffered = fir->pending_count;
    const size_t available = DREAM_Q15_TIMESYNC_BLOCK - buffered;
    const size_t remaining = input_complex_samples - input_position;
    const size_t take = remaining < available ? remaining : available;
    for (size_t i = 0; i < take; ++i) {
      fir->input_i[buffered + i] = input_iq[2 * (input_position + i)];
      fir->input_q[buffered + i] = input_iq[2 * (input_position + i) + 1];
    }
    input_position += take;
    buffered += take;

    const size_t block_outputs =
        buffered / DREAM_Q15_TIMESYNC_DECIMATION;
    const size_t consumed =
        block_outputs * DREAM_Q15_TIMESYNC_DECIMATION;
    if (block_outputs != 0) {
#ifdef ESP_PLATFORM
#if DREAM_FIXED_FORCE_ANSI
      (void)dsps_fird_s16_ansi(&fir->fir_rr, fir->input_i, fir->output_rr,
                               (int32_t)block_outputs);
      (void)dsps_fird_s16_ansi(&fir->fir_qi, fir->input_q, fir->output_qi,
                               (int32_t)block_outputs);
      (void)dsps_fird_s16_ansi(&fir->fir_iq, fir->input_q, fir->output_iq,
                               (int32_t)block_outputs);
      (void)dsps_fird_s16_ansi(&fir->fir_ri, fir->input_i, fir->output_ri,
                               (int32_t)block_outputs);
#else
#if defined(CONFIG_IDF_TARGET_ESP32P4) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED
      (void)p4_fird_s16_guarded(&fir->fir_rr, fir->input_i, fir->output_rr,
                                (int32_t)block_outputs);
      (void)p4_fird_s16_guarded(&fir->fir_qi, fir->input_q, fir->output_qi,
                                (int32_t)block_outputs);
      (void)p4_fird_s16_guarded(&fir->fir_iq, fir->input_q, fir->output_iq,
                                (int32_t)block_outputs);
      (void)p4_fird_s16_guarded(&fir->fir_ri, fir->input_i, fir->output_ri,
                                (int32_t)block_outputs);
#else
      (void)dsps_fird_s16(&fir->fir_rr, fir->input_i, fir->output_rr,
                          (int32_t)block_outputs);
      (void)dsps_fird_s16(&fir->fir_qi, fir->input_q, fir->output_qi,
                          (int32_t)block_outputs);
      (void)dsps_fird_s16(&fir->fir_iq, fir->input_q, fir->output_iq,
                          (int32_t)block_outputs);
      (void)dsps_fird_s16(&fir->fir_ri, fir->input_i, fir->output_ri,
                          (int32_t)block_outputs);
#endif
#endif
#else
      timesync_scalar_decimate(fir, fir->input_i, fir->input_q,
                               block_outputs);
#endif
      for (size_t i = 0; i < block_outputs; ++i) {
        output_iq[2 * (output_position + i)] =
            (int32_t)fir->output_rr[i] - fir->output_qi[i];
        output_iq[2 * (output_position + i) + 1] =
            (int32_t)fir->output_iq[i] + fir->output_ri[i];
      }
      output_position += block_outputs;
    }

    fir->pending_count = (uint8_t)(buffered - consumed);
    for (size_t i = 0; i < fir->pending_count; ++i) {
      fir->input_i[i] = fir->input_i[consumed + i];
      fir->input_q[i] = fir->input_q[consumed + i];
    }
  }
  return (int32_t)output_position;
}

const char *dream_q15_fft_kernel_name(uint8_t kernel) {
  switch ((dream_q15_fft_kernel)kernel) {
    case DREAM_Q15_FFT_KERNEL_SCALAR:
      return "scalar-q15";
    case DREAM_Q15_FFT_KERNEL_ANSI:
      return "esp-dsp-ansi";
    case DREAM_Q15_FFT_KERNEL_ARP4:
      return "esp-dsp-arp4";
    case DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR:
      return "esp-dsp-arp4-rev1-tail-repair";
    case DREAM_Q15_FFT_KERNEL_AES3:
      return "esp-dsp-aes3";
    default:
      return "none";
  }
}

#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32P4)
typedef union {
  struct {
    int16_t real;
    int16_t imag;
  };
  uint32_t packed;
} dream_complex_q15;

static int16_t fft_butterfly_lane(int16_t a, int16_t wr, int16_t mr,
                                  int16_t wi, int16_t mi, int signs) {
  int32_t value = (int32_t)a * 0x7fff;
  const int32_t product_1 = (int32_t)wr * mr;
  const int32_t product_2 = (int32_t)wi * mi;
  switch (signs) {
    case 0:
      value -= product_1 + product_2;
      break;
    case 1:
      value -= product_1 - product_2;
      break;
    case 2:
      value += product_1 + product_2;
      break;
    default:
      value += product_1 - product_2;
      break;
  }
  value += 0x7fff;
  return (int16_t)(value >> 16);
}

/*
 * ESP-DSP 1.8.2 on the physical P4 rev 1.3 leaves the second half of the
 * final eight-complex vector group untransformed.  Keep Espressif's bounded
 * loop and recompute exactly those final four radix-2 butterflies.  noinline
 * also gives the post-link verifier an unambiguous repair symbol to check.
 */
static __attribute__((noinline)) void fft_radix2_repair_rev1_final_vector(
    int16_t *data, unsigned n, const int16_t *twiddles) {
  dream_complex_q15 *samples = (dream_complex_q15 *)data;
  const dream_complex_q15 *table = (const dream_complex_q15 *)twiddles;
  const int first_twiddle = (int)n / 2 - 4;
  for (int j = first_twiddle; j < (int)n / 2; ++j) {
    const int ia = 2 * j;
    const int m = ia + 1;
    const dream_complex_q15 a = samples[ia];
    const dream_complex_q15 other = samples[m];
    const dream_complex_q15 w = table[j];
    dream_complex_q15 low;
    dream_complex_q15 high;
    low.real = fft_butterfly_lane(a.real, w.real, other.real, w.imag,
                                  other.imag, 0);
    low.imag = fft_butterfly_lane(a.imag, w.real, other.imag, w.imag,
                                  other.real, 1);
    high.real = fft_butterfly_lane(a.real, w.real, other.real, w.imag,
                                   other.imag, 2);
    high.imag = fft_butterfly_lane(a.imag, w.real, other.imag, w.imag,
                                   other.real, 3);
    samples[m] = low;
    samples[ia] = high;
  }
}
#endif

#if defined(ESP_PLATFORM) &&                                      \
    (defined(CONFIG_IDF_TARGET_ESP32P4) ||                       \
     defined(CONFIG_IDF_TARGET_ESP32S3))
static unsigned fft_radix2_peak_bin(const int16_t *data, unsigned n) {
  unsigned peak = 0;
  uint64_t peak_power = 0;
  for (unsigned bin = 0; bin < n; ++bin) {
    const int64_t real = data[2 * bin];
    const int64_t imag = data[2 * bin + 1];
    const uint64_t power = (uint64_t)(real * real + imag * imag);
    if (power > peak_power) {
      peak_power = power;
      peak = bin;
    }
  }
  return peak;
}

static uint32_t fft128_prng_next(uint32_t *state) {
  uint32_t x = *state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *state = x;
  return x;
}

static void fft_radix2_make_qualification_vector(int16_t *data, unsigned n,
                                                 unsigned kind) {
  memset(data, 0, 2 * n * sizeof(*data));
  if (kind == 0) {
    data[0] = 16384;
    data[1] = -8192;
    return;
  }
  uint32_t state = UINT32_C(0x6d2b79f5) ^ n;
  for (unsigned i = 0; i < 2 * n; ++i)
    data[i] = (int16_t)((int32_t)(fft128_prng_next(&state) & 0x3fffu) -
                        8192);
}

static int fft_radix2_qualify_kernel(const int16_t *twiddles, unsigned n,
                                    dream_q15_fft_kernel kernel,
                                    int repair_tail,
                                    uint16_t *maximum_error) {
  int16_t reference[2 * DREAM_Q15_FFT_RADIX2]
      __attribute__((aligned(64)));
  int16_t candidate[2 * DREAM_Q15_FFT_RADIX2]
      __attribute__((aligned(64)));
  uint16_t worst_error = 0;

  for (unsigned kind = 0; kind < 2; ++kind) {
    fft_radix2_make_qualification_vector(reference, n, kind);
    memcpy(candidate, reference, sizeof(candidate));
    if (dsps_fft2r_sc16_ansi_(reference, n,
                              (int16_t *)twiddles) != ESP_OK)
      return -1;
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    if (kernel == DREAM_Q15_FFT_KERNEL_ARP4 ||
        kernel == DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR) {
      if (p4_fft2r_sc16_guarded(candidate, n,
                                (int16_t *)twiddles) != ESP_OK)
        return -1;
    } else
#endif
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    if (kernel == DREAM_Q15_FFT_KERNEL_AES3) {
      if (dsps_fft2r_sc16_aes3_(candidate, n,
                                (int16_t *)twiddles) != ESP_OK)
        return -1;
    } else
#endif
    {
      return -1;
    }
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    if (repair_tail)
      fft_radix2_repair_rev1_final_vector(candidate, n, twiddles);
#else
    (void)repair_tail;
#endif
    if (dsps_bit_rev_sc16_ansi(reference, n) != ESP_OK ||
        dsps_bit_rev_sc16_ansi(candidate, n) != ESP_OK)
      return -1;

    for (unsigned i = 0; i < 2 * n; ++i) {
      const int difference =
          abs((int)reference[i] - (int)candidate[i]);
      if (difference > worst_error)
        worst_error = (uint16_t)difference;
    }
    if (fft_radix2_peak_bin(reference, n) !=
        fft_radix2_peak_bin(candidate, n)) {
      *maximum_error = worst_error;
      return -2;
    }
  }
  *maximum_error = worst_error;
  unsigned tolerance = 1;
  for (unsigned size = n; size > 1; size >>= 1)
    ++tolerance;
  return worst_error <= tolerance ? 0 : -3;
}
#endif

#ifndef ESP_PLATFORM
static unsigned reverse_bits(unsigned value, unsigned bits) {
  unsigned reversed = 0;
  for (unsigned bit = 0; bit < bits; ++bit) {
    reversed = (reversed << 1) | (value & 1u);
    value >>= 1;
  }
  return reversed;
}

static void scalar_fft_radix2(dream_q15_fft1152 *fft, int16_t *data) {
  unsigned bits = 0;
  for (unsigned size = fft->radix2_size; size > 1; size >>= 1)
    ++bits;
  for (unsigned i = 0; i < fft->radix2_size; ++i) {
    const unsigned reversed = reverse_bits(i, bits);
    if (reversed > i) {
      const int16_t real = data[2 * i];
      const int16_t imag = data[2 * i + 1];
      data[2 * i] = data[2 * reversed];
      data[2 * i + 1] = data[2 * reversed + 1];
      data[2 * reversed] = real;
      data[2 * reversed + 1] = imag;
    }
  }

  for (unsigned length = 2; length <= fft->radix2_size; length <<= 1) {
    const unsigned half = length / 2;
    const unsigned twiddle_stride = fft->radix2_size / length;
    for (unsigned start = 0; start < fft->radix2_size;
         start += length) {
      for (unsigned j = 0; j < half; ++j) {
        const unsigned upper = start + j;
        const unsigned lower = upper + half;
        int32_t vr;
        int32_t vi;
        multiply_q15_q31(data[2 * lower], data[2 * lower + 1],
                         fft->fft_twiddle[j * twiddle_stride][0],
                         fft->fft_twiddle[j * twiddle_stride][1], &vr, &vi);
        const int32_t ur = data[2 * upper];
        const int32_t ui = data[2 * upper + 1];
        data[2 * upper] =
            clamp_q15_no_report(rounded_divide_i64(ur + vr, 2));
        data[2 * upper + 1] =
            clamp_q15_no_report(rounded_divide_i64(ui + vi, 2));
        data[2 * lower] =
            clamp_q15_no_report(rounded_divide_i64(ur - vr, 2));
        data[2 * lower + 1] =
            clamp_q15_no_report(rounded_divide_i64(ui - vi, 2));
      }
    }
  }
}
#endif

static int dream_q15_fft_mode_a_init(dream_q15_fft1152 *fft,
                                     unsigned fft_size) {
  if (fft == NULL)
    return -1;
  if (fft_size != DREAM_Q15_MODE_A_FFT &&
      fft_size != DREAM_Q15_MODE_A_FFT_24K)
    return -1;
  memset(fft, 0, sizeof(*fft));
  fft->fft_size = (uint16_t)fft_size;
  fft->radix2_size = (uint16_t)(fft_size / DREAM_Q15_FFT_BRANCHES);
  const double two_pi = 6.283185307179586476925286766559;
  for (unsigned k = 0; k < fft->radix2_size / 2; ++k) {
    const double angle = -two_pi * k / fft->radix2_size;
    fft->fft_twiddle[k][0] = q31_from_angle(angle, 0);
    fft->fft_twiddle[k][1] = q31_from_angle(angle, 1);
  }
  for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
    const double cross_angle = -two_pi * branch / fft->fft_size;
    fft->cross_step[branch][0] = q31_from_angle(cross_angle, 0);
    fft->cross_step[branch][1] = q31_from_angle(cross_angle, 1);
    for (unsigned outer = 0; outer < DREAM_Q15_FFT_BRANCHES; ++outer) {
      const double angle =
          -two_pi * branch * outer / DREAM_Q15_FFT_BRANCHES;
      fft->root9[branch][outer][0] = q31_from_angle(angle, 0);
      fft->root9[branch][outer][1] = q31_from_angle(angle, 1);
    }
  }

#ifdef ESP_PLATFORM
  if (dsps_fft2r_init_sc16(fft->fft_table, fft->radix2_size) != ESP_OK)
    return -2;
#if defined(CONFIG_IDF_TARGET_ESP32P4) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED && !DREAM_FIXED_FORCE_ANSI
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  fft->chip_revision = (uint16_t)chip.revision;

  uint16_t stock_error = 0;
  if (fft_radix2_qualify_kernel(fft->fft_table, fft->radix2_size,
                               DREAM_Q15_FFT_KERNEL_ARP4, 0,
                               &stock_error) == 0) {
    fft->kernel = DREAM_Q15_FFT_KERNEL_ARP4;
    fft->kernel_selftest_max_error = stock_error;
    fft->accelerated = 1;
  }
#if DREAM_FIXED_P4_FFT_REV1_REPAIR
  else if (chip.revision == 103) {
    uint16_t repaired_error = 0;
    if (fft_radix2_qualify_kernel(
            fft->fft_table, fft->radix2_size,
            DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR, 1,
            &repaired_error) == 0) {
      fft->kernel = DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR;
      fft->kernel_selftest_max_error = repaired_error;
      fft->accelerated = 1;
    }
  }
#endif
  if (!fft->accelerated) {
    ESP_LOGW(DREAM_FIXED_TAG,
             "Q15 FFT%u ARP4 qualification failed chip-rev=%u stock-max-error=%u; fixed OFDM disabled, Dream will use float FFT",
             (unsigned)fft->radix2_size,
             (unsigned)chip.revision, (unsigned)stock_error);
    dsps_fft2r_deinit_sc16();
    return -3;
  }
  ESP_LOGI(DREAM_FIXED_TAG,
           "Q15 FFT%u kernel=%s chip-rev=%u selftest-max-error=%u table-align=%u branch-align=%u",
           (unsigned)fft->radix2_size,
           dream_q15_fft_kernel_name(fft->kernel),
           (unsigned)fft->chip_revision,
           (unsigned)fft->kernel_selftest_max_error,
           (unsigned)((uintptr_t)fft->fft_table & 63u),
           (unsigned)((uintptr_t)fft->branches[0] & 63u));
#elif defined(CONFIG_IDF_TARGET_ESP32S3) && defined(CONFIG_DSP_OPTIMIZED) && \
    CONFIG_DSP_OPTIMIZED && !DREAM_FIXED_FORCE_ANSI
  uint16_t aes3_error = 0;
  if (fft_radix2_qualify_kernel(fft->fft_table, fft->radix2_size,
                               DREAM_Q15_FFT_KERNEL_AES3, 0,
                               &aes3_error) != 0) {
    ESP_LOGW(DREAM_FIXED_TAG,
             "Q15 FFT%u AES3 qualification failed max-error=%u; fixed OFDM disabled, Dream will use float FFT",
             (unsigned)fft->radix2_size, (unsigned)aes3_error);
    dsps_fft2r_deinit_sc16();
    return -3;
  }
  fft->kernel = DREAM_Q15_FFT_KERNEL_AES3;
  fft->kernel_selftest_max_error = aes3_error;
  fft->accelerated = 1;
  ESP_LOGI(DREAM_FIXED_TAG,
           "Q15 FFT%u kernel=%s selftest-max-error=%u table-align=%u branch-align=%u",
           (unsigned)fft->radix2_size,
           dream_q15_fft_kernel_name(fft->kernel),
           (unsigned)fft->kernel_selftest_max_error,
           (unsigned)((uintptr_t)fft->fft_table & 63u),
           (unsigned)((uintptr_t)fft->branches[0] & 63u));
#else
  fft->kernel = DREAM_Q15_FFT_KERNEL_ANSI;
#endif
#else
  fft->kernel = DREAM_Q15_FFT_KERNEL_SCALAR;
#endif
  fft->initialized = 1;
  return 0;
}

int dream_q15_fft1152_init(dream_q15_fft1152 *fft) {
  return dream_q15_fft_mode_a_init(fft, DREAM_Q15_MODE_A_FFT);
}

int dream_q15_fft576_init(dream_q15_fft1152 *fft) {
  return dream_q15_fft_mode_a_init(fft, DREAM_Q15_MODE_A_FFT_24K);
}

void dream_q15_fft1152_deinit(dream_q15_fft1152 *fft) {
  if (fft == NULL || !fft->initialized)
    return;
#ifdef ESP_PLATFORM
  dsps_fft2r_deinit_sc16();
#endif
  fft->initialized = 0;
}

static int fft_radix2_execute(dream_q15_fft1152 *fft, int16_t *data) {
#ifdef ESP_PLATFORM
  esp_err_t fft_status;
  switch ((dream_q15_fft_kernel)fft->kernel) {
    case DREAM_Q15_FFT_KERNEL_ARP4:
#if defined(CONFIG_IDF_TARGET_ESP32P4)
      fft_status = p4_fft2r_sc16_guarded(data, fft->radix2_size,
                                        fft->fft_table);
#else
      return -1;
#endif
      break;
    case DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR:
#if defined(CONFIG_IDF_TARGET_ESP32P4)
      fft_status = p4_fft2r_sc16_guarded(data, fft->radix2_size,
                                        fft->fft_table);
      if (fft_status == ESP_OK)
        fft_radix2_repair_rev1_final_vector(data, fft->radix2_size,
                                            fft->fft_table);
#else
      return -1;
#endif
      break;
    case DREAM_Q15_FFT_KERNEL_ANSI:
      fft_status = dsps_fft2r_sc16_ansi_(data, fft->radix2_size,
                                         fft->fft_table);
      break;
    case DREAM_Q15_FFT_KERNEL_AES3:
#if defined(CONFIG_IDF_TARGET_ESP32S3)
      fft_status = dsps_fft2r_sc16_aes3_(data, fft->radix2_size,
                                         fft->fft_table);
#else
      return -1;
#endif
      break;
    default:
      return -1;
  }
  if (fft_status != ESP_OK ||
      dsps_bit_rev_sc16_ansi(data, fft->radix2_size) != ESP_OK)
    return -2;
#else
  scalar_fft_radix2(fft, data);
#endif
  return 0;
}

int dream_q15_fft1152_process(dream_q15_fft1152 *fft, int16_t *iq) {
  if (fft == NULL || !fft->initialized || iq == NULL)
    return -1;

  for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
    for (unsigned sample = 0; sample < fft->radix2_size; ++sample) {
      const unsigned source = branch + DREAM_Q15_FFT_BRANCHES * sample;
      fft->branches[branch][2 * sample] = iq[2 * source];
      fft->branches[branch][2 * sample + 1] = iq[2 * source + 1];
    }
    if (fft_radix2_execute(fft, fft->branches[branch]) != 0)
      return -2;
  }

  int32_t cross_phase[DREAM_Q15_FFT_BRANCHES][2];
  for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
    cross_phase[branch][0] = INT32_MAX;
    cross_phase[branch][1] = 0;
  }
  for (unsigned inner_bin = 0; inner_bin < fft->radix2_size;
       ++inner_bin) {
    int32_t crossed[DREAM_Q15_FFT_BRANCHES][2];
    for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
      multiply_q15_q31(fft->branches[branch][2 * inner_bin],
                       fft->branches[branch][2 * inner_bin + 1],
                       cross_phase[branch][0], cross_phase[branch][1],
                       &crossed[branch][0], &crossed[branch][1]);
    }
    for (unsigned outer_bin = 0; outer_bin < DREAM_Q15_FFT_BRANCHES;
         ++outer_bin) {
      int32_t sum_r = 0;
      int32_t sum_i = 0;
      for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
        int32_t value_r;
        int32_t value_i;
        multiply_q15_q31(crossed[branch][0], crossed[branch][1],
                         fft->root9[branch][outer_bin][0],
                         fft->root9[branch][outer_bin][1], &value_r, &value_i);
        sum_r += value_r;
        sum_i += value_i;
      }
      const unsigned output_bin =
          inner_bin + fft->radix2_size * outer_bin;
      iq[2 * output_bin] = clamp_q15_no_report(
          rounded_divide_i64(sum_r, DREAM_Q15_FFT_BRANCHES));
      iq[2 * output_bin + 1] = clamp_q15_no_report(
          rounded_divide_i64(sum_i, DREAM_Q15_FFT_BRANCHES));
    }
    for (unsigned branch = 0; branch < DREAM_Q15_FFT_BRANCHES; ++branch) {
      int32_t next_r;
      int32_t next_i;
      multiply_q31(cross_phase[branch][0], cross_phase[branch][1],
                   fft->cross_step[branch][0], fft->cross_step[branch][1],
                   &next_r, &next_i);
      cross_phase[branch][0] = next_r;
      cross_phase[branch][1] = next_i;
    }
  }
  return 0;
}

static int dream_q15_fft_mode_a_selftest(dream_q15_fft1152_report *report,
                                         unsigned fft_size) {
  if (report == NULL)
    return -1;
  memset(report, 0, sizeof(*report));
  dream_q15_fft1152 fft;
  if (dream_q15_fft_mode_a_init(&fft, fft_size) != 0)
    return -2;
  int16_t iq[2 * DREAM_Q15_MODE_A_FFT] __attribute__((aligned(16)));
  const double two_pi = 6.283185307179586476925286766559;
  const unsigned expected_bin = 37;
  for (unsigned sample = 0; sample < fft_size; ++sample) {
    const double angle = two_pi * expected_bin * sample /
                         fft_size;
    iq[2 * sample] = (int16_t)lround(12000.0 * cos(angle));
    iq[2 * sample + 1] = (int16_t)lround(12000.0 * sin(angle));
  }
  const int status = dream_q15_fft1152_process(&fft, iq);
  if (status != 0) {
    dream_q15_fft1152_deinit(&fft);
    return -3;
  }
  uint64_t hash = UINT64_C(1469598103934665603);
  uint16_t peak = 0;
  uint16_t spur = 0;
  uint16_t peak_bin = 0;
  for (unsigned bin = 0; bin < fft_size; ++bin) {
    const int real = iq[2 * bin];
    const int imag = iq[2 * bin + 1];
    const uint16_t magnitude = (uint16_t)(
        (real < 0 ? -real : real) + (imag < 0 ? -imag : imag));
    if (magnitude > peak) {
      peak = magnitude;
      peak_bin = (uint16_t)bin;
    }
    if (bin != expected_bin && magnitude > spur)
      spur = magnitude;
    hash = hash_sample(hash, iq[2 * bin]);
    hash = hash_sample(hash, iq[2 * bin + 1]);
  }
  report->output_hash = hash;
  report->peak_bin = peak_bin;
  report->peak_abs = peak;
  report->max_spur_abs = spur;
  report->kernel = fft.kernel;
  report->kernel_selftest_max_error = fft.kernel_selftest_max_error;
  report->accelerated = fft.accelerated;
  dream_q15_fft1152_deinit(&fft);
  return peak_bin == expected_bin && peak > 11000 && spur < 64 ? 0 : -4;
}

int dream_q15_fft1152_selftest(dream_q15_fft1152_report *report) {
  return dream_q15_fft_mode_a_selftest(report, DREAM_Q15_MODE_A_FFT);
}

int dream_q15_fft576_selftest(dream_q15_fft1152_report *report) {
  return dream_q15_fft_mode_a_selftest(report, DREAM_Q15_MODE_A_FFT_24K);
}

int dream_q15_frontend_selftest(dream_q15_selftest_report *report) {
  if (report == NULL)
    return -1;
  memset(report, 0, sizeof(*report));
  dream_q15_frontend frontend;
  if (dream_q15_frontend_init(&frontend, 5000, 0) != 0)
    return -2;

  uint32_t random = 1;
  uint64_t hash = UINT64_C(1469598103934665603);
  uint32_t generated = 0;
  while (generated < 1920) {
    int16_t input[193 * 2];
    int16_t output[49 * 2];
    const uint32_t remaining = 1920 - generated;
    const uint32_t count = remaining < 193 ? remaining : 193;
    for (uint32_t i = 0; i < count * 2; ++i) {
      random = random * UINT32_C(1664525) + UINT32_C(1013904223);
      input[i] = (int16_t)((int32_t)((random >> 17) & 0x7fff) - 16384);
    }
    const int32_t produced = dream_q15_frontend_process(
        &frontend, input, count, output, sizeof(output) / sizeof(output[0]) / 2);
    if (produced < 0) {
      dream_q15_frontend_deinit(&frontend);
      return -3;
    }
    for (int32_t i = 0; i < produced * 2; ++i)
      hash = hash_sample(hash, output[i]);
    generated += count;
  }

  dream_q15_report frontend_report;
  dream_q15_frontend_get_report(&frontend, &frontend_report);
  report->output_hash = hash;
  report->input_complex_samples =
      (uint32_t)frontend_report.input_complex_samples;
  report->output_complex_samples =
      (uint32_t)frontend_report.output_complex_samples;
  report->saturated_samples = frontend_report.saturated_samples;
  report->accelerated = frontend_report.accelerated;
  dream_q15_frontend_deinit(&frontend);
  return report->output_complex_samples == 480 ? 0 : -4;
}

int dream_q15_fft128_selftest(dream_q15_fft128_report *report) {
  if (report == NULL)
    return -1;
  memset(report, 0, sizeof(*report));
#ifndef ESP_PLATFORM
  return -2;
#else
  dream_q15_fft1152 fft;
  if (dream_q15_fft1152_init(&fft) != 0)
    return -3;
  int16_t data[2 * 128] __attribute__((aligned(16)));
  uint32_t random = 1;
  for (size_t i = 0; i < 2 * 128; ++i) {
    random = random * UINT32_C(1664525) + UINT32_C(1013904223);
    data[i] = (int16_t)((int16_t)(random >> 16) / 4);
  }

  if (fft_radix2_execute(&fft, data) != 0) {
    dream_q15_fft1152_deinit(&fft);
    return -4;
  }

  uint64_t hash = UINT64_C(1469598103934665603);
  int peak = 0;
  for (size_t i = 0; i < 2 * 128; ++i) {
    const int value = data[i];
    const int magnitude = value < 0 ? -value : value;
    if (magnitude > peak)
      peak = magnitude;
    hash = hash_sample(hash, data[i]);
  }
  report->output_hash = hash;
  report->peak_abs = (uint16_t)peak;
  report->accelerated = fft.accelerated;
  dream_q15_fft1152_deinit(&fft);
  return 0;
#endif
}
