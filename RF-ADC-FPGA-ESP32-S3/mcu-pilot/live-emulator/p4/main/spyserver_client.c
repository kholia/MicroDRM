#include "spyserver_client.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

#include "esp_log.h"
#include "lwip/inet.h"
#include "spyserver_protocol.h"

static const char *TAG = "spy-live";

_Static_assert(sizeof(spy_command_header) == 8, "SpyServer command ABI");
_Static_assert(sizeof(spy_message_header) == 20, "SpyServer message ABI");
_Static_assert(sizeof(spy_device_info) == 48, "SpyServer device ABI");
_Static_assert(sizeof(spy_client_sync) == 36, "SpyServer sync ABI");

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
  for (unsigned message = 0; message < 32 && (!got_device || !got_sync);
       ++message) {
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

static int receive_iq(int fd, uint64_t requested, spy_capture_report *report) {
  uint8_t body[4096];
  bool have_sequence = false;
  while (report->complex_samples < requested) {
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

    if (!have_sequence) {
      report->first_sequence = header.sequence_number;
      have_sequence = true;
    } else if (header.sequence_number != report->last_sequence + 1) {
      report->dropped_messages +=
          header.sequence_number - report->last_sequence - 1;
    }
    report->last_sequence = header.sequence_number;
    ++report->messages;

    while (remaining != 0) {
      const size_t part = remaining > sizeof(body) ? sizeof(body) : remaining;
      if (recv_all(fd, body, part) != 0)
        return -1;
      for (size_t i = 0; i + 3 < part; i += 4) {
        int16_t in_phase;
        int16_t quadrature;
        memcpy(&in_phase, body + i, sizeof(in_phase));
        memcpy(&quadrature, body + i + 2, sizeof(quadrature));
        report->iq_energy +=
            (uint64_t)((int32_t)in_phase * in_phase) +
            (uint64_t)((int32_t)quadrature * quadrature);
        ++report->complex_samples;
      }
      remaining -= (uint32_t)part;
    }
  }
  return 0;
}

int spyserver_capture(const char *host, uint16_t port, uint32_t frequency_hz,
                      uint32_t gain, uint64_t requested_complex_samples,
                      spy_capture_report *report) {
  if (host == NULL || report == NULL || requested_complex_samples == 0)
    return -1;
  memset(report, 0, sizeof(*report));

  const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (fd < 0)
    return -2;
  const struct timeval timeout = {.tv_sec = 10, .tv_usec = 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

  const struct sockaddr_in destination = {
      .sin_family = AF_INET,
      .sin_port = htons(port),
      .sin_addr.s_addr = inet_addr(host),
  };
  ESP_LOGI(TAG, "connecting to %s:%u", host, port);
  if (connect(fd, (const struct sockaddr *)&destination, sizeof(destination)) !=
      0) {
    ESP_LOGE(TAG, "connect failed: errno=%d", errno);
    close(fd);
    return -3;
  }

  static const char client_name[] = "dream-esp32p4";
  uint8_t hello[sizeof(uint32_t) + sizeof(client_name) - 1];
  const uint32_t protocol = SPYSERVER_PROTOCOL_VERSION;
  memcpy(hello, &protocol, sizeof(protocol));
  memcpy(hello + sizeof(protocol), client_name, sizeof(client_name) - 1);
  if (send_command(fd, SPY_CMD_HELLO, hello, sizeof(hello)) != 0) {
    close(fd);
    return -4;
  }

  spy_device_info device = {0};
  spy_client_sync sync = {0};
  int status = receive_capabilities(fd, &device, &sync);
  if (status != 0 || device.device_type == 0 ||
      device.maximum_sample_rate != 192000) {
    ESP_LOGE(TAG, "capability gate failed rc=%d type=%u rate=%u", status,
             device.device_type, device.maximum_sample_rate);
    close(fd);
    return -5;
  }
  ESP_LOGI(TAG, "device type=%u serial=%u rate=%u control=%u", device.device_type,
           device.device_serial, device.maximum_sample_rate, sync.can_control);

  const uint32_t settings[][2] = {
      {SPY_SETTING_STREAMING_MODE, SPY_STREAM_TYPE_IQ},
      {SPY_SETTING_IQ_DIGITAL_GAIN, 0},
      {SPY_SETTING_IQ_FORMAT, SPY_STREAM_FORMAT_INT16},
      {SPY_SETTING_IQ_FREQUENCY, frequency_hz},
      {SPY_SETTING_IQ_DECIMATION, 0},
      {SPY_SETTING_GAIN, gain},
      {SPY_SETTING_STREAMING_ENABLED, 1},
  };
  for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i) {
    if (send_setting(fd, settings[i][0], settings[i][1]) != 0) {
      close(fd);
      return -6;
    }
  }

  status = receive_iq(fd, requested_complex_samples, report);
  (void)send_setting(fd, SPY_SETTING_STREAMING_ENABLED, 0);
  shutdown(fd, SHUT_RDWR);
  close(fd);
  return status;
}

