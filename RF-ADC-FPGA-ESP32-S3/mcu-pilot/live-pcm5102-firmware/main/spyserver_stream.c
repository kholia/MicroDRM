#include "spyserver_stream.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "dream_fixed.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "sdkconfig.h"
#include "spyserver_protocol.h"

static const char *TAG = "spy-live";

static _Atomic uint32_t requested_frequency_hz =
    DREAM_LIVE_SPYSERVER_FREQUENCY;
static _Atomic uint32_t active_frequency_hz;
static _Atomic uint32_t minimum_frequency_hz;
static _Atomic uint32_t maximum_frequency_hz;

_Static_assert(sizeof(spy_command_header) == 8, "SpyServer command ABI");
_Static_assert(sizeof(spy_message_header) == 20, "SpyServer message ABI");
_Static_assert(sizeof(spy_device_info) == 48, "SpyServer device ABI");
_Static_assert(sizeof(spy_client_sync) == 36, "SpyServer sync ABI");
_Static_assert(DREAM_LIVE_SIGNAL_RATE == 24000 ||
                   DREAM_LIVE_SIGNAL_RATE == 48000,
               "Dream live input rate must be 24 or 48 ksample/s");

static int send_all(int fd, const void *data, size_t bytes) {
  const uint8_t *cursor = data;
  while (bytes != 0) {
    const ssize_t sent = send(fd, cursor, bytes, 0);
    if (sent <= 0)
      return -1;
    cursor += sent;
    bytes -= (size_t)sent;
  }
  return 0;
}

static int recv_all(int fd, void *data, size_t bytes) {
  uint8_t *cursor = data;
  while (bytes != 0) {
    const ssize_t received = recv(fd, cursor, bytes, 0);
    if (received <= 0)
      return -1;
    cursor += received;
    bytes -= (size_t)received;
  }
  return 0;
}

static int send_command(int fd, uint32_t command, const void *body,
                        uint32_t body_size) {
  const spy_command_header header = {command, body_size};
  if (send_all(fd, &header, sizeof(header)) != 0)
    return -1;
  return body_size == 0 ? 0 : send_all(fd, body, body_size);
}

static int send_setting(int fd, uint32_t setting, uint32_t value) {
  const uint32_t body[2] = {setting, value};
  return send_command(fd, SPY_CMD_SET_SETTING, body, sizeof(body));
}

int spyserver_request_frequency(uint32_t frequency_hz) {
  if (frequency_hz == 0)
    return -1;
  const uint32_t minimum =
      atomic_load_explicit(&minimum_frequency_hz, memory_order_relaxed);
  const uint32_t maximum =
      atomic_load_explicit(&maximum_frequency_hz, memory_order_relaxed);
  if ((minimum != 0 && frequency_hz < minimum) ||
      (maximum != 0 && frequency_hz > maximum))
    return -2;
  atomic_store_explicit(&requested_frequency_hz, frequency_hz,
                        memory_order_release);
  return 0;
}

void spyserver_get_frequency_status(spyserver_frequency_status *status) {
  if (status == NULL)
    return;
  status->requested_frequency_hz =
      atomic_load_explicit(&requested_frequency_hz, memory_order_acquire);
  status->active_frequency_hz =
      atomic_load_explicit(&active_frequency_hz, memory_order_acquire);
  status->minimum_frequency_hz =
      atomic_load_explicit(&minimum_frequency_hz, memory_order_relaxed);
  status->maximum_frequency_hz =
      atomic_load_explicit(&maximum_frequency_hz, memory_order_relaxed);
}

static int apply_pending_frequency(int fd, StreamBufferHandle_t output) {
  const uint32_t requested =
      atomic_load_explicit(&requested_frequency_hz, memory_order_acquire);
  const uint32_t active =
      atomic_load_explicit(&active_frequency_hz, memory_order_relaxed);
  if (requested == active)
    return 0;
  if (send_setting(fd, SPY_SETTING_IQ_FREQUENCY, requested) != 0)
    return -1;
  atomic_store_explicit(&active_frequency_hz, requested, memory_order_release);
  ESP_LOGI(TAG,
           "retuned IQ center=%u Hz DRM carrier=%" PRId64
           " Hz queued-IQ=%u",
           requested,
           (int64_t)requested + CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           (unsigned)xStreamBufferBytesAvailable(output));
  return 0;
}

