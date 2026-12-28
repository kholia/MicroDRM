#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dream_esp32.h"
#include "esp_heap_caps.h"
#ifndef DREAM_NATIVE_WIFI
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#endif
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "pcm5102_output.h"
#include "sdkconfig.h"
#ifdef DREAM_LIVE_SPI_IQ
#include "ms9280_stream.h"
#else
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "spyserver_stream.h"
#endif

static const char *TAG = "dream-live";

enum {
  IQ_BYTES_PER_SECOND = DREAM_LIVE_SIGNAL_RATE * 2 * sizeof(int16_t),
  /* The old 12 s IQ + 6 s PCM allocation duplicated 2.3 MiB at 24 ksps.
     Six and four seconds retain generous acquisition/playout runway while
     keeping the live buffers bounded and independently tweakable. */
  IQ_RING_BYTES =
      (IQ_BYTES_PER_SECOND / 1000) * DREAM_LIVE_IQ_RING_MS,
  PCM_BYTES_PER_SECOND = 48000 * 2 * sizeof(int16_t),
  PCM_RING_BYTES =
      (PCM_BYTES_PER_SECOND / 1000) * DREAM_LIVE_PCM_RING_MS,
  PCM_BLOCK_BYTES = 4096,
  LIVE_RECEIVER_PRIORITY = 10,
  LIVE_RECEIVER_STACK_BYTES = 48 * 1024,
  /* Equal priority lets FreeRTOS time-slice network ingress during Dream's
     long demodulation bursts without permanently putting ingress ahead of
     the DSP consumer. */
  IQ_SOURCE_PRIORITY = LIVE_RECEIVER_PRIORITY,
};

_Static_assert(DREAM_LIVE_IQ_RING_MS > CONFIG_DREAM_IQ_PREFILL_MS,
               "IQ ring must exceed IQ prefill");
_Static_assert(DREAM_LIVE_PCM_RING_MS > CONFIG_DREAM_AUDIO_PREFILL_MS,
               "PCM ring must exceed audio prefill");

#ifndef DREAM_LIVE_SPI_IQ
static EventGroupHandle_t wifi_events;
static const EventBits_t WIFI_READY = BIT0;
static const EventBits_t WIFI_FAILED = BIT1;
#ifndef DREAM_NATIVE_WIFI
static const EventBits_t HOSTED_READY = BIT2;
#endif
static unsigned wifi_retries;
static spyserver_stream_report spy_report;
#endif

static StaticStreamBuffer_t iq_stream_state;
static StaticStreamBuffer_t pcm_stream_state;
static StreamBufferHandle_t iq_stream;
static StreamBufferHandle_t pcm_stream;
static TaskHandle_t live_receiver_handle;
static atomic_uint_fast32_t receiver_iq_blocks;
static size_t psram_start_free;

