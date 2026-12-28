#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dream_fixed.h"
#include "dream_esp32.h"
#include "dream_pilot.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if DREAM_IQ_FIXTURE_24K
extern const uint8_t iq_start[] asm("_binary_spyserver_778k_24k_cs8_start");
extern const uint8_t iq_end[] asm("_binary_spyserver_778k_24k_cs8_end");
#else
extern const uint8_t iq_start[] asm("_binary_spyserver_778k_48k_cs8_start");
extern const uint8_t iq_end[] asm("_binary_spyserver_778k_48k_cs8_end");
#endif

static const char *TAG = "dream-pilot";

static bool run_q15_sync_selftest(void) {
  enum {
    USEFUL = 1024,
    GUARD = 256,
    SYMBOL = USEFUL + GUARD,
    SYMBOLS = 4,
    SAMPLES = SYMBOLS * SYMBOL,
  };
  int16_t *iq = heap_caps_malloc(2 * SAMPLES * sizeof(*iq),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (iq == NULL)
    return false;

  uint32_t random = 1;
  for (size_t symbol = 0; symbol < SYMBOLS; ++symbol) {
    int16_t *current = iq + 2 * symbol * SYMBOL;
    for (size_t sample = 0; sample < USEFUL; ++sample) {
      random = random * UINT32_C(1664525) + UINT32_C(1013904223);
      current[2 * (GUARD + sample)] =
          (int16_t)((int8_t)(random >> 24) * 256);
      random = random * UINT32_C(1664525) + UINT32_C(1013904223);
      current[2 * (GUARD + sample) + 1] =
          (int16_t)((int8_t)(random >> 24) * 256);
    }
    memcpy(current, current + 2 * USEFUL,
           2 * GUARD * sizeof(*current));
  }

  dream_drm_sync_report sync = {0};
  const int64_t started_us = esp_timer_get_time();
  const int rc = dream_drm_cp_sync_q15(iq, SAMPLES, 48000, &sync);
  const int64_t elapsed_us = esp_timer_get_time() - started_us;
  free(iq);
  const bool passed = rc == 0 && sync.mode == DREAM_DRM_MODE_B &&
                      sync.guard_start == 0 && sync.fft_start == 256 &&
                      sync.prominence_q8 > 350;
  ESP_LOGI(TAG,
           "Q15 CP sync rc=%d mode=%c guard_start=%u fft_start=%u "
           "prominence_q8=%u elapsed_us=%" PRId64 " %s",
           rc, sync.mode == DREAM_DRM_MODE_UNKNOWN
                   ? '?'
                   : (char)('A' + sync.mode - DREAM_DRM_MODE_A),
           sync.guard_start, sync.fft_start, sync.prominence_q8, elapsed_us,
           passed ? "passed" : "FAILED");
  return passed;
}

void app_main(void) {
  const size_t byte_count = (size_t)(iq_end - iq_start);
  const size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  const size_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t psram_min_before =
      heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
  const size_t internal_min_before =
      heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  dream_iq_report iq = {0};
  const int64_t iq_started_us = esp_timer_get_time();
  const int iq_rc =
      dream_iq_analyze_cs8(iq_start, byte_count, DREAM_SIGNAL_RATE, &iq);
  const int64_t iq_elapsed_us = esp_timer_get_time() - iq_started_us;
  ESP_LOGI(TAG,
           "hardcoded IQ bytes=%u samples=%u duration_ms=%u crc32=%08" PRIx32
           " peak=%d rms_q8=%u dc=(%d,%d) analysis_us=%" PRId64,
           (unsigned)byte_count, (unsigned)iq.complex_samples,
           (unsigned)iq.duration_ms, iq.crc32, iq.peak_abs, iq.rms_q8,
           iq.dc_i, iq.dc_q, iq_elapsed_us);
  const size_t expected_samples = 15u * DREAM_SIGNAL_RATE;
  const bool iq_pass = iq_rc == 0 && byte_count == 2u * expected_samples &&
                       iq.complex_samples == expected_samples &&
                       iq.duration_ms == 15000;
  ESP_LOGI(TAG, "IQ gate %s", iq_pass ? "passed" : "FAILED");

  dream_q15_selftest_report fixed = {0};
  const int64_t fixed_started_us = esp_timer_get_time();
  const int fixed_rc = dream_q15_frontend_selftest(&fixed);
  const int64_t fixed_elapsed_us = esp_timer_get_time() - fixed_started_us;
  /* ESP-DSP's P4 FIR uses its own deterministic fixed-point rounding. Keep a
     separate exact signature instead of comparing optimized output against
     the portable scalar signature. */
  const uint64_t fixed_expected_hash =
      fixed.accelerated ? UINT64_C(0x9c2264cb29152835)
                        : UINT64_C(0x5cac27761938358a);
  const bool fixed_pass =
      fixed_rc == 0 &&
      fixed.input_complex_samples == 1920 &&
      fixed.output_complex_samples == 480 &&
      fixed.output_hash == fixed_expected_hash;
  ESP_LOGI(TAG,
           "Q15 192->48 selftest rc=%d accelerated=%u input=%u output=%u "
           "saturated=%u hash=%016" PRIx64 " elapsed_us=%" PRId64 " %s",
           fixed_rc, fixed.accelerated, fixed.input_complex_samples,
           fixed.output_complex_samples, fixed.saturated_samples,
           fixed.output_hash, fixed_elapsed_us, fixed_pass ? "passed" : "FAILED");
  const bool q15_sync_pass = run_q15_sync_selftest();

#if DREAM_FIXED_OFDM
  dream_q15_fft128_report fft128 = {0};
  const int64_t fft128_started_us = esp_timer_get_time();
  const int fft128_rc = dream_q15_fft128_selftest(&fft128);
  const int64_t fft128_elapsed_us = esp_timer_get_time() - fft128_started_us;
  /* The qualified rev-1 tail repair is bounded to eight LSB but is not
     bit-identical to ANSI. Both signatures are exact regression gates. */
  const uint64_t fft128_expected_hash =
      fft128.accelerated ? UINT64_C(0xf707d4ab1dccd7ef)
                         : UINT64_C(0xd731aec0b08873c3);
  const uint16_t fft128_expected_peak = fft128.accelerated ? 1454 : 1455;
  const bool fft128_pass = fft128_rc == 0 &&
                           fft128.peak_abs == fft128_expected_peak &&
                           fft128.output_hash == fft128_expected_hash;
  ESP_LOGI(TAG,
           "Q15 FFT128 selftest rc=%d accelerated=%u peak=%u hash=%016" PRIx64
           " elapsed_us=%" PRId64 " %s",
           fft128_rc, fft128.accelerated, fft128.peak_abs, fft128.output_hash,
           fft128_elapsed_us, fft128_pass ? "passed" : "FAILED");

  dream_q15_fft1152_report fft1152 = {0};
  const int64_t fft1152_started_us = esp_timer_get_time();
#if DREAM_IQ_FIXTURE_24K
  const int fft1152_rc = dream_q15_fft576_selftest(&fft1152);
#else
  const int fft1152_rc = dream_q15_fft1152_selftest(&fft1152);
#endif
  const int64_t fft1152_elapsed_us = esp_timer_get_time() - fft1152_started_us;
  const bool fft1152_pass = fft1152_rc == 0 && fft1152.peak_bin == 37 &&
                            fft1152.peak_abs > 11000 &&
                            fft1152.max_spur_abs < 64;
  ESP_LOGI(TAG,
#if DREAM_IQ_FIXTURE_24K
           "Q15 FFT576 9x64 selftest rc=%d accelerated=%u peak_bin=%u "
#else
           "Q15 FFT1152 9x128 selftest rc=%d accelerated=%u peak_bin=%u "
#endif
           "peak=%u spur=%u hash=%016" PRIx64 " elapsed_us=%" PRId64 " %s",
           fft1152_rc, fft1152.accelerated, fft1152.peak_bin,
           fft1152.peak_abs, fft1152.max_spur_abs, fft1152.output_hash,
           fft1152_elapsed_us, fft1152_pass ? "passed" : "FAILED");
#else
  const bool fft128_pass = true;
  const bool fft1152_pass = true;
  ESP_LOGI(TAG, "Q15 OFDM selftests skipped: scalar OFDM profile");
#endif

  dream_esp32_report decoded = {0};
  const int64_t decode_started_us = esp_timer_get_time();
  const int decode_rc =
      dream_esp32_decode_cs8(iq_start, byte_count, DREAM_SIGNAL_RATE, &decoded);
  const int64_t decode_elapsed_us = esp_timer_get_time() - decode_started_us;
  const size_t psram_after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  const size_t internal_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t psram_min_after =
      heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
  const size_t internal_min_after =
      heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  ESP_LOGI(TAG,
           "IQ->PCM rc=%d input_samples=%u calls=%u pcm_samples=%u rate=%u "
           "channels=%u nonzero=%u peak=%u hash=%016" PRIx64
           " elapsed_us=%" PRId64,
           decode_rc, decoded.input_complex_samples, decoded.process_calls,
           decoded.pcm_samples, decoded.sample_rate, decoded.channels,
           decoded.pcm_nonzero_samples, decoded.pcm_peak_abs,
           decoded.pcm_hash, decode_elapsed_us);
  if (decoded.utc_valid) {
    ESP_LOGI(TAG, "received DRM time=%04u-%02u-%02u %02u:%02u UTC",
             decoded.utc_year, decoded.utc_month, decoded.utc_day,
             decoded.utc_hour, decoded.utc_minute);
  } else {
    ESP_LOGI(TAG, "received DRM time=not present in this capture");
  }
  if (decoded.journaline_valid) {
    ESP_LOGI(TAG, "Journaline title=\"%s\" items=%u first=\"%s\"",
             decoded.journaline_title, decoded.journaline_items,
             decoded.journaline_first_item);
  } else if (decoded.journaline_service) {
    ESP_LOGI(TAG, "Journaline service detected; root object not complete yet");
  } else {
    ESP_LOGI(TAG,
             "Journaline decoder=ready (lazy bounded MCU cache); no service in capture");
  }
  ESP_LOGI(TAG,
           "heap retained psram=%d internal=%d; peak psram=%u internal=%u; "
           "free psram=%u internal=%u",
           (int)(psram_before - psram_after),
           (int)(internal_before - internal_after),
           (unsigned)(psram_min_before - psram_min_after),
           (unsigned)(internal_min_before - internal_min_after),
           (unsigned)psram_after, (unsigned)internal_after);
  ESP_LOGI(TAG, "main task minimum free stack=%u bytes",
           (unsigned)uxTaskGetStackHighWaterMark(NULL));

  if (iq_pass && fixed_pass && q15_sync_pass && fft128_pass && fft1152_pass &&
      decode_rc == 0 && decoded.input_complex_samples == iq.complex_samples &&
      decoded.pcm_samples == 844800 && decoded.sample_rate == 48000 &&
      decoded.channels == 2 && decoded.pcm_nonzero_samples != 0 &&
      decoded.pcm_peak_abs != 0 &&
      decoded.pcm_hash == UINT64_C(0xe254bdd6fbccc977)) {
    ESP_LOGI(TAG, "IQ-derived xHE decode gate passed");
    ESP_LOGI(TAG, "emulator verdict=PASS");
  } else {
    ESP_LOGE(TAG, "IQ-derived xHE decode gate FAILED");
    ESP_LOGE(TAG, "emulator verdict=FAIL");
  }
}
