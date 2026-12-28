#define _POSIX_C_SOURCE 200809L

#include "xheaac_decoder.h"

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { CONFIG_BYTES = 24 };

static void *aligned_allocate(size_t bytes, size_t alignment,
                              uint32_t memory_type, void *opaque) {
  (void)memory_type;
  (void)opaque;
  void *ptr = NULL;
  if (alignment < sizeof(void *))
    alignment = sizeof(void *);
  return posix_memalign(&ptr, alignment, bytes) == 0 ? ptr : NULL;
}

static void aligned_release(void *ptr, void *opaque) {
  (void)opaque;
  free(ptr);
}

static double monotonic_seconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static double process_cpu_seconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now);
  return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static void sleep_seconds(double seconds) {
  if (seconds <= 0.0)
    return;
  struct timespec delay = {
      .tv_sec = (time_t)seconds,
      .tv_nsec = (long)((seconds - (double)(time_t)seconds) * 1000000000.0)};
  while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
  }
}

static int fail(const char *message) {
  fprintf(stderr, "xheaac_stream_benchmark: %s\n", message);
  return 1;
}

int main(int argc, char **argv) {
  if (argc < 3 || argc > 5) {
    fprintf(stderr,
            "usage: %s decoder_input.raw access_unit_sizes.txt "
            "[cpu_percent] [max_audio_seconds]\n",
            argv[0]);
    return 2;
  }
  const double cpu_fraction = argc >= 4 ? strtod(argv[3], NULL) / 100.0 : 1.0;
  const double max_audio_seconds = argc >= 5 ? strtod(argv[4], NULL) : 0.0;
  if (cpu_fraction <= 0.0 || cpu_fraction > 1.0 || max_audio_seconds < 0.0)
    return fail("invalid CPU percentage or audio duration");

  FILE *raw = fopen(argv[1], "rb");
  FILE *sizes = fopen(argv[2], "r");
  if (raw == NULL || sizes == NULL)
    return fail(strerror(errno));

  uint8_t config[CONFIG_BYTES];
  if (fread(config, 1, sizeof(config), raw) != sizeof(config))
    return fail("could not read the AudioSpecificConfig");

  const xhe_allocator allocator = {
      .alloc = aligned_allocate, .release = aligned_release, .opaque = NULL};
  xhe_decoder decoder = {0};
  xhe_memory_report memory = {0};
  xhe_status status = xhe_decoder_create(&decoder, &allocator, &memory);
  if (status != XHE_OK)
    return fail("decoder allocation failed");
  status = xhe_decoder_configure(&decoder, config, sizeof(config));
  if (status != XHE_OK)
    return fail("decoder configuration failed");

  uint8_t *access_unit = malloc(decoder.input_capacity);
  if (access_unit == NULL)
    return fail("access-unit allocation failed");

  uint64_t frames = 0;
  uint64_t compressed_bytes = 0;
  uint64_t pcm_samples = 0;
  uint64_t pcm_hash = UINT64_C(1469598103934665603);
  uint32_t final_rate = 0;
  uint32_t final_channels = 0;
  const double started = monotonic_seconds();
  const double cpu_started = process_cpu_seconds();
  size_t access_unit_bytes = 0;
  while (fscanf(sizes, "%zu", &access_unit_bytes) == 1) {
    if (access_unit_bytes > decoder.input_capacity)
      return fail("access unit exceeds decoder input capacity");
    if (fread(access_unit, 1, access_unit_bytes, raw) != access_unit_bytes)
      return fail("raw stream ended before the size table");

    const int16_t *pcm = NULL;
    size_t samples = 0;
    uint32_t rate = 0;
    uint32_t channels = 0;
    status = xhe_decoder_decode(&decoder, access_unit, access_unit_bytes, &pcm,
                                &samples, &rate, &channels);
    if (status != XHE_OK)
      return fail("access-unit decode failed");
    (void)pcm;
    const uint8_t *pcm_bytes = (const uint8_t *)pcm;
    for (size_t i = 0; i < samples * sizeof(*pcm); ++i) {
      pcm_hash ^= pcm_bytes[i];
      pcm_hash *= UINT64_C(1099511628211);
    }
    ++frames;
    compressed_bytes += access_unit_bytes;
    pcm_samples += samples;
    final_rate = rate;
    final_channels = channels;

    const double audio_so_far =
        rate != 0 && channels != 0
            ? (double)pcm_samples / (double)rate / (double)channels
            : 0.0;
    const int duration_reached =
        max_audio_seconds > 0.0 && audio_so_far >= max_audio_seconds;
    if ((frames % 64) == 0 || duration_reached) {
      const double cpu_used = process_cpu_seconds() - cpu_started;
      const double target_wall = cpu_used / cpu_fraction;
      sleep_seconds(target_wall - (monotonic_seconds() - started));
    }
    if (duration_reached)
      break;
  }
  const double elapsed = monotonic_seconds() - started;
  const double cpu_elapsed = process_cpu_seconds() - cpu_started;

  const double audio_seconds =
      final_rate != 0 && final_channels != 0
          ? (double)pcm_samples / (double)final_rate / (double)final_channels
          : 0.0;
  printf("frames=%" PRIu64 " compressed_bytes=%" PRIu64
         " pcm_samples=%" PRIu64 " pcm_hash=%016" PRIx64
         " rate=%u channels=%u audio_s=%.3f "
         "elapsed_s=%.6f cpu_s=%.6f cpu_limit_pct=%.3f realtime_x=%.2f "
         "memory_bytes=%u\n",
         frames, compressed_bytes, pcm_samples, pcm_hash, final_rate, final_channels,
         audio_seconds, elapsed, cpu_elapsed, cpu_fraction * 100.0,
         elapsed > 0.0 ? audio_seconds / elapsed : 0.0,
         memory.total_bytes);

  free(access_unit);
  xhe_decoder_destroy(&decoder);
  fclose(sizes);
  fclose(raw);
  return frames == 0 || audio_seconds == 0.0 ? 1 : 0;
}