static void log_psram(const char *phase) {
  const size_t free_now = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  ESP_LOGI(TAG,
           "PSRAM phase=%s total=%u free=%u used-since-app=%u min-free=%u "
           "largest=%u",
           phase, (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
           (unsigned)free_now,
           (unsigned)(psram_start_free >= free_now ? psram_start_free - free_now
                                                   : 0),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

#ifndef DREAM_LIVE_SPI_IQ
static int parse_frequency_hz(const char *text, uint32_t *frequency_hz) {
  if (text == NULL || frequency_hz == NULL)
    return -1;
  while (isspace((unsigned char)*text))
    ++text;
  errno = 0;
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 10);
  if (errno != 0 || end == text)
    return -1;
  while (isspace((unsigned char)*end))
    ++end;
  unsigned long long multiplier = 1;
  if (*end == 'k' || *end == 'K') {
    multiplier = 1000;
    ++end;
  } else if (*end == 'm' || *end == 'M') {
    multiplier = 1000000;
    ++end;
  }
  if ((end[0] == 'h' || end[0] == 'H') &&
      (end[1] == 'z' || end[1] == 'Z'))
    end += 2;
  while (isspace((unsigned char)*end))
    ++end;
  if (*end != '\0' || value == 0 || value > UINT32_MAX / multiplier)
    return -1;
  *frequency_hz = (uint32_t)(value * multiplier);
  return 0;
}

static void print_frequency_status(void) {
  spyserver_frequency_status status;
  spyserver_get_frequency_status(&status);
  ESP_LOGI(TAG,
           "frequency requested-center=%u active-center=%u "
           "requested-DRM=%" PRId64 " active-DRM=%" PRId64
           " server-range=%u..%u Hz",
           status.requested_frequency_hz, status.active_frequency_hz,
           (int64_t)status.requested_frequency_hz +
               CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           status.active_frequency_hz == 0
               ? 0
               : (int64_t)status.active_frequency_hz +
                     CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           status.minimum_frequency_hz, status.maximum_frequency_hz);
}

static void frequency_console_task(void *arg) {
  (void)arg;
  char line[96];
  setvbuf(stdin, NULL, _IONBF, 0);
  ESP_LOGI(TAG,
           "UART commands: freq <DRM-Hz|kHz|MHz>, tuner <center-Hz|kHz|MHz>, "
           "status, help");
  for (;;) {
    if (fgets(line, sizeof(line), stdin) == NULL) {
      clearerr(stdin);
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    char *save = NULL;
    char *command = strtok_r(line, " \t\r\n", &save);
    if (command == NULL)
      continue;
    if (strcmp(command, "status") == 0) {
      print_frequency_status();
      continue;
    }
    if (strcmp(command, "help") == 0 || strcmp(command, "?") == 0) {
      ESP_LOGI(TAG,
               "freq 1278k tunes a 1278 kHz DRM station; tuner 1273k sets "
               "the raw IQ center; status shows requested/active values");
      continue;
    }
    const bool station_command = strcmp(command, "freq") == 0;
    const bool tuner_command = strcmp(command, "tuner") == 0;
    if (!station_command && !tuner_command) {
      ESP_LOGW(TAG, "unknown UART command '%s'; type help", command);
      continue;
    }
    char *argument = strtok_r(NULL, " \t\r\n", &save);
    uint32_t entered_hz = 0;
    if (parse_frequency_hz(argument, &entered_hz) != 0) {
      ESP_LOGW(TAG, "usage: %s <Hz|kHz|MHz>, for example %s 1278k",
               command, command);
      continue;
    }
    int64_t center_hz = entered_hz;
    if (station_command)
      center_hz -= CONFIG_DREAM_FRONTEND_OFFSET_HZ;
    if (center_hz <= 0 || center_hz > UINT32_MAX) {
      ESP_LOGW(TAG, "frequency is outside the supported 32-bit range");
      continue;
    }
    const int rc = spyserver_request_frequency((uint32_t)center_hz);
    if (rc == -2) {
      ESP_LOGW(TAG, "frequency is outside the connected server's range");
    } else if (rc != 0) {
      ESP_LOGW(TAG, "invalid frequency");
    } else {
      ESP_LOGI(TAG, "retune requested: DRM=%" PRId64 " center=%" PRId64
                    " Hz",
               center_hz + CONFIG_DREAM_FRONTEND_OFFSET_HZ, center_hz);
    }
  }
}

#ifndef DREAM_NATIVE_WIFI
static void hosted_connect_task(void *arg) {
  (void)arg;
  const esp_err_t rc = esp_hosted_connect_to_slave();
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "ESP-Hosted connect failed: %s", esp_err_to_name(rc));
    xEventGroupSetBits(wifi_events, WIFI_FAILED);
  } else {
    xEventGroupSetBits(wifi_events, HOSTED_READY);
  }
  vTaskDelete(NULL);
}
#endif

static void wifi_event(void *arg, esp_event_base_t base, int32_t id,
                       void *data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    xEventGroupClearBits(wifi_events, WIFI_READY);
    if (wifi_retries++ < 100)
      esp_wifi_connect();
    else
      xEventGroupSetBits(wifi_events, WIFI_FAILED);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t *event = data;
    wifi_retries = 0;
    ESP_LOGI(TAG, "Wi-Fi ready: " IPSTR, IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(wifi_events, WIFI_READY);
  }
}

#ifndef DREAM_NATIVE_WIFI
static void hosted_event(void *arg, esp_event_base_t base, int32_t id,
                         void *data) {
  (void)arg;
  (void)base;
  (void)data;
  if (id == ESP_HOSTED_EVENT_TRANSPORT_UP)
    xEventGroupSetBits(wifi_events, HOSTED_READY);
  else if (id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE ||
           id == ESP_HOSTED_EVENT_TRANSPORT_DOWN)
    xEventGroupSetBits(wifi_events, WIFI_FAILED);
}
#endif

static int connect_wifi(void) {
  esp_err_t rc = nvs_flash_init();
  if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    rc = nvs_flash_init();
  }
  ESP_ERROR_CHECK(rc);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  wifi_events = xEventGroupCreate();
  if (wifi_events == NULL)
    return -1;
#ifndef DREAM_NATIVE_WIFI
  ESP_ERROR_CHECK(esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID,
                                             hosted_event, NULL));
  if (xTaskCreate(hosted_connect_task, "hosted-connect", 4096, NULL, 8, NULL) !=
      pdPASS)
    return -2;
  EventBits_t bits = xEventGroupWaitBits(
      wifi_events, HOSTED_READY | WIFI_FAILED, pdFALSE, pdFALSE,
      pdMS_TO_TICKS(30000));
  if ((bits & HOSTED_READY) == 0)
    return -3;
  ESP_LOGI(TAG, "ESP-Hosted SDIO transport ready");
