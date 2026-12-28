#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dream_esp32.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "ofdm_wire.h"
#include "pcm5102_output.h"
#include "sdkconfig.h"

#if !DREAM_FPGA_EQUALIZED_SOURCE && !DREAM_FPGA_OFDM_SOURCE
#include <errno.h>
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#endif

#if DREAM_AGM_FPGA_BOOT
#include "agm_fpga_loader.h"
#endif
#if DREAM_EXTERNAL_FPGA_CONFIGURED
#include "external_fpga_control.h"
#endif
#if DREAM_FPGA_EQUALIZED_SOURCE
#include "fpga_equalized_source.h"
#endif
#if DREAM_FPGA_OFDM_SOURCE
#include "fpga_ofdm_source.h"
#endif

static const char *TAG = "split-ofdm";

enum {
  PCM_BYTES_PER_SECOND = 48000 * 2 * sizeof(int16_t),
  PCM_RING_BYTES =
      (PCM_BYTES_PER_SECOND / 1000) * CONFIG_DREAM_PCM_RING_MS,
  PCM_BLOCK_BYTES = 4096,
};

_Static_assert(CONFIG_DREAM_PCM_RING_MS > CONFIG_DREAM_AUDIO_PREFILL_MS,
               "PCM ring must exceed audio prefill");

static StaticStreamBuffer_t pcm_stream_state;
static StreamBufferHandle_t pcm_stream;
static atomic_bool pcm_output_failed;
EXT_RAM_BSS_ATTR static uint8_t pcm_ring_storage[PCM_RING_BYTES];
_Alignas(16) static uint8_t pcm_dma_block[PCM_BLOCK_BYTES];
static StaticTask_t pcm_player_task_state;
_Alignas(16) static StackType_t pcm_player_stack[8192];
static StaticTask_t receiver_task_state;
_Alignas(16) static StackType_t receiver_task_stack[48 * 1024];

static int pcm_ring_sink(const int16_t *samples, size_t sample_count,
                         uint32_t sample_rate, uint32_t channels,
                         void *context) {
  if (samples == NULL || sample_rate != 48000 || channels != 2 ||
      (sample_count & 1u) != 0)
    return -1;
  if (atomic_load_explicit(&pcm_output_failed, memory_order_relaxed))
    return 0;
  StreamBufferHandle_t stream = context;
  const uint8_t *cursor = (const uint8_t *)samples;
  size_t bytes = sample_count * sizeof(*samples);
  while (bytes != 0) {
    const size_t sent =
        xStreamBufferSend(stream, cursor, bytes, pdMS_TO_TICKS(1000));
    if (sent == 0)
      return atomic_load_explicit(&pcm_output_failed, memory_order_relaxed)
                 ? 0
                 : -1;
    cursor += sent;
    bytes -= sent;
  }
  return 0;
}

static void pcm_player_task(void *arg) {
  (void)arg;
  /* Reserve the I2S descriptors and DMA buffers before Wi-Fi and the decoder
   * begin allocating. FDK has many hot sub-16-KiB state blocks which
   * correctly prefer internal SRAM; opening the DAC lazily after the PCM
   * prefill left no DMA-capable contiguous block even though megabytes of
   * PSRAM remained. */
  pcm5102_output *audio = NULL;
  if (pcm5102_output_open(&audio) != 0) {
    ESP_LOGW(TAG, "PCM5102 unavailable; continuing checksum-only decode");
    atomic_store_explicit(&pcm_output_failed, true, memory_order_relaxed);
    vTaskDelete(NULL);
    return;
  }
  const size_t prefill =
      (PCM_BYTES_PER_SECOND / 1000) * CONFIG_DREAM_AUDIO_PREFILL_MS;
  ESP_LOGI(TAG, "PCM player waiting for %u-byte (%d ms) prefill",
           (unsigned)prefill, CONFIG_DREAM_AUDIO_PREFILL_MS);
  while (xStreamBufferBytesAvailable(pcm_stream) < prefill)
    vTaskDelay(pdMS_TO_TICKS(20));
  uint8_t *const block = pcm_dma_block;
  memset(block, 0, PCM_BLOCK_BYTES);

  uint32_t blocks = 0;
  uint32_t underruns = 0;
  ESP_LOGI(TAG, "continuous PCM5102 playback started");
  for (;;) {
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
      ESP_LOGE(TAG, "PCM5102 write failed after %u blocks", (unsigned)blocks);
      atomic_store_explicit(&pcm_output_failed, true, memory_order_relaxed);
      break;
    }
    ++blocks;
    if ((blocks % 250u) == 0)
      ESP_LOGI(TAG, "audio blocks=%u underruns=%u queued=%u/%u",
               (unsigned)blocks, (unsigned)underruns,
               (unsigned)xStreamBufferBytesAvailable(pcm_stream),
               (unsigned)PCM_RING_BYTES);
  }
  pcm5102_output_close(audio);
  vTaskDelete(NULL);
}

