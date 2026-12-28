#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "dream_esp32.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "pcm5102_output.h"

extern const uint8_t iq_start[] asm("_binary_spyserver_778k_48k_cs8_start");
extern const uint8_t iq_end[] asm("_binary_spyserver_778k_48k_cs8_end");

static const char *TAG = "dream-pcm5102";

enum {
  PCM_CAPTURE_SECONDS = 16,
  PCM_CAPTURE_CAPACITY_SAMPLES = 48000 * 2 * PCM_CAPTURE_SECONDS,
};

typedef struct {
  int16_t *samples;
  size_t sample_count;
  size_t capacity_samples;
} pcm_capture;

static int capture_pcm(const int16_t *samples, size_t sample_count,
                       uint32_t sample_rate, uint32_t channels,
                       void *context) {
  pcm_capture *capture = context;
  if (capture == NULL || samples == NULL || sample_rate != 48000 ||
      channels != 2 || sample_count >
          capture->capacity_samples - capture->sample_count) {
    ESP_LOGE(TAG,
             "PCM capture overflow/format error: buffered=%u incoming=%u "
             "capacity=%u rate=%u channels=%u",
             capture == NULL ? 0 : (unsigned)capture->sample_count,
             (unsigned)sample_count,
             capture == NULL ? 0 : (unsigned)capture->capacity_samples,
             (unsigned)sample_rate, (unsigned)channels);
    return -1;
  }
  memcpy(capture->samples + capture->sample_count, samples,
         sample_count * sizeof(*samples));
  capture->sample_count += sample_count;
  return 0;
}