#else
  EventBits_t bits;
  ESP_LOGI(TAG, "using native ESP32-S3 Wi-Fi");
#endif

  if (esp_netif_create_default_wifi_sta() == NULL)
    return -4;
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             wifi_event, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             wifi_event, NULL));
  wifi_config_t config = {0};
  strlcpy((char *)config.sta.ssid, CONFIG_DREAM_WIFI_SSID,
          sizeof(config.sta.ssid));
  strlcpy((char *)config.sta.password, CONFIG_DREAM_WIFI_PASSWORD,
          sizeof(config.sta.password));
  config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  config.sta.failure_retry_cnt = 8;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  ESP_ERROR_CHECK(esp_wifi_start());
  /* A streaming receiver values deterministic latency over station power
     saving.  This call is forwarded to the stock C6 by esp_wifi_remote. */
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
  bits = xEventGroupWaitBits(wifi_events, WIFI_READY | WIFI_FAILED, pdFALSE,
                             pdFALSE, pdMS_TO_TICKS(30000));
  return (bits & WIFI_READY) != 0 ? 0 : -5;
}

static void spy_task(void *arg) {
  (void)arg;
  spyserver_stream_forever(iq_stream, &spy_report);
}
#endif

static int live_iq_source(int16_t *samples, size_t sample_count,
                          void *context) {
  StreamBufferHandle_t stream = context;
  uint8_t *cursor = (uint8_t *)samples;
  size_t bytes = sample_count * sizeof(*samples);
  while (bytes != 0) {
    const size_t received =
        xStreamBufferReceive(stream, cursor, bytes, portMAX_DELAY);
    if (received == 0)
      return -1;
    cursor += received;
    bytes -= received;
  }
  atomic_fetch_add_explicit(&receiver_iq_blocks, 1, memory_order_relaxed);
  return 0;
}

static int pcm_ring_sink(const int16_t *samples, size_t sample_count,
                         uint32_t sample_rate, uint32_t channels,
                         void *context) {
  if (samples == NULL || sample_rate != 48000 || channels != 2 ||
      (sample_count & 1u) != 0)
    return -1;
  StreamBufferHandle_t stream = context;
  const uint8_t *cursor = (const uint8_t *)samples;
  size_t bytes = sample_count * sizeof(*samples);
  while (bytes != 0) {
    const size_t sent = xStreamBufferSend(stream, cursor, bytes,
                                          pdMS_TO_TICKS(5000));
    if (sent == 0)
      return -1;
    cursor += sent;
    bytes -= sent;
  }
  return 0;
}