static int create_pcm_pipeline(void) {
  pcm_stream = xStreamBufferCreateStatic(PCM_RING_BYTES, 1, pcm_ring_storage,
                                         &pcm_stream_state);
  if (pcm_stream == NULL)
    return -1;
  atomic_store_explicit(&pcm_output_failed, false, memory_order_relaxed);
  dream_esp32_set_pcm_sink(pcm_ring_sink, pcm_stream);
  if (xTaskCreateStaticPinnedToCore(
          /* With host equalization, core 0 has enough margin for the mostly
           * blocked DMA feeder. This leaves core 1 to the xHE worker alone. */
          pcm_player_task, "pcm-player", sizeof(pcm_player_stack), NULL, 20,
          pcm_player_stack, &pcm_player_task_state,
          CONFIG_DREAM_PCM_TASK_CORE) == NULL) {
    dream_esp32_set_pcm_sink(NULL, NULL);
    return -1;
  }
  ESP_LOGI(TAG, "asynchronous PCM ring=%u bytes (%d ms), prefill=%d ms",
           (unsigned)PCM_RING_BYTES, CONFIG_DREAM_PCM_RING_MS,
           CONFIG_DREAM_AUDIO_PREFILL_MS);
  return 0;
}
#if !DREAM_FPGA_EQUALIZED_SOURCE && !DREAM_FPGA_OFDM_SOURCE
static EventGroupHandle_t wifi_events;
static const EventBits_t WIFI_READY = BIT0;
static unsigned wifi_retries;

typedef struct {
  int listener;
  int client;
  uint32_t expected_sequence;
} ofdm_transport;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id,
                       void *data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    xEventGroupClearBits(wifi_events, WIFI_READY);
    if (wifi_retries++ < 100)
      esp_wifi_connect();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t *event = data;
    wifi_retries = 0;
    ESP_LOGI(TAG, "Wi-Fi ready: " IPSTR, IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(wifi_events, WIFI_READY);
  }
}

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
  esp_netif_create_default_wifi_sta();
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
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  ESP_ERROR_CHECK(esp_wifi_start());
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
  xEventGroupWaitBits(wifi_events, WIFI_READY, pdFALSE, pdTRUE, portMAX_DELAY);
  return 0;
}

static int recv_all(int fd, uint8_t *data, size_t size) {
  while (size != 0) {
    const int received = recv(fd, data, size, 0);
    if (received > 0) {
      data += received;
      size -= (size_t)received;
      continue;
    }
    if (received < 0 && errno == EINTR)
      continue;
    return -1;
  }
  return 0;
}

