#include "dream_fixed.h"
#include "dream_pilot.h"

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t hash_sample(uint64_t hash, int16_t sample) {
  const uint16_t value = (uint16_t)sample;
  hash ^= value & UINT16_C(0xff);
  hash *= UINT64_C(1099511628211);
  hash ^= value >> 8;
  hash *= UINT64_C(1099511628211);
  return hash;
}

int main(int argc, char **argv) {
  if (argc < 3 || argc > 5) {
    fprintf(stderr,
            "usage: %s input.iq192 output.iq48 [offset_hz=4999] "
            "[gain_shift=4]\n",
            argv[0]);
    return 2;
  }
  const int offset_hz = argc >= 4 ? atoi(argv[3]) : 4999;
  const int gain_shift = argc >= 5 ? atoi(argv[4]) : 4;
  FILE *input_file = fopen(argv[1], "rb");
  FILE *output_file = fopen(argv[2], "wb");
  if (input_file == NULL || output_file == NULL) {
    fprintf(stderr, "open failed: %s\n", strerror(errno));
    if (input_file != NULL)
      fclose(input_file);
    if (output_file != NULL)
      fclose(output_file);
    return 1;
  }

  dream_q15_frontend *frontend = malloc(sizeof(*frontend));
  if (frontend == NULL ||
      dream_q15_frontend_init(frontend, offset_hz, (uint8_t)gain_shift) != 0) {
    fprintf(stderr, "front-end initialization failed\n");
    fclose(output_file);
    fclose(input_file);
    free(frontend);
    return 1;
  }

  int16_t input[4093 * 2];
  int16_t output[1024 * 2];
  uint64_t hash = UINT64_C(1469598103934665603);
  uint64_t output_samples = 0;
  int peak = 0;
  const clock_t started = clock();
  for (;;) {
    const size_t count = fread(input, 2 * sizeof(*input), 4093, input_file);
    if (count == 0)
      break;
    const int32_t produced = dream_q15_frontend_process(
        frontend, input, count, output, sizeof(output) / sizeof(output[0]) / 2);
    if (produced < 0 ||
        fwrite(output, 2 * sizeof(*output), (size_t)produced, output_file) !=
            (size_t)produced) {
      fprintf(stderr, "processing/write failed\n");
      dream_q15_frontend_deinit(frontend);
      free(frontend);
      fclose(output_file);
      fclose(input_file);
      return 1;
    }
    for (int32_t i = 0; i < produced * 2; ++i) {
      const int value = output[i];
      const int magnitude = value < 0 ? -value : value;
      if (magnitude > peak)
        peak = magnitude;
      hash = hash_sample(hash, output[i]);
    }
    output_samples += (uint32_t)produced;
  }
  const double elapsed = (double)(clock() - started) / CLOCKS_PER_SEC;
  dream_q15_report report;
  dream_q15_frontend_get_report(frontend, &report);
  dream_q15_frontend_deinit(frontend);
  free(frontend);
  fclose(output_file);
  fclose(input_file);
  printf("fixed 192->48 input=%" PRIu64 " output=%" PRIu64
         " offset=%d actual=%d shift=%u saturated=%u peak=%d "
         "hash=%016" PRIx64 " cpu_s=%.6f realtime_x=%.2f\n",
         report.input_complex_samples, output_samples, offset_hz,
         report.actual_offset_hz, report.output_shift, report.saturated_samples,
         peak, hash, elapsed,
         elapsed > 0.0 ? (report.input_complex_samples / 192000.0) / elapsed
                       : 0.0);

  if (output_samples >= 4u * 1280u) {
    const size_t sync_samples = output_samples < 4u * 48000u
                                    ? (size_t)output_samples
                                    : 4u * 48000u;
    FILE *sync_file = fopen(argv[2], "rb");
    int16_t *sync_iq = malloc(2 * sync_samples * sizeof(*sync_iq));
    dream_drm_sync_report sync = {0};
    if (sync_file != NULL && sync_iq != NULL &&
        fread(sync_iq, 2 * sizeof(*sync_iq), sync_samples, sync_file) ==
            sync_samples &&
        dream_drm_cp_sync_q15(sync_iq, sync_samples, 48000, &sync) == 0) {
      printf("q15_cp mode=%c guard_start=%u fft_start=%u useful=%u guard=%u "
             "prominence_q8=%u analyzed=%u\n",
             (char)('A' + sync.mode - DREAM_DRM_MODE_A), sync.guard_start,
             sync.fft_start, sync.useful_samples, sync.guard_samples,
             sync.prominence_q8, sync.analyzed_samples);
    } else {
      fprintf(stderr, "Q15 CP acquisition failed\n");
    }
    if (sync_file != NULL)
      fclose(sync_file);
    free(sync_iq);
  }
  return 0;
}