static void resource_monitor_task(void *arg) {
  (void)arg;
  uint_fast32_t previous_iq_blocks =
      atomic_load_explicit(&receiver_iq_blocks, memory_order_relaxed);
  unsigned stalled_intervals = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(5000));
    const size_t iq_queued = xStreamBufferBytesAvailable(iq_stream);
    const uint_fast32_t iq_blocks =
        atomic_load_explicit(&receiver_iq_blocks, memory_order_relaxed);
    if (iq_blocks == previous_iq_blocks &&
        iq_queued >= (IQ_RING_BYTES * 9u) / 10u)
      ++stalled_intervals;
    else
      stalled_intervals = 0;
    previous_iq_blocks = iq_blocks;
    ESP_LOGI(TAG,
             "resources receiver-stack-min-free=%u internal-free=%u "
             "largest=%u psram-free=%u psram-min-free=%u psram-largest=%u "
             "iq-queued=%u/%u pcm-queued=%u/%u iq-blocks=%u stalled=%us",
             live_receiver_handle != NULL
                 ? (unsigned)uxTaskGetStackHighWaterMark(live_receiver_handle)
                 : 0,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                               MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                        MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)iq_queued,
             (unsigned)IQ_RING_BYTES,
             (unsigned)xStreamBufferBytesAvailable(pcm_stream),
             (unsigned)PCM_RING_BYTES,
             (unsigned)iq_blocks, stalled_intervals * 5u);
    if (stalled_intervals >= 6) {
      ESP_LOGE(TAG,
               "IQ consumer made no progress for %u seconds with %u/%u bytes "
               "queued; rebooting to recover the live pipeline",
               stalled_intervals * 5u, (unsigned)iq_queued,
               (unsigned)IQ_RING_BYTES);
      vTaskDelay(pdMS_TO_TICKS(100));
      esp_restart();
    }
  }
}