static int open_listener(ofdm_transport *transport) {
  transport->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (transport->listener < 0)
    return -1;
  int one = 1;
  setsockopt(transport->listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in address = {
      .sin_family = AF_INET,
      .sin_port = htons(CONFIG_DREAM_OFDM_LISTEN_PORT),
      .sin_addr.s_addr = htonl(INADDR_ANY),
  };
  if (bind(transport->listener, (const struct sockaddr *)&address,
           sizeof(address)) != 0 ||
      listen(transport->listener, 1) != 0) {
    close(transport->listener);
    transport->listener = -1;
    return -1;
  }
  ESP_LOGI(TAG, "waiting for host OFDM stream on TCP port %d",
           CONFIG_DREAM_OFDM_LISTEN_PORT);
  return 0;
}

static int accept_host(ofdm_transport *transport) {
  struct sockaddr_in peer;
  socklen_t peer_size = sizeof(peer);
  transport->client =
      accept(transport->listener, (struct sockaddr *)&peer, &peer_size);
  if (transport->client < 0)
    return -1;
  int one = 1;
  setsockopt(transport->client, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  transport->expected_sequence = 0;
  ESP_LOGI(TAG, "host connected: %s", inet_ntoa(peer.sin_addr));
  return 0;
}

#if !CONFIG_DREAM_SPLIT_EQUALIZED
static int ofdm_source(int16_t *carriers, size_t carrier_capacity,
                       dream_esp32_ofdm_frame *frame, void *context) {
  ofdm_transport *transport = context;
  uint8_t header[DREAM_OFDM_HEADER_BYTES];
  if (transport->client < 0 && accept_host(transport) != 0)
    return -1;
  if (recv_all(transport->client, header, sizeof(header)) != 0)
    return -1;
  const uint16_t header_bytes = dream_ofdm_get_u16(header + 6);
  const uint16_t count = dream_ofdm_get_u16(header + 16);
  const uint16_t payload_bytes = dream_ofdm_get_u16(header + 22);
  if (memcmp(header, DREAM_OFDM_MAGIC, sizeof(DREAM_OFDM_MAGIC)) != 0 ||
      header[4] != DREAM_OFDM_WIRE_VERSION ||
      header[5] != DREAM_SPLIT_FORMAT_Q15_OFDM ||
      header_bytes != DREAM_OFDM_HEADER_BYTES || count == 0 ||
      count > carrier_capacity || payload_bytes != count * 4u ||
      dream_ofdm_crc32(header, 28) != dream_ofdm_get_u32(header + 28)) {
    ESP_LOGE(TAG, "invalid OFDM frame header");
    return -2;
  }
  /* Receive into the final aligned array, validate the original wire bytes,
   * then convert network byte order in place. */
  if (recv_all(transport->client, (uint8_t *)carriers, payload_bytes) != 0)
    return -1;
  if (dream_ofdm_crc32((const uint8_t *)carriers, payload_bytes) !=
      dream_ofdm_get_u32(header + 24)) {
    ESP_LOGE(TAG, "OFDM payload CRC failed");
    return -2;
  }
  const uint8_t *payload = (const uint8_t *)carriers;
  for (uint16_t i = 0; i < count; ++i) {
    const int16_t real = (int16_t)dream_ofdm_get_u16(payload + 4 * i);
    const int16_t imag = (int16_t)dream_ofdm_get_u16(payload + 4 * i + 2);
    carriers[2 * i] = real;
    carriers[2 * i + 1] = imag;
  }
  frame->sequence = dream_ofdm_get_u32(header + 8);
  frame->sample_rate = dream_ofdm_get_u32(header + 12);
  frame->carrier_count = count;
  frame->robustness_mode = header[18];
  frame->spectrum_occupancy = header[19];
  frame->time_correction = (int16_t)dream_ofdm_get_u16(header + 20);
  if (frame->sequence != transport->expected_sequence) {
    ESP_LOGE(TAG, "sequence discontinuity expected=%u received=%u",
             (unsigned)transport->expected_sequence,
             (unsigned)frame->sequence);
    return -2;
  }
  transport->expected_sequence = frame->sequence + 1;
  if ((frame->sequence % 256u) == 0)
    ESP_LOGI(TAG,
             "OFDM seq=%u carriers=%u mode=%u occupancy=%u PSRAM-free=%u",
             (unsigned)frame->sequence, (unsigned)count,
             (unsigned)frame->robustness_mode,
             (unsigned)frame->spectrum_occupancy,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  return 0;
}
#endif

#if CONFIG_DREAM_SPLIT_EQUALIZED
static int equalized_source(dream_esp32_equalized_cell *cells,
                            size_t cell_capacity,
                            dream_esp32_equalized_frame *frame,
                            void *context) {
  ofdm_transport *transport = context;
  uint8_t header[DREAM_OFDM_HEADER_BYTES];
  if (transport->client < 0 && accept_host(transport) != 0)
    return -1;
  if (recv_all(transport->client, header, sizeof(header)) != 0)
    return -1;
  const uint16_t header_bytes = dream_ofdm_get_u16(header + 6);
  const uint16_t count = dream_ofdm_get_u16(header + 16);
  const uint16_t payload_bytes = dream_ofdm_get_u16(header + 22);
  if (memcmp(header, DREAM_OFDM_MAGIC, sizeof(DREAM_OFDM_MAGIC)) != 0 ||
      header[4] != DREAM_OFDM_WIRE_VERSION ||
      header[5] != DREAM_SPLIT_FORMAT_F32_EQUALIZED ||
      header_bytes != DREAM_OFDM_HEADER_BYTES || count == 0 ||
      count > cell_capacity ||
      payload_bytes != count * DREAM_EQUALIZED_CELL_BYTES ||
      dream_ofdm_crc32(header, 28) != dream_ofdm_get_u32(header + 28)) {
    ESP_LOGE(TAG, "invalid equalized-cell frame header");
    return -2;
  }
  if (recv_all(transport->client, (uint8_t *)cells, payload_bytes) != 0)
    return -1;
  if (dream_ofdm_crc32((const uint8_t *)cells, payload_bytes) !=
      dream_ofdm_get_u32(header + 24)) {
    ESP_LOGE(TAG, "equalized-cell payload CRC failed");
    return -2;
  }
  const uint8_t *payload = (const uint8_t *)cells;
  for (uint16_t i = 0; i < count; ++i) {
    const uint8_t *input = payload + i * DREAM_EQUALIZED_CELL_BYTES;
    const float real = dream_ofdm_get_f32(input);
    const float imag = dream_ofdm_get_f32(input + 4);
    const float channel = dream_ofdm_get_f32(input + 8);
    cells[i].real = real;
    cells[i].imag = imag;
    cells[i].channel = channel;
  }
  frame->sequence = dream_ofdm_get_u32(header + 8);
  frame->sample_rate = dream_ofdm_get_u32(header + 12);
  frame->cell_count = count;
  frame->robustness_mode = header[18];
  frame->spectrum_occupancy = header[19];
  frame->symbol_id = (int16_t)dream_ofdm_get_u16(header + 20);
  if (frame->sequence != transport->expected_sequence) {
    ESP_LOGE(TAG, "sequence discontinuity expected=%u received=%u",
             (unsigned)transport->expected_sequence,
             (unsigned)frame->sequence);
    return -2;
  }
  transport->expected_sequence = frame->sequence + 1;
  if ((frame->sequence % 256u) == 0)
    ESP_LOGI(TAG,
             "equalized seq=%u cells=%u symbol=%d mode=%u occupancy=%u "
             "PSRAM-free=%u",
             (unsigned)frame->sequence, (unsigned)count,
             (int)frame->symbol_id, (unsigned)frame->robustness_mode,
             (unsigned)frame->spectrum_occupancy,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  return 0;
}
#endif

#endif /* neither physical FPGA source */

static void receiver_task(void *arg) {
  (void)arg;
#if DREAM_FPGA_EQUALIZED_SOURCE
  for (;;) {
    dream_esp32_report report = {0};
    const int rc = dream_esp32_decode_live_equalized(
        fpga_equalized_source, NULL, 24000, &report);
    ESP_LOGW(TAG, "FPGA stream ended rc=%d symbols=%u pcm=%u free=%u min=%u",
             rc, report.process_calls, report.pcm_samples,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    vTaskDelay(pdMS_TO_TICKS(100));
  }
#elif DREAM_FPGA_OFDM_SOURCE
  for (;;) {
    dream_esp32_report report = {0};
    const int rc = dream_esp32_decode_live_ofdm(
        fpga_ofdm_source, NULL, 24000, &report);
    ESP_LOGW(TAG, "FPGA OFDM stream ended rc=%d symbols=%u pcm=%u free=%u min=%u",
             rc, report.process_calls, report.pcm_samples,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    vTaskDelay(pdMS_TO_TICKS(100));
  }
#else
  if (connect_wifi() != 0) {
    ESP_LOGE(TAG, "Wi-Fi initialization failed");
    vTaskDelete(NULL);
    return;
  }
  ofdm_transport transport = {
      .listener = -1,
      .client = -1,
  };
  if (open_listener(&transport) != 0) {
    ESP_LOGE(TAG, "OFDM transport listen failed");
    vTaskDelete(NULL);
    return;
  }
  for (;;) {
    dream_esp32_report report = {0};
#if CONFIG_DREAM_SPLIT_EQUALIZED
    const int rc = dream_esp32_decode_live_equalized(
        equalized_source, &transport, 24000, &report);
#else
    const int rc = dream_esp32_decode_live_ofdm(ofdm_source, &transport,
                                                24000, &report);
#endif
    ESP_LOGW(TAG,
             "stream ended rc=%d symbols=%u pcm=%u PSRAM-free=%u min-free=%u",
             rc, report.process_calls, report.pcm_samples,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    if (transport.client >= 0)
      close(transport.client);
    transport.client = -1;
    vTaskDelay(pdMS_TO_TICKS(100));
  }
#endif
}

void app_main(void) {
#if DREAM_AGM_FPGA_BOOT
  if (agm_fpga_program_at_boot() != ESP_OK) {
    ESP_LOGE(TAG, "FPGA boot configuration failed; receiver will not start");
    return;
  }
#endif
#if DREAM_EXTERNAL_FPGA_CONFIGURED
  if (external_fpga_prepare() != ESP_OK) {
    ESP_LOGE(TAG, "external FPGA is not ready; receiver will not start");
    return;
  }
#endif
  dream_esp32_reserve_xhe_arena();
#if DREAM_FPGA_EQUALIZED_SOURCE
  if (fpga_equalized_source_init() != 0) {
    ESP_LOGE(TAG, "physical FPGA equalized source initialization failed");
    return;
  }
  ESP_LOGI(TAG,
           "split receiver: MS9280 -> AGM fixed DSP -> SPI Q8 cells -> "
           "S3 demap/FEC/xHE -> PCM5102; Wi-Fi disabled");
#elif DREAM_FPGA_OFDM_SOURCE
  if (fpga_ofdm_source_init() != 0) {
    ESP_LOGE(TAG, "physical FPGA OFDM source initialization failed");
    return;
  }
#if DREAM_EXTERNAL_FPGA_CONFIGURED
  ESP_LOGI(TAG,
           "split receiver: AD9226 -> JTAG-configured Cyclone IV DDC/sync/FFT "
           "-> SPI Q15 carriers -> S3 pilot/channel/FEC/xHE -> PCM5102; "
           "Wi-Fi disabled");
#else
  ESP_LOGI(TAG,
           "split receiver: MS9280 -> AGM DDC/sync/FFT -> SPI Q15 carriers -> "
           "S3 pilot/channel/FEC/xHE -> PCM5102; Wi-Fi disabled");
#endif
#else
#if CONFIG_DREAM_SPLIT_EQUALIZED
  ESP_LOGI(TAG,
           "split receiver: host sync/FFT/pilot/channel/equalize -> TCP F32 "
           "cells -> S3 demap/FEC/xHE -> PCM5102; no IQ fixture");
#else
  ESP_LOGI(TAG,
           "split receiver: host sync/FFT -> TCP Q15 OFDM -> "
           "S3 pilot/channel/FEC/xHE -> PCM5102; no IQ fixture");
#endif
#endif
  ESP_LOGI(TAG, "PSRAM total=%u free=%u",
           (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  if (create_pcm_pipeline() != 0) {
    ESP_LOGW(TAG,
             "could not create asynchronous PCM pipeline; continuing "
             "checksum-only");
    dream_esp32_set_pcm_sink(NULL, NULL);
  }
  if (xTaskCreateStaticPinnedToCore(
          receiver_task, "split-receiver", sizeof(receiver_task_stack), NULL,
          10, receiver_task_stack, &receiver_task_state, 0) == NULL)
    ESP_LOGE(TAG, "could not create split receiver task");
}
