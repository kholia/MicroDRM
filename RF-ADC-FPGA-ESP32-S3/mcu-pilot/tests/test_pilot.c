#include "dream_pilot.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void make_mode_b_fixture(uint8_t *bytes, size_t symbols) {
  enum { USEFUL = 1024, GUARD = 256, SYMBOL = USEFUL + GUARD };
  uint32_t state = 1;
  for (size_t symbol = 0; symbol < symbols; ++symbol) {
    uint8_t *current = bytes + 2 * symbol * SYMBOL;
    for (size_t k = 0; k < USEFUL; ++k) {
      state = state * UINT32_C(1664525) + UINT32_C(1013904223);
      current[2 * (GUARD + k)] = (uint8_t)(int8_t)((state >> 24) / 2);
      state = state * UINT32_C(1664525) + UINT32_C(1013904223);
      current[2 * (GUARD + k) + 1] = (uint8_t)(int8_t)((state >> 24) / 2);
    }
    memcpy(current, current + 2 * USEFUL, 2 * GUARD);
  }
}

int main(void) {
  const uint8_t fixture[] = {1, 2, 0xff, 0xfe, 3, 4, 0xfd, 0xfc};
  dream_iq_report report;
  assert(dream_iq_analyze_cs8(fixture, sizeof(fixture), 4, &report) == 0);
  assert(report.complex_samples == 4);
  assert(report.duration_ms == 1000);
  assert(report.peak_abs == 4);
  assert(report.crc32 == 0x2d72addbu);
  assert(dream_iq_analyze_cs8(NULL, sizeof(fixture), 4, &report) == -1);
  assert(dream_iq_analyze_cs8(fixture, 7, 4, &report) == -1);

  enum { MODE_B_SYMBOLS = 20, MODE_B_SAMPLES = MODE_B_SYMBOLS * 1280 };
  uint8_t *mode_b = malloc(2 * MODE_B_SAMPLES);
  assert(mode_b != NULL);
  make_mode_b_fixture(mode_b, MODE_B_SYMBOLS);
  dream_drm_sync_report sync = {0};
  assert(dream_drm_cp_sync_cs8(mode_b, 2 * MODE_B_SAMPLES, 48000, &sync) ==
         0);
  assert(sync.mode == DREAM_DRM_MODE_B);
  assert(sync.guard_start == 0);
  assert(sync.fft_start == 256);
  assert(sync.prominence_q8 > 350);
  assert(dream_drm_cp_sync_cs8(mode_b, 2 * MODE_B_SAMPLES, 96000, &sync) ==
         -2);

  int16_t *mode_b_q15 = malloc(2 * MODE_B_SAMPLES * sizeof(*mode_b_q15));
  assert(mode_b_q15 != NULL);
  for (size_t i = 0; i < 2 * MODE_B_SAMPLES; ++i)
    mode_b_q15[i] = (int16_t)((int8_t)mode_b[i] * 256);
  memset(&sync, 0, sizeof(sync));
  assert(dream_drm_cp_sync_q15(mode_b_q15, MODE_B_SAMPLES, 48000, &sync) ==
         0);
  assert(sync.mode == DREAM_DRM_MODE_B);
  assert(sync.guard_start == 0);
  assert(sync.fft_start == 256);
  assert(sync.prominence_q8 > 350);
  free(mode_b_q15);
  free(mode_b);

  uint8_t *fft_input = calloc(2 * DREAM_DRM_MODE_A_FFT_SIZE, 1);
  dream_complex_i32 *fft_bins =
      malloc(sizeof(*fft_bins) * DREAM_DRM_MODE_A_FFT_SIZE);
  assert(fft_input != NULL && fft_bins != NULL);
  fft_input[0] = 1;
  assert(dream_drm_fft_1152_cs8(
             fft_input, 2 * DREAM_DRM_MODE_A_FFT_SIZE, 0, fft_bins,
             DREAM_DRM_MODE_A_FFT_SIZE) == 0);
  for (size_t bin = 0; bin < DREAM_DRM_MODE_A_FFT_SIZE; ++bin) {
    assert(fft_bins[bin].re == 1);
    assert(fft_bins[bin].im == 0);
  }
  memset(fft_input, 0, 2 * DREAM_DRM_MODE_A_FFT_SIZE);
  const int8_t tone[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
  for (size_t sample = 0; sample < DREAM_DRM_MODE_A_FFT_SIZE; ++sample) {
    fft_input[2 * sample] = (uint8_t)tone[sample % 4][0];
    fft_input[2 * sample + 1] = (uint8_t)tone[sample % 4][1];
  }
  assert(dream_drm_fft_1152_cs8(
             fft_input, 2 * DREAM_DRM_MODE_A_FFT_SIZE, 0, fft_bins,
             DREAM_DRM_MODE_A_FFT_SIZE) == 0);
  assert(fft_bins[288].re == DREAM_DRM_MODE_A_FFT_SIZE);
  assert(fft_bins[288].im == 0);
  free(fft_bins);
  free(fft_input);
  puts("pilot_core_test: PASS");
  return 0;
}
