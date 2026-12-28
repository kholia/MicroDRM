#include "dream_fixed.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TEST_INPUT_SAMPLES = 19200, TEST_OUTPUT_SAMPLES = 4800 };

static int16_t clip_s16(double value) {
  if (value > 32767.0)
    return 32767;
  if (value < -32768.0)
    return -32768;
  return (int16_t)lround(value);
}

static void make_tone(int16_t *samples, double frequency_hz, double amplitude) {
  const double step = 2.0 * 3.14159265358979323846 * frequency_hz /
                      DREAM_Q15_INPUT_RATE;
  for (size_t i = 0; i < TEST_INPUT_SAMPLES; ++i) {
    samples[2 * i] = clip_s16(amplitude * cos(step * i));
    samples[2 * i + 1] = clip_s16(amplitude * sin(step * i));
  }
}

static uint64_t energy_after_transient(const int16_t *samples) {
  uint64_t energy = 0;
  for (size_t i = 128; i < TEST_OUTPUT_SAMPLES; ++i) {
    const int32_t in_phase = samples[2 * i];
    const int32_t quadrature = samples[2 * i + 1];
    energy += (uint64_t)(in_phase * in_phase) +
              (uint64_t)(quadrature * quadrature);
  }
  return energy;
}

int main(void) {
  dream_q15_selftest_report selftest = {0};
  assert(dream_q15_frontend_selftest(&selftest) == 0);
  assert(selftest.input_complex_samples == 1920);
  assert(selftest.output_complex_samples == 480);
  assert(selftest.output_hash == UINT64_C(0x5cac27761938358a));
  assert(selftest.accelerated == 0);

  dream_q15_fft1152_report fft1152 = {0};
  assert(dream_q15_fft1152_selftest(&fft1152) == 0);
  assert(fft1152.peak_bin == 37);
  assert(dream_q15_fft576_selftest(&fft1152) == 0);
  assert(fft1152.peak_bin == 37);
  assert(fft1152.peak_abs > 11000);
  assert(fft1152.max_spur_abs < 64);
  assert(fft1152.accelerated == 0);

  /* SpyServer stage 2 supplies 48 ksample/s directly.  Verify that the
     mix-only path removes the +5 kHz offset without changing the rate. */
  enum { MIX_SAMPLES = 480 };
  int16_t mixer_input[MIX_SAMPLES * 2];
  int16_t mixer_output[MIX_SAMPLES * 2];
  for (size_t i = 0; i < MIX_SAMPLES; ++i) {
    const double angle = 2.0 * 3.14159265358979323846 * 5000.0 * i / 48000.0;
    mixer_input[2 * i] = clip_s16(12000.0 * cos(angle));
    mixer_input[2 * i + 1] = clip_s16(12000.0 * sin(angle));
  }
  dream_q15_mixer mixer;
  assert(dream_q15_mixer_init(&mixer, 48000, 5000, 0) == 0);
  assert(dream_q15_mixer_process(&mixer, mixer_input, MIX_SAMPLES,
                                 mixer_output, MIX_SAMPLES) == MIX_SAMPLES);
  dream_q15_report mixer_report = {0};
  dream_q15_mixer_get_report(&mixer, &mixer_report);
  assert(mixer_report.actual_offset_hz == 5000);
  assert(mixer_report.input_complex_samples == MIX_SAMPLES);
  assert(mixer_report.output_complex_samples == MIX_SAMPLES);
  for (size_t i = 0; i < MIX_SAMPLES; ++i) {
    assert(abs(mixer_output[2 * i] - 12000) <= 2);
    assert(abs(mixer_output[2 * i + 1]) <= 2);
  }

  /* The time-sync FIR must retain FirFiltDec's x[0], x[4], ... phase and be
     invariant to the receiver's changing input block boundaries. */
  static const float ts_coeff_r[5] = {0.5f, -0.125f, 0.0625f, 0.0f, 0.03125f};
  static const float ts_coeff_i[5] = {0.0f, 0.25f, -0.0625f, 0.03125f, 0.0f};
  int16_t ts_input[2 * 257] = {0};
  int32_t ts_target[2 * 65] = {0};
  int32_t ts_chunked[2 * 65] = {0};
  for (size_t i = 0; i < 257; ++i) {
    ts_input[2 * i] = (int16_t)((int32_t)((i * 7919u) % 24001u) - 12000);
    ts_input[2 * i + 1] =
        (int16_t)((int32_t)((i * 3571u) % 20001u) - 10000);
  }
  dream_q15_timesync_fir *ts_fir = malloc(sizeof(*ts_fir));
  assert(ts_fir != NULL);
  if (ts_fir == NULL)
    return 1;
  int ts_status =
      dream_q15_timesync_fir_init(ts_fir, ts_coeff_r, ts_coeff_i, 5);
  assert(ts_status == 0);
  if (ts_status != 0)
    return 1;
  int32_t ts_produced =
      dream_q15_timesync_fir_process(ts_fir, ts_input, 257, ts_target, 65);
  assert(ts_produced == 65);
  if (ts_produced != 65)
    return 1;
  dream_q15_timesync_fir_deinit(ts_fir);
  assert(ts_target[0] == ts_input[0] / 2);
  if (ts_target[0] != ts_input[0] / 2)
    return 1;
  size_t ts_in_pos = 0;
  size_t ts_out_pos = 0;
  static const size_t ts_chunks[] = {1, 2, 7, 16, 3, 31};
  ts_status = dream_q15_timesync_fir_init(ts_fir, ts_coeff_r, ts_coeff_i, 5);
  assert(ts_status == 0);
  if (ts_status != 0)
    return 1;
  for (size_t chunk = 0; ts_in_pos < 257; ++chunk) {
    size_t count = ts_chunks[chunk % (sizeof(ts_chunks) / sizeof(ts_chunks[0]))];
    if (count > 257 - ts_in_pos)
      count = 257 - ts_in_pos;
    const int32_t produced = dream_q15_timesync_fir_process(
        ts_fir, ts_input + 2 * ts_in_pos, count, ts_chunked + 2 * ts_out_pos,
        65 - ts_out_pos);
    assert(produced >= 0);
    ts_in_pos += count;
    ts_out_pos += (size_t)produced;
  }
  assert(ts_out_pos == 65);
  assert(memcmp(ts_target, ts_chunked, sizeof(ts_target)) == 0);
  if (ts_out_pos != 65 ||
      memcmp(ts_target, ts_chunked, sizeof(ts_target)) != 0)
    return 1;
  dream_q15_timesync_fir_deinit(ts_fir);
  free(ts_fir);

  int16_t *input = malloc(TEST_INPUT_SAMPLES * 2 * sizeof(*input));
  int16_t *target = malloc(TEST_OUTPUT_SAMPLES * 2 * sizeof(*target));
  int16_t *chunked = malloc(TEST_OUTPUT_SAMPLES * 2 * sizeof(*chunked));
  int16_t *rejected = malloc(TEST_OUTPUT_SAMPLES * 2 * sizeof(*rejected));
  assert(input != NULL && target != NULL && chunked != NULL && rejected != NULL);

  make_tone(input, 5000.0, 12000.0);
  dream_q15_frontend frontend;
  assert(dream_q15_frontend_init(&frontend, 4999, 0) == 0);
  dream_q15_report initial = {0};
  dream_q15_frontend_get_report(&frontend, &initial);
  assert(initial.actual_offset_hz == 5000);
  assert(dream_q15_frontend_process(&frontend, input, TEST_INPUT_SAMPLES,
                                    target, TEST_OUTPUT_SAMPLES) ==
         TEST_OUTPUT_SAMPLES);
  dream_q15_frontend_deinit(&frontend);

  assert(dream_q15_frontend_init(&frontend, 4999, 0) == 0);
  size_t input_position = 0;
  size_t output_position = 0;
  static const size_t chunks[] = {1, 7, 193, 1021, 4, 509, 33};
  size_t chunk_index = 0;
  while (input_position < TEST_INPUT_SAMPLES) {
    size_t count = chunks[chunk_index++ % (sizeof(chunks) / sizeof(chunks[0]))];
    if (count > TEST_INPUT_SAMPLES - input_position)
      count = TEST_INPUT_SAMPLES - input_position;
    const int32_t produced = dream_q15_frontend_process(
        &frontend, input + 2 * input_position, count,
        chunked + 2 * output_position, TEST_OUTPUT_SAMPLES - output_position);
    assert(produced >= 0);
    input_position += count;
    output_position += (size_t)produced;
  }
  assert(output_position == TEST_OUTPUT_SAMPLES);
  assert(memcmp(target, chunked, TEST_OUTPUT_SAMPLES * 2 * sizeof(*target)) == 0);
  dream_q15_frontend_deinit(&frontend);

  /* A tone that becomes 48 kHz after mixing would alias directly to DC
     without the anti-alias FIR. It must be strongly rejected. */
  make_tone(input, 53000.0, 12000.0);
  assert(dream_q15_frontend_init(&frontend, 5000, 0) == 0);
  assert(dream_q15_frontend_process(&frontend, input, TEST_INPUT_SAMPLES,
                                    rejected, TEST_OUTPUT_SAMPLES) ==
         TEST_OUTPUT_SAMPLES);
  dream_q15_frontend_deinit(&frontend);

  const uint64_t target_energy = energy_after_transient(target);
  const uint64_t rejected_energy = energy_after_transient(rejected);
  assert(target_energy > 1000000);
  assert(rejected_energy * UINT64_C(1000000) < target_energy);

  printf("fixed_frontend_test: PASS selftest_hash=%016llx "
         "fft1152_hash=%016llx peak=%u spur=%u rejection_ratio=%llu\n",
         (unsigned long long)selftest.output_hash,
         (unsigned long long)fft1152.output_hash, fft1152.peak_abs,
         fft1152.max_spur_abs,
         (unsigned long long)(target_energy / (rejected_energy + 1)));
  free(rejected);
  free(chunked);
  free(target);
  free(input);
  return 0;
}
