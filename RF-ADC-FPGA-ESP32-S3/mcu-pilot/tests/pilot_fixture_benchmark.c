#include "dream_pilot.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint64_t monotonic_ns(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
    perror("clock_gettime");
    exit(2);
  }
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

int main(int argc, char **argv) {
  if (argc < 2 || argc > 3) {
    fprintf(stderr, "usage: %s fixture.cs8 [iterations]\n", argv[0]);
    return 2;
  }
  const unsigned iterations = argc == 3 ? (unsigned)strtoul(argv[2], NULL, 10) : 1;
  if (iterations == 0)
    return 2;

  FILE *stream = fopen(argv[1], "rb");
  if (stream == NULL) {
    perror(argv[1]);
    return 2;
  }
  if (fseek(stream, 0, SEEK_END) != 0)
    return 2;
  const long length = ftell(stream);
  if (length <= 0 || fseek(stream, 0, SEEK_SET) != 0)
    return 2;
  uint8_t *bytes = malloc((size_t)length);
  if (bytes == NULL || fread(bytes, 1, (size_t)length, stream) != (size_t)length)
    return 2;
  fclose(stream);

  dream_iq_report report = {0};
  const uint64_t started = monotonic_ns();
  for (unsigned i = 0; i < iterations; ++i) {
    if (dream_iq_analyze_cs8(bytes, (size_t)length, 48000, &report) != 0)
      return 1;
  }
  const uint64_t elapsed = monotonic_ns() - started;
  const double seconds = (double)elapsed / 1e9;
  const double fixture_seconds = (double)report.complex_samples / 48000.0;
  const double realtime = fixture_seconds * iterations / seconds;
  printf("iterations=%u bytes=%ld crc32=%08" PRIx32
         " fixture_s=%.3f elapsed_s=%.6f realtime_x=%.2f peak=%d rms_q8=%u "
         "dc=(%d,%d)\n",
         iterations, length, report.crc32, fixture_seconds, seconds, realtime,
         report.peak_abs, report.rms_q8, report.dc_i, report.dc_q);
  dream_drm_sync_report sync = {0};
  if (dream_drm_cp_sync_cs8(bytes, (size_t)length, 48000, &sync) != 0)
    return 1;
  printf("drm_mode=%c guard_start=%u fft_start=%u useful=%u guard=%u "
         "symbols=%u peak_q20=%u mean_q20=%u prominence_q8=%u\n",
         (char)('A' + sync.mode - DREAM_DRM_MODE_A), sync.guard_start,
         sync.fft_start, sync.useful_samples, sync.guard_samples,
         sync.symbols_observed, sync.peak_metric_q20, sync.mean_metric_q20,
         sync.prominence_q8);
  free(bytes);
  return 0;
}