static int play_i2s_test_tone(pcm5102_output *audio) {
  enum {
    TONE_SECONDS = 3,
    TONE_FRAMES = 48000 * TONE_SECONDS,
    TONE_SAMPLES = TONE_FRAMES * 2,
    TONE_PERIOD_FRAMES = 48,
    TONE_AMPLITUDE = 16000,
  };
  int16_t *samples = heap_caps_malloc(
      TONE_SAMPLES * sizeof(*samples), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (samples == NULL) {
    ESP_LOGE(TAG, "could not allocate %u-byte I2S tone buffer",
             (unsigned)(TONE_SAMPLES * sizeof(*samples)));
    return -1;
  }
  for (unsigned frame = 0; frame < TONE_FRAMES; ++frame) {
    const unsigned phase = frame % TONE_PERIOD_FRAMES;
    const int32_t value = phase < TONE_PERIOD_FRAMES / 2
        ? -TONE_AMPLITUDE +
              (int32_t)phase * (4 * TONE_AMPLITUDE / TONE_PERIOD_FRAMES)
        : TONE_AMPLITUDE -
              (int32_t)(phase - TONE_PERIOD_FRAMES / 2) *
                  (4 * TONE_AMPLITUDE / TONE_PERIOD_FRAMES);
    samples[2 * frame] = (int16_t)value;
    samples[2 * frame + 1] = (int16_t)value;
  }

  ESP_LOGI(TAG, "playing 1 kHz stereo I2S test tone for %d seconds; peak=%d",
           TONE_SECONDS, TONE_AMPLITUDE);
  const int64_t started_us = esp_timer_get_time();
  const int rc = pcm5102_output_write(samples, TONE_SAMPLES, 48000, 2, audio);
  const int64_t elapsed_us = esp_timer_get_time() - started_us;
  heap_caps_free(samples);
  ESP_LOGI(TAG, "I2S test tone complete: rc=%d write_us=%" PRId64, rc,
           elapsed_us);
  return rc;
}

void app_main(void) {
  const size_t iq_bytes = (size_t)(iq_end - iq_start);
  ESP_LOGI(TAG,
           "starting hardcoded IQ -> DRM -> xHE-AAC -> PCM5102A playback; "
           "IQ bytes=%u PSRAM free=%u",
           (unsigned)iq_bytes,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  pcm5102_output *tone_audio = NULL;
  if (pcm5102_output_open(&tone_audio) != 0) {
    ESP_LOGE(TAG, "PCM5102A output initialization FAILED");
    return;
  }
  if (play_i2s_test_tone(tone_audio) != 0) {
    ESP_LOGE(TAG, "I2S test tone FAILED");
    pcm5102_output_close(tone_audio);
    return;
  }
  pcm5102_output_close(tone_audio);

  pcm_capture capture = {
      .samples = heap_caps_malloc(
          PCM_CAPTURE_CAPACITY_SAMPLES * sizeof(int16_t),
          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
      .sample_count = 0,
      .capacity_samples = PCM_CAPTURE_CAPACITY_SAMPLES,
  };
  if (capture.samples == NULL) {
    ESP_LOGE(TAG, "could not allocate %u-byte PSRAM PCM capture buffer",
             (unsigned)(PCM_CAPTURE_CAPACITY_SAMPLES * sizeof(int16_t)));
    return;
  }
  ESP_LOGI(TAG, "buffered playback mode: PSRAM capacity=%u samples (%u bytes)",
           (unsigned)capture.capacity_samples,
           (unsigned)(capture.capacity_samples * sizeof(int16_t)));

  dream_esp32_set_pcm_sink(capture_pcm, &capture);
  dream_esp32_report decoded = {0};
  const int64_t started_us = esp_timer_get_time();
  const int rc = dream_esp32_decode_cs8(iq_start, iq_bytes, 48000, &decoded);
  const int64_t decode_elapsed_us = esp_timer_get_time() - started_us;
  dream_esp32_set_pcm_sink(NULL, NULL);

  ESP_LOGI(TAG, "buffered %u PCM samples; starting uninterrupted playback",
           (unsigned)capture.sample_count);
  pcm5102_output *audio = NULL;
  if (pcm5102_output_open(&audio) != 0) {
    ESP_LOGE(TAG, "PCM5102A playback initialization FAILED");
    heap_caps_free(capture.samples);
    return;
  }
  const int64_t playback_started_us = esp_timer_get_time();
  const int playback_rc = pcm5102_output_write(
      capture.samples, capture.sample_count, 48000, 2, audio);
  const int64_t playback_elapsed_us =
      esp_timer_get_time() - playback_started_us;
  const uint64_t drm_audio_bytes = pcm5102_output_bytes(audio);
  pcm5102_output_close(audio);
  heap_caps_free(capture.samples);
  ESP_LOGI(TAG,
           "decode rc=%d playback_rc=%d input=%u PCM samples=%u bytes=%" PRIu64
           " nonzero=%u peak=%u rate=%u channels=%u sink_errors=%u "
           "hash=%016" PRIx64 " decode_us=%" PRId64
           " playback_us=%" PRId64,
           rc, playback_rc, (unsigned)decoded.input_complex_samples,
           (unsigned)decoded.pcm_samples, drm_audio_bytes,
           (unsigned)decoded.pcm_nonzero_samples,
           (unsigned)decoded.pcm_peak_abs,
           (unsigned)decoded.sample_rate, (unsigned)decoded.channels,
           (unsigned)decoded.pcm_sink_errors, decoded.pcm_hash,
           decode_elapsed_us, playback_elapsed_us);

  const bool passed =
      rc == 0 && playback_rc == 0 &&
      decoded.input_complex_samples == 720000 &&
      decoded.pcm_samples == 844800 && decoded.sample_rate == 48000 &&
      decoded.channels == 2 && decoded.pcm_sink_errors == 0 &&
      decoded.pcm_nonzero_samples != 0 && decoded.pcm_peak_abs != 0 &&
      capture.sample_count == decoded.pcm_samples &&
      drm_audio_bytes == (uint64_t)decoded.pcm_samples * sizeof(int16_t) &&
      decoded.pcm_hash == UINT64_C(0xe254bdd6fbccc977);
  if (passed)
    ESP_LOGI(TAG, "PCM5102A continuous buffered playback verdict=PASS");
  else
    ESP_LOGE(TAG, "PCM5102A continuous buffered playback verdict=FAIL");
}