static int discard_body(int fd, uint32_t bytes) {
  uint8_t scratch[512];
  while (bytes != 0) {
    const size_t part = bytes > sizeof(scratch) ? sizeof(scratch) : bytes;
    if (recv_all(fd, scratch, part) != 0)
      return -1;
    bytes -= (uint32_t)part;
  }
  return 0;
}

static int receive_capabilities(int fd, spy_device_info *device,
                                spy_client_sync *sync) {
  bool got_device = false;
  bool got_sync = false;
  for (unsigned n = 0; n < 32 && (!got_device || !got_sync); ++n) {
    spy_message_header header;
    if (recv_all(fd, &header, sizeof(header)) != 0 ||
        header.body_size > SPYSERVER_MAX_MESSAGE_BODY_SIZE)
      return -1;
    header.message_type &= UINT32_C(0xffff);
    if ((header.protocol_id >> 16) != (SPYSERVER_PROTOCOL_VERSION >> 16))
      return -2;
    if (header.message_type == SPY_MSG_DEVICE_INFO &&
        header.body_size >= sizeof(*device)) {
      if (recv_all(fd, device, sizeof(*device)) != 0 ||
          discard_body(fd, header.body_size - sizeof(*device)) != 0)
        return -1;
      got_device = true;
    } else if (header.message_type == SPY_MSG_CLIENT_SYNC &&
               header.body_size >= sizeof(*sync)) {
      if (recv_all(fd, sync, sizeof(*sync)) != 0 ||
          discard_body(fd, header.body_size - sizeof(*sync)) != 0)
        return -1;
      got_sync = true;
    } else if (discard_body(fd, header.body_size) != 0) {
      return -1;
    }
  }
  return got_device && got_sync ? 0 : -3;
}

static int stream_send_all(StreamBufferHandle_t output, const void *data,
                           size_t bytes) {
  const uint8_t *cursor = data;
  unsigned blocked_seconds = 0;
  while (bytes != 0) {
    const size_t sent = xStreamBufferSend(output, cursor, bytes,
                                          pdMS_TO_TICKS(5000));
    if (sent == 0) {
      blocked_seconds += 5;
      if (blocked_seconds == 5 || blocked_seconds % 30 == 0)
        ESP_LOGW(TAG,
                 "IQ consumer backpressure for %u seconds; holding stream "
                 "instead of reconnecting",
                 blocked_seconds);
      continue;
    }
    blocked_seconds = 0;
    cursor += sent;
    bytes -= sent;
  }
  return 0;
}

static int receive_iq(int fd, StreamBufferHandle_t output,
                      dream_q15_mixer *mixer,
                      spyserver_stream_report *report) {
  int16_t input[DREAM_Q15_BLOCK_INPUT * 2];
  int16_t shifted[DREAM_Q15_BLOCK_INPUT * 2];
  bool have_sequence = false;
  uint32_t last_sequence = 0;

  for (;;) {
    if (apply_pending_frequency(fd, output) != 0)
      return -5;
    spy_message_header header;
    if (recv_all(fd, &header, sizeof(header)) != 0 ||
        header.body_size > SPYSERVER_MAX_MESSAGE_BODY_SIZE)
      return -1;
    header.message_type &= UINT32_C(0xffff);
    uint32_t remaining = header.body_size;
    if (header.message_type != SPY_MSG_INT16_IQ) {
      if (discard_body(fd, remaining) != 0)
        return -1;
      continue;
    }
    if ((remaining & 3u) != 0) {
      ESP_LOGE(TAG, "unaligned INT16 IQ body: %u bytes", remaining);
      return -2;
    }

    if (have_sequence && header.sequence_number != last_sequence + 1) {
      const uint32_t gap = header.sequence_number - last_sequence - 1;
      report->dropped_messages += gap;
      ESP_LOGW(TAG, "SpyServer message gap=%u total-dropped=%u", gap,
               report->dropped_messages);
    }
    have_sequence = true;
    last_sequence = header.sequence_number;
    ++report->messages;

    while (remaining != 0) {
      const size_t part = remaining > sizeof(input) ? sizeof(input) : remaining;
      if (recv_all(fd, input, part) != 0)
        return -1;
      const size_t complex_samples = part / (2 * sizeof(int16_t));
      const int32_t produced = dream_q15_mixer_process(
          mixer, input, complex_samples, shifted,
          sizeof(shifted) / (2 * sizeof(shifted[0])));
      if (produced < 0)
        return -3;
      if (stream_send_all(output, shifted,
                          (size_t)produced * 2 * sizeof(shifted[0])) != 0)
        return -4;
      report->input_complex_samples += complex_samples;
      report->output_complex_samples += (uint32_t)produced;
      remaining -= (uint32_t)part;
    }

    if ((report->messages & 255u) == 0) {
      dream_q15_report mixer_report;
      dream_q15_mixer_get_report(mixer, &mixer_report);
      report->saturated_samples = mixer_report.saturated_samples;
      ESP_LOGI(TAG,
               "IQ stream input=%llu output=%llu messages=%u dropped=%u "
               "saturated=%u queued=%u",
               (unsigned long long)report->input_complex_samples,
               (unsigned long long)report->output_complex_samples,
               report->messages, report->dropped_messages,
               report->saturated_samples,
               (unsigned)xStreamBufferBytesAvailable(output));
    }
  }
}