static void pcm_player_task(void *arg) {
  (void)arg;
  const size_t prefill =
      (PCM_BYTES_PER_SECOND / 1000) * CONFIG_DREAM_AUDIO_PREFILL_MS;
  ESP_LOGI(TAG, "PCM player waiting for %u-byte (%d ms) prefill",
           (unsigned)prefill, CONFIG_DREAM_AUDIO_PREFILL_MS);
  while (xStreamBufferBytesAvailable(pcm_stream) < prefill)
    vTaskDelay(pdMS_TO_TICKS(20));

  pcm5102_output *audio = NULL;
  if (pcm5102_output_open(&audio) != 0) {
    ESP_LOGE(TAG, "PCM5102 output initialization failed");
    vTaskDelete(NULL);
    return;
  }
  uint8_t *block = heap_caps_aligned_calloc(
      16, 1, PCM_BLOCK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (block == NULL) {
    ESP_LOGE(TAG, "PCM DMA staging allocation failed");
    pcm5102_output_close(audio);
    vTaskDelete(NULL);
    return;
  }

  uint32_t blocks = 0;
  uint32_t underruns = 0;
  ESP_LOGI(TAG, "continuous PCM5102 playback started");
  for (;;) {
    /* The I2S driver has a 170 ms DMA runway.  Allow a delayed xHE burst up
       to 100 ms to arrive before substituting silence; 20 ms was shorter
       than one 21.33 ms block and created avoidable gaps. */
    size_t received = xStreamBufferReceive(
        pcm_stream, block, PCM_BLOCK_BYTES, pdMS_TO_TICKS(100));
    received &= ~(size_t)3;
    if (received < PCM_BLOCK_BYTES) {
      memset(block + received, 0, PCM_BLOCK_BYTES - received);
      ++underruns;
    }
    if (pcm5102_output_write((const int16_t *)block,
                             PCM_BLOCK_BYTES / sizeof(int16_t), 48000, 2,
                             audio) != 0) {
      ESP_LOGE(TAG, "PCM5102 write failed after %u blocks", blocks);
      break;
    }
    ++blocks;
    if ((blocks % 250u) == 0) {
      ESP_LOGI(TAG,
               "audio blocks=%u underruns=%u queued=%u receiver-stack-free=%u "
               "internal-free=%u largest=%u",
               blocks, underruns,
               (unsigned)xStreamBufferBytesAvailable(pcm_stream),
               live_receiver_handle != NULL
                   ? (unsigned)uxTaskGetStackHighWaterMark(
                         live_receiver_handle)
                   : 0,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                                 MALLOC_CAP_8BIT),
               (unsigned)heap_caps_get_largest_free_block(
                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
  }
  heap_caps_free(block);
  pcm5102_output_close(audio);
  vTaskDelete(NULL);
}

static int create_streams(void) {
  uint8_t *iq_storage = heap_caps_malloc(IQ_RING_BYTES,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  uint8_t *pcm_storage = heap_caps_malloc(
      PCM_RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (iq_storage == NULL || pcm_storage == NULL) {
    heap_caps_free(iq_storage);
    heap_caps_free(pcm_storage);
    return -1;
  }
  iq_stream = xStreamBufferCreateStatic(IQ_RING_BYTES, 1, iq_storage,
                                        &iq_stream_state);
  pcm_stream = xStreamBufferCreateStatic(PCM_RING_BYTES, 1, pcm_storage,
                                         &pcm_stream_state);
  return iq_stream != NULL && pcm_stream != NULL ? 0 : -1;
}

static void live_receiver_run(void) {
#ifdef DREAM_LIVE_SPI_IQ
  ESP_LOGI(TAG, "MS9280/AGRV2KQ32 -> %u-sps SPI IQ -> DRM/xHE -> PCM5102",
           (unsigned)DREAM_LIVE_SIGNAL_RATE);
#else
#ifdef DREAM_NATIVE_WIFI
  const char *transport = "native ESP32-S3 Wi-Fi";
#else
  const char *transport = "C6/ESP-Hosted";
#endif
  ESP_LOGI(TAG,
           "fixture-free live receiver: %s -> %s:%d -> "
           "center=%u Hz +%d Hz -> DRM=%d Hz -> server /%u -> "
           "%u-sps Q15 mixer -> DRM/xHE -> PCM5102",
           transport, CONFIG_DREAM_SPYSERVER_HOST,
           CONFIG_DREAM_SPYSERVER_PORT,
           (unsigned)DREAM_LIVE_SPYSERVER_FREQUENCY,
           CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           (int)DREAM_LIVE_SPYSERVER_FREQUENCY +
               CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           1u << DREAM_LIVE_SPYSERVER_DECIMATION_STAGE,
           (unsigned)DREAM_LIVE_SIGNAL_RATE);
#endif
  psram_start_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  ESP_LOGI(TAG,
           "live buffers IQ=%u bytes (%u ms), PCM=%u bytes (%u ms), "
           "total=%u bytes",
           (unsigned)IQ_RING_BYTES, (unsigned)DREAM_LIVE_IQ_RING_MS,
           (unsigned)PCM_RING_BYTES, (unsigned)DREAM_LIVE_PCM_RING_MS,
           (unsigned)(IQ_RING_BYTES + PCM_RING_BYTES));
  log_psram("before-rings");
  if (create_streams() != 0) {
    ESP_LOGE(TAG, "could not allocate live IQ/PCM rings");
    return;
  }
  log_psram("after-rings");
#ifdef DREAM_LIVE_SPI_IQ
  if (xTaskCreatePinnedToCoreWithCaps(
          ms9280_stream_task, "ms9280-spi", 4096, iq_stream, IQ_SOURCE_PRIORITY,
          NULL, 0, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
    ESP_LOGE(TAG, "could not start MS9280 SPI task");
    return;
  }
#else
  if (connect_wifi() != 0) {
    ESP_LOGE(TAG, "live receiver verdict=WIFI_FAIL");
    return;
  }
  ESP_LOGI(TAG, "connected to SSID=%s", CONFIG_DREAM_WIFI_SSID);

  if (xTaskCreatePinnedToCoreWithCaps(
          spy_task, "spyserver", 24576, NULL, IQ_SOURCE_PRIORITY, NULL, 0,
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
    ESP_LOGE(TAG, "could not start SpyServer task");
    return;
  }
#endif
  const size_t iq_prefill =
      (IQ_BYTES_PER_SECOND / 1000) * CONFIG_DREAM_IQ_PREFILL_MS;
  ESP_LOGI(TAG, "waiting for %u-byte (%d ms) IQ prefill", (unsigned)iq_prefill,
           CONFIG_DREAM_IQ_PREFILL_MS);
  while (xStreamBufferBytesAvailable(iq_stream) < iq_prefill)
    vTaskDelay(pdMS_TO_TICKS(20));

  if (xTaskCreatePinnedToCoreWithCaps(
          pcm_player_task, "pcm-player", 16384, NULL, 20, NULL, 0,
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
    ESP_LOGE(TAG, "could not start PCM player task");
    return;
  }
  if (xTaskCreatePinnedToCoreWithCaps(
          resource_monitor_task, "live-resources", 4096, NULL, 4, NULL, 0,
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS)
    ESP_LOGW(TAG, "could not start resource monitor");
  dream_esp32_set_pcm_sink(pcm_ring_sink, pcm_stream);
  dream_esp32_report report = {0};
  const int rc = dream_esp32_decode_live_s16(
      live_iq_source, iq_stream, DREAM_LIVE_SIGNAL_RATE, &report);
  dream_esp32_set_pcm_sink(NULL, NULL);
#ifdef DREAM_LIVE_SPI_IQ
  ESP_LOGE(TAG, "live decoder stopped rc=%d input=%u pcm=%u sink-errors=%u",
           rc, report.input_complex_samples, report.pcm_samples,
           report.pcm_sink_errors);
#else
  ESP_LOGE(TAG,
           "live decoder stopped rc=%d input=%u pcm=%u sink-errors=%u "
           "spy-input=%llu spy-output=%llu reconnects=%llu dropped=%u",
           rc, report.input_complex_samples, report.pcm_samples,
           report.pcm_sink_errors,
           (unsigned long long)spy_report.input_complex_samples,
           (unsigned long long)spy_report.output_complex_samples,
           (unsigned long long)spy_report.reconnects,
           spy_report.dropped_messages);
#endif
}

static void live_receiver_task(void *arg) {
  (void)arg;
  live_receiver_run();
  /* A live source should never return.  Rebooting is safer than deleting this
     task and leaving the IQ producer feeding an orphaned IQ ring. */
  ESP_LOGE(TAG, "live receiver exited; rebooting pipeline in 1 second");
  vTaskDelay(pdMS_TO_TICKS(1000));
  esp_restart();
}

void app_main(void) {
  /* Keep IDF's startup task small, then allocate Dream's deep stack once
     startup is complete. This stack must remain internal because Wi-Fi setup
     touches NVS while the flash cache is disabled. */
#ifndef DREAM_LIVE_SPI_IQ
  if (xTaskCreatePinnedToCoreWithCaps(
          frequency_console_task, "frequency-console", 4096, NULL, 3, NULL, 0,
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS)
    ESP_LOGW(TAG, "could not create UART frequency console task");
#endif
  if (xTaskCreatePinnedToCoreWithCaps(
          live_receiver_task, "live-receiver", LIVE_RECEIVER_STACK_BYTES, NULL,
          LIVE_RECEIVER_PRIORITY,
          &live_receiver_handle, 0,
          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
    ESP_LOGE(TAG, "could not create internal-RAM live receiver task");
  }
}
