#include "ofdm_sender.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <netdb.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ofdm_wire.h"

namespace {

int socket_fd = -1;
bool capture_file = false;
uint32_t sequence_number = 0;
bool announced_disabled = false;

enum class SplitStage {
  Prefft,
  Ofdm,
  Synced,
  TimePilots,
  TimePilotsFloat,
  WienerCoefficients,
  Delayed,
  Channel,
  ChannelFloat,
  Equalized
};

SplitStage selected_stage() {
  static const SplitStage stage = [] {
    const char *value = std::getenv("DREAM_SPLIT_STAGE");
    if (value != nullptr && std::strcmp(value, "prefft") == 0)
      return SplitStage::Prefft;
    if (value != nullptr && std::strcmp(value, "ofdm") == 0)
      return SplitStage::Ofdm;
    if (value != nullptr && std::strcmp(value, "synced") == 0)
      return SplitStage::Synced;
    if (value != nullptr && std::strcmp(value, "timepilots") == 0)
      return SplitStage::TimePilots;
    if (value != nullptr && std::strcmp(value, "timepilotsfloat") == 0)
      return SplitStage::TimePilotsFloat;
    if (value != nullptr && std::strcmp(value, "wienercoeff") == 0)
      return SplitStage::WienerCoefficients;
    if (value != nullptr && std::strcmp(value, "delayed") == 0)
      return SplitStage::Delayed;
    if (value != nullptr && std::strcmp(value, "channel") == 0)
      return SplitStage::Channel;
    if (value != nullptr && std::strcmp(value, "channelfloat") == 0)
      return SplitStage::ChannelFloat;
    return SplitStage::Equalized;
  }();
  return stage;
}

void close_socket() {
  if (socket_fd >= 0)
    close(socket_fd);
  socket_fd = -1;
  capture_file = false;
}

bool connect_target() {
  const char *capture = std::getenv("DREAM_SPLIT_CAPTURE");
  if (capture != nullptr && *capture != '\0') {
    socket_fd = open(capture, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (socket_fd < 0) {
      std::fprintf(stderr, "split-ofdm: cannot open capture %s: %s\n", capture,
                   std::strerror(errno));
      return false;
    }
    capture_file = true;
    sequence_number = 0;
    const char *kind = "F32 equalized-cell";
    if (selected_stage() == SplitStage::Prefft)
      kind = "Q15 pre-FFT";
    else if (selected_stage() == SplitStage::Ofdm)
      kind = "Q15 OFDM";
    else if (selected_stage() == SplitStage::Synced)
      kind = "Q15 synchronized OFDM";
    else if (selected_stage() == SplitStage::TimePilots)
      kind = "Q15 time-interpolated pilots";
    else if (selected_stage() == SplitStage::TimePilotsFloat)
      kind = "F32 time-interpolated pilots";
    else if (selected_stage() == SplitStage::WienerCoefficients)
      kind = "F32 Wiener frequency coefficients";
    else if (selected_stage() == SplitStage::Delayed)
      kind = "Q15 history-aligned received carriers";
    else if (selected_stage() == SplitStage::Channel)
      kind = "Q15 frequency-interpolated channel";
    else if (selected_stage() == SplitStage::ChannelFloat)
      kind = "F32 frequency-interpolated channel";
    std::fprintf(stderr, "split-ofdm: capturing %s symbols to %s\n", kind,
                 capture);
    return true;
  }
  const char *target = std::getenv("DREAM_SPLIT_TARGET");
  if (target == nullptr || *target == '\0') {
    if (!announced_disabled) {
      std::fprintf(stderr,
                   "split-ofdm: disabled; set DREAM_SPLIT_TARGET=<s3-ip>:7373\n");
      announced_disabled = true;
    }
    return false;
  }

  std::string host(target);
  std::string service = std::to_string(DREAM_OFDM_DEFAULT_PORT);
  const std::string::size_type colon = host.rfind(':');
  if (colon != std::string::npos && host.find(':') == colon) {
    service = host.substr(colon + 1);
    host.resize(colon);
  }
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo *addresses = nullptr;
  const int lookup = getaddrinfo(host.c_str(), service.c_str(), &hints,
                                 &addresses);
  if (lookup != 0) {
    std::fprintf(stderr, "split-ofdm: cannot resolve %s: %s\n", host.c_str(),
                 gai_strerror(lookup));
    return false;
  }
  for (addrinfo *address = addresses; address != nullptr;
       address = address->ai_next) {
    const int candidate = socket(address->ai_family, address->ai_socktype,
                                 address->ai_protocol);
    if (candidate < 0)
      continue;
    int one = 1;
    setsockopt(candidate, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(candidate, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    if (connect(candidate, address->ai_addr, address->ai_addrlen) == 0) {
      socket_fd = candidate;
      break;
    }
    close(candidate);
  }
  freeaddrinfo(addresses);
  if (socket_fd < 0) {
    std::fprintf(stderr, "split-ofdm: connect to %s:%s failed: %s\n",
                 host.c_str(), service.c_str(), std::strerror(errno));
    return false;
  }
  const char *kind = "F32 equalized-cell";
  if (selected_stage() == SplitStage::Prefft)
    kind = "Q15 pre-FFT";
  else if (selected_stage() == SplitStage::Ofdm)
    kind = "Q15 OFDM";
  else if (selected_stage() == SplitStage::Synced)
    kind = "Q15 synchronized OFDM";
  else if (selected_stage() == SplitStage::TimePilots)
    kind = "Q15 time-interpolated pilots";
  else if (selected_stage() == SplitStage::TimePilotsFloat)
    kind = "F32 time-interpolated pilots";
  else if (selected_stage() == SplitStage::WienerCoefficients)
    kind = "F32 Wiener frequency coefficients";
  else if (selected_stage() == SplitStage::Delayed)
    kind = "Q15 history-aligned received carriers";
  else if (selected_stage() == SplitStage::Channel)
    kind = "Q15 frequency-interpolated channel";
  else if (selected_stage() == SplitStage::ChannelFloat)
    kind = "F32 frequency-interpolated channel";
  std::fprintf(stderr, "split-ofdm: streaming %s symbols to %s:%s\n", kind,
               host.c_str(), service.c_str());
  sequence_number = 0;
  return true;
}

bool send_all(const uint8_t *data, size_t size) {
  while (size != 0) {
    if (capture_file) {
      const ssize_t written = write(socket_fd, data, size);
      if (written > 0) {
        data += written;
        size -= static_cast<size_t>(written);
        continue;
      }
      if (written < 0 && errno == EINTR)
        continue;
      return false;
    }
#ifdef MSG_NOSIGNAL
    const ssize_t sent = send(socket_fd, data, size, MSG_NOSIGNAL);
#else
    const ssize_t sent = send(socket_fd, data, size, 0);
#endif
    if (sent > 0) {
      data += sent;
      size -= static_cast<size_t>(sent);
      continue;
    }
    if (sent < 0 && errno == EINTR)
      continue;
    return false;
  }
  return true;
}

int16_t q15(const _REAL value) {
  const long rounded = std::lround(value);
  return static_cast<int16_t>(
      std::max<long>(INT16_MIN, std::min<long>(INT16_MAX, rounded)));
}

bool emit_payload(const std::vector<uint8_t> &payload, uint8_t format,
                  int item_count, int sample_rate, int robustness_mode,
                  int spectrum_occupancy, int side_information) {
  if (socket_fd < 0 && !connect_target())
    return false;

  uint8_t header[DREAM_OFDM_HEADER_BYTES]{};
  std::memcpy(header, DREAM_OFDM_MAGIC, sizeof(DREAM_OFDM_MAGIC));
  header[4] = DREAM_OFDM_WIRE_VERSION;
  header[5] = format;
  dream_ofdm_put_u16(header + 6, DREAM_OFDM_HEADER_BYTES);
  dream_ofdm_put_u32(header + 8, sequence_number++);
  dream_ofdm_put_u32(header + 12, static_cast<uint32_t>(sample_rate));
  dream_ofdm_put_u16(header + 16, static_cast<uint16_t>(item_count));
  header[18] = static_cast<uint8_t>(robustness_mode);
  header[19] = static_cast<uint8_t>(spectrum_occupancy);
  dream_ofdm_put_u16(header + 20, static_cast<uint16_t>(side_information));
  dream_ofdm_put_u16(header + 22, static_cast<uint16_t>(payload.size()));
  dream_ofdm_put_u32(header + 24,
                     dream_ofdm_crc32(payload.data(), payload.size()));
  dream_ofdm_put_u32(header + 28, dream_ofdm_crc32(header, 28));

  if (send_all(header, sizeof(header)) &&
      send_all(payload.data(), payload.size())) {
    if (capture_file) {
      const char *limit_text = std::getenv("DREAM_SPLIT_CAPTURE_FRAMES");
      if (limit_text != nullptr && *limit_text != '\0') {
        const unsigned long limit = std::strtoul(limit_text, nullptr, 10);
        if (limit != 0 && sequence_number >= limit) {
          close_socket();
          std::exit(EXIT_SUCCESS);
        }
      }
    }
    return true;
  }
  std::fprintf(stderr, "split-ofdm: S3 connection lost: %s\n",
               std::strerror(errno));
  close_socket();
  return false;
}

}  // namespace

void dream_split_ofdm_host_emit(const _COMPLEX *carriers, int carrier_count,
                                int sample_rate, int robustness_mode,
                                int spectrum_occupancy, int time_correction) {
  if (selected_stage() != SplitStage::Ofdm)
    return;
  if (carriers == nullptr || carrier_count <= 0 ||
      carrier_count > DREAM_OFDM_MAX_CARRIERS)
    return;

  std::vector<uint8_t> payload(static_cast<size_t>(carrier_count) * 4);
  for (int i = 0; i < carrier_count; ++i) {
    dream_ofdm_put_u16(&payload[4 * i], static_cast<uint16_t>(q15(carriers[i].real())));
    dream_ofdm_put_u16(&payload[4 * i + 2],
                       static_cast<uint16_t>(q15(carriers[i].imag())));
  }

  emit_payload(payload, DREAM_SPLIT_FORMAT_Q15_OFDM, carrier_count,
               sample_rate, robustness_mode, spectrum_occupancy,
               time_correction);
}

void dream_split_prefft_host_emit(const _COMPLEX *samples, int sample_count,
                                  int sample_rate, int robustness_mode,
                                  int spectrum_occupancy,
                                  int time_correction) {
  if (selected_stage() != SplitStage::Prefft)
    return;
  if (samples == nullptr || sample_count <= 0 ||
      sample_count > DREAM_OFDM_MAX_CARRIERS)
    return;

  std::vector<uint8_t> payload(static_cast<size_t>(sample_count) * 4);
  for (int i = 0; i < sample_count; ++i) {
    dream_ofdm_put_u16(&payload[4 * i],
                       static_cast<uint16_t>(q15(samples[i].real())));
    dream_ofdm_put_u16(&payload[4 * i + 2],
                       static_cast<uint16_t>(q15(samples[i].imag())));
  }
  emit_payload(payload, DREAM_SPLIT_FORMAT_Q15_PREFFT, sample_count,
               sample_rate, robustness_mode, spectrum_occupancy,
               time_correction);
}

static void emit_q15_complex_stage(SplitStage required,
                                   const _COMPLEX *values, int value_count,
                                   int sample_rate, int robustness_mode,
                                   int spectrum_occupancy,
                                   int side_information) {
  if (selected_stage() != required || values == nullptr || value_count <= 0 ||
      value_count > DREAM_OFDM_MAX_CARRIERS)
    return;
  std::vector<uint8_t> payload(static_cast<size_t>(value_count) * 4);
  for (int i = 0; i < value_count; ++i) {
    dream_ofdm_put_u16(&payload[4 * i],
                       static_cast<uint16_t>(q15(values[i].real())));
    dream_ofdm_put_u16(&payload[4 * i + 2],
                       static_cast<uint16_t>(q15(values[i].imag())));
  }
  emit_payload(payload, DREAM_SPLIT_FORMAT_Q15_OFDM, value_count, sample_rate,
               robustness_mode, spectrum_occupancy, side_information);
}

void dream_split_synced_host_emit(const _COMPLEX *carriers, int carrier_count,
                                  int sample_rate, int robustness_mode,
                                  int spectrum_occupancy, int symbol_id) {
  emit_q15_complex_stage(SplitStage::Synced, carriers, carrier_count,
                         sample_rate, robustness_mode, spectrum_occupancy,
                         symbol_id);
}

void dream_split_timepilots_host_emit(const _COMPLEX *pilots, int pilot_count,
                                      int sample_rate, int robustness_mode,
                                      int spectrum_occupancy, int symbol_id) {
  emit_q15_complex_stage(SplitStage::TimePilots, pilots, pilot_count,
                         sample_rate, robustness_mode, spectrum_occupancy,
                         symbol_id);
}

void dream_split_timepilotsfloat_host_emit(const _COMPLEX *pilots,
                                           int pilot_count, int sample_rate,
                                           int robustness_mode,
                                           int spectrum_occupancy,
                                           int symbol_id) {
  if (selected_stage() != SplitStage::TimePilotsFloat || pilots == nullptr ||
      pilot_count <= 0 || pilot_count > DREAM_OFDM_MAX_CARRIERS)
    return;
  std::vector<uint8_t> payload(static_cast<size_t>(pilot_count) * 8);
  for (int i = 0; i < pilot_count; ++i) {
    dream_ofdm_put_f32(&payload[8 * i], static_cast<float>(pilots[i].real()));
    dream_ofdm_put_f32(&payload[8 * i + 4], static_cast<float>(pilots[i].imag()));
  }
  emit_payload(payload, DREAM_SPLIT_FORMAT_F32_COMPLEX, pilot_count,
               sample_rate, robustness_mode, spectrum_occupancy, symbol_id);
}

void dream_split_channel_host_emit(const _COMPLEX *channel, int carrier_count,
                                   int sample_rate, int robustness_mode,
                                   int spectrum_occupancy, int symbol_id) {
  emit_q15_complex_stage(SplitStage::Channel, channel, carrier_count,
                         sample_rate, robustness_mode, spectrum_occupancy,
                         symbol_id);
}

void dream_split_channelfloat_host_emit(const _COMPLEX *channel,
                                        int carrier_count, int sample_rate,
                                        int robustness_mode,
                                        int spectrum_occupancy,
                                        int symbol_id) {
  if (selected_stage() != SplitStage::ChannelFloat || channel == nullptr ||
      carrier_count <= 0 || carrier_count > DREAM_OFDM_MAX_CARRIERS)
    return;
  std::vector<uint8_t> payload(static_cast<size_t>(carrier_count) * 8);
  for (int i = 0; i < carrier_count; ++i) {
    dream_ofdm_put_f32(&payload[8 * i], static_cast<float>(channel[i].real()));
    dream_ofdm_put_f32(&payload[8 * i + 4], static_cast<float>(channel[i].imag()));
  }
  emit_payload(payload, DREAM_SPLIT_FORMAT_F32_COMPLEX, carrier_count,
               sample_rate, robustness_mode, spectrum_occupancy, symbol_id);
}

void dream_split_delayed_host_emit(const _COMPLEX *carriers, int carrier_count,
                                   int sample_rate, int robustness_mode,
                                   int spectrum_occupancy, int symbol_id) {
  emit_q15_complex_stage(SplitStage::Delayed, carriers, carrier_count,
                         sample_rate, robustness_mode, spectrum_occupancy,
                         symbol_id);
}

void dream_split_wienercoeff_host_emit(const _COMPLEX *coefficients,
                                       int carrier_count, int tap_count,
                                       int sample_rate, int robustness_mode,
                                       int spectrum_occupancy, int symbol_id) {
  if (selected_stage() != SplitStage::WienerCoefficients ||
      coefficients == nullptr || carrier_count <= 0 || tap_count <= 0)
    return;
  const int coefficient_count = carrier_count * tap_count;
  /* Oracle/control captures may carry a full coefficient matrix. Unlike the
     live data-cell path this is not bounded by the receiver carrier buffer. */
  if (coefficient_count > UINT16_MAX / 8)
    return;
  std::vector<uint8_t> payload(static_cast<size_t>(coefficient_count) * 8);
  for (int i = 0; i < coefficient_count; ++i) {
    dream_ofdm_put_f32(&payload[8 * i],
                       static_cast<float>(coefficients[i].real()));
    dream_ofdm_put_f32(&payload[8 * i + 4],
                       static_cast<float>(coefficients[i].imag()));
  }
  /* The high byte carries the tap count; the low byte is the signed symbol. */
  const int side_information = (tap_count << 8) | (symbol_id & 0xff);
  emit_payload(payload, DREAM_SPLIT_FORMAT_F32_COMPLEX, coefficient_count,
               sample_rate, robustness_mode, spectrum_occupancy,
               side_information);
}

void dream_split_equalized_host_emit(const CEquSig *cells, int cell_count,
                                     int sample_rate, int robustness_mode,
                                     int spectrum_occupancy, int symbol_id) {
  if (selected_stage() != SplitStage::Equalized)
    return;
  if (cells == nullptr || cell_count <= 0 ||
      cell_count > DREAM_OFDM_MAX_CARRIERS)
    return;

  std::vector<uint8_t> payload(static_cast<size_t>(cell_count) *
                               DREAM_EQUALIZED_CELL_BYTES);
  for (int i = 0; i < cell_count; ++i) {
    uint8_t *cell = &payload[static_cast<size_t>(i) *
                             DREAM_EQUALIZED_CELL_BYTES];
    dream_ofdm_put_f32(cell, static_cast<float>(cells[i].cSig.real()));
    dream_ofdm_put_f32(cell + 4, static_cast<float>(cells[i].cSig.imag()));
    dream_ofdm_put_f32(cell + 8, static_cast<float>(cells[i].rChan));
  }
  emit_payload(payload, DREAM_SPLIT_FORMAT_F32_EQUALIZED, cell_count,
               sample_rate, robustness_mode, spectrum_occupancy, symbol_id);
}