static int stream_once(StreamBufferHandle_t output,
                       spyserver_stream_report *report) {
  const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (fd < 0)
    return -1;
  const struct timeval timeout = {.tv_sec = 10, .tv_usec = 0};
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  const struct sockaddr_in destination = {
      .sin_family = AF_INET,
      .sin_port = htons(CONFIG_DREAM_SPYSERVER_PORT),
      .sin_addr.s_addr = inet_addr(CONFIG_DREAM_SPYSERVER_HOST),
  };
  ESP_LOGI(TAG, "connecting to %s:%u", CONFIG_DREAM_SPYSERVER_HOST,
           CONFIG_DREAM_SPYSERVER_PORT);
  if (connect(fd, (const struct sockaddr *)&destination,
              sizeof(destination)) != 0) {
    ESP_LOGE(TAG, "connect failed: errno=%d", errno);
    close(fd);
    return -2;
  }

  static const char client_name[] = "dream-esp32p4-live";
  uint8_t hello[sizeof(uint32_t) + sizeof(client_name) - 1];
  const uint32_t protocol = SPYSERVER_PROTOCOL_VERSION;
  memcpy(hello, &protocol, sizeof(protocol));
  memcpy(hello + sizeof(protocol), client_name, sizeof(client_name) - 1);
  if (send_command(fd, SPY_CMD_HELLO, hello, sizeof(hello)) != 0) {
    close(fd);
    return -3;
  }

  spy_device_info device = {0};
  spy_client_sync sync = {0};
  const int capability_rc = receive_capabilities(fd, &device, &sync);
  if (capability_rc != 0 || device.device_type == 0 ||
      device.maximum_sample_rate != DREAM_Q15_INPUT_RATE ||
      DREAM_LIVE_SPYSERVER_DECIMATION_STAGE < device.minimum_iq_decimation ||
      DREAM_LIVE_SPYSERVER_DECIMATION_STAGE > device.decimation_stage_count) {
    ESP_LOGE(TAG,
             "capability gate failed rc=%d type=%u rate=%u decim=%u..%u",
             capability_rc, device.device_type, device.maximum_sample_rate,
             device.minimum_iq_decimation, device.decimation_stage_count);
    close(fd);
    return -4;
  }
  ESP_LOGI(TAG, "device type=%u serial=%u rate=%u decim=%u..%u control=%u",
           device.device_type, device.device_serial, device.maximum_sample_rate,
           device.minimum_iq_decimation, device.decimation_stage_count,
           sync.can_control);
  if (!sync.can_control) {
    ESP_LOGW(TAG, "tuner control is busy; retrying instead of accepting "
                  "an unknown IQ rate/frequency");
    close(fd);
    return -7;
  }

  uint32_t minimum_frequency = sync.minimum_iq_center_frequency;
  uint32_t maximum_frequency = sync.maximum_iq_center_frequency;
  if (minimum_frequency == 0)
    minimum_frequency = device.minimum_frequency;
  if (maximum_frequency == 0)
    maximum_frequency = device.maximum_frequency;
  atomic_store_explicit(&minimum_frequency_hz, minimum_frequency,
                        memory_order_relaxed);
  atomic_store_explicit(&maximum_frequency_hz, maximum_frequency,
                        memory_order_relaxed);
  uint32_t requested =
      atomic_load_explicit(&requested_frequency_hz, memory_order_acquire);
  if ((minimum_frequency != 0 && requested < minimum_frequency) ||
      (maximum_frequency != 0 && requested > maximum_frequency)) {
    ESP_LOGW(TAG,
             "requested center=%u outside server range=%u..%u; restoring "
             "build default=%u",
             requested, minimum_frequency, maximum_frequency,
             (unsigned)DREAM_LIVE_SPYSERVER_FREQUENCY);
    requested = DREAM_LIVE_SPYSERVER_FREQUENCY;
    atomic_store_explicit(&requested_frequency_hz, requested,
                          memory_order_release);
  }

  const uint32_t settings[][2] = {
      {SPY_SETTING_STREAMING_MODE, SPY_STREAM_TYPE_IQ},
      {SPY_SETTING_IQ_DIGITAL_GAIN, 0},
      {SPY_SETTING_IQ_FORMAT, SPY_STREAM_FORMAT_INT16},
      {SPY_SETTING_IQ_FREQUENCY, requested},
      {SPY_SETTING_IQ_DECIMATION, DREAM_LIVE_SPYSERVER_DECIMATION_STAGE},
      {SPY_SETTING_GAIN, CONFIG_DREAM_SPYSERVER_GAIN},
      {SPY_SETTING_STREAMING_ENABLED, 1},
  };
  for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i) {
    if (send_setting(fd, settings[i][0], settings[i][1]) != 0) {
      close(fd);
      return -5;
    }
  }
  const uint32_t iq_rate =
      device.maximum_sample_rate >> DREAM_LIVE_SPYSERVER_DECIMATION_STAGE;
  if (iq_rate != DREAM_LIVE_SIGNAL_RATE) {
    ESP_LOGE(TAG, "server rate mismatch: expected=%u actual=%u",
             (unsigned)DREAM_LIVE_SIGNAL_RATE, (unsigned)iq_rate);
    close(fd);
    return -8;
  }
  dream_q15_mixer *mixer = heap_caps_aligned_calloc(
      16, 1, sizeof(*mixer), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (mixer == NULL ||
      dream_q15_mixer_init(mixer, iq_rate, CONFIG_DREAM_FRONTEND_OFFSET_HZ,
                           CONFIG_DREAM_FRONTEND_GAIN_SHIFT) != 0) {
    heap_caps_free(mixer);
    close(fd);
    return -6;
  }
  atomic_store_explicit(&active_frequency_hz, requested, memory_order_release);
  ESP_LOGI(TAG,
           "streaming server-decimated %uk S16 -> Q15 mix %+d Hz -> %uk "
           "S16 shift=%d",
           iq_rate / 1000, CONFIG_DREAM_FRONTEND_OFFSET_HZ,
           iq_rate / 1000,
           CONFIG_DREAM_FRONTEND_GAIN_SHIFT);
  const int rc = receive_iq(fd, output, mixer, report);
  dream_q15_report mixer_report;
  dream_q15_mixer_get_report(mixer, &mixer_report);
  report->saturated_samples = mixer_report.saturated_samples;
  heap_caps_free(mixer);
  (void)send_setting(fd, SPY_SETTING_STREAMING_ENABLED, 0);
  shutdown(fd, SHUT_RDWR);
  close(fd);
  atomic_store_explicit(&active_frequency_hz, 0, memory_order_release);
  return rc;
}

void spyserver_stream_forever(StreamBufferHandle_t output,
                              spyserver_stream_report *report) {
  if (output == NULL || report == NULL)
    vTaskDelete(NULL);
  memset(report, 0, sizeof(*report));
  for (;;) {
    const int rc = stream_once(output, report);
    ++report->reconnects;
    ESP_LOGW(TAG, "stream ended rc=%d; reconnect=%llu in 1 second", rc,
             (unsigned long long)report->reconnects);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
