#include <verilated.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <vector>

#include "Vdrm_equalizer_q8.h"

namespace {
constexpr size_t kHeaderBytes = 32;
uint16_t get16(const uint8_t *p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }
uint32_t get32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | p[3];
}
void put16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = UINT32_C(0xffffffff);
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & uint32_t(-int32_t(crc & 1)));
  }
  return ~crc;
}
float getFloat(const uint8_t *p) {
  const uint32_t bits = get32(p); float value;
  std::memcpy(&value, &bits, sizeof(value)); return value;
}
void putFloat(uint8_t *p, float value) {
  uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); put32(p, bits);
}

struct Frame {
  std::array<uint8_t, kHeaderBytes> header{};
  uint8_t encoding = 0, mode = 0, occupancy = 0;
  int16_t side = 0;
  std::vector<double> i, q, channel;
};

bool readFrames(const char *path, std::vector<Frame> &frames) {
  std::ifstream input(path, std::ios::binary);
  if (!input) { std::perror(path); return false; }
  while (true) {
    Frame frame;
    input.read(reinterpret_cast<char *>(frame.header.data()), frame.header.size());
    if (input.gcount() == 0) break;
    const auto &h = frame.header;
    if (input.gcount() != std::streamsize(h.size()) ||
        std::memcmp(h.data(), "DOFM", 4) != 0 || h[4] != 1 ||
        get16(h.data() + 6) != kHeaderBytes ||
        crc32(h.data(), 28) != get32(h.data() + 28)) return false;
    const uint16_t count = get16(h.data() + 16);
    const uint16_t bytes = get16(h.data() + 22);
    frame.encoding = h[5]; frame.mode = h[18]; frame.occupancy = h[19];
    frame.side = int16_t(get16(h.data() + 20));
    const size_t itemBytes = frame.encoding == 2 ? 12 :
                             frame.encoding == 5 ? 8 : 4;
    if (bytes != count * itemBytes) return false;
    std::vector<uint8_t> payload(bytes);
    input.read(reinterpret_cast<char *>(payload.data()), payload.size());
    if (input.gcount() != std::streamsize(payload.size()) ||
        crc32(payload.data(), payload.size()) != get32(h.data() + 24)) return false;
    frame.i.resize(count); frame.q.resize(count); frame.channel.resize(count);
    for (size_t n = 0; n < count; ++n) {
      if (frame.encoding == 2) {
        frame.i[n] = getFloat(payload.data() + 12 * n);
        frame.q[n] = getFloat(payload.data() + 12 * n + 4);
        frame.channel[n] = getFloat(payload.data() + 12 * n + 8);
      } else if (frame.encoding == 5) {
        frame.i[n] = getFloat(payload.data() + 8 * n);
        frame.q[n] = getFloat(payload.data() + 8 * n + 4);
      } else {
        frame.i[n] = int16_t(get16(payload.data() + 4 * n));
        frame.q[n] = int16_t(get16(payload.data() + 4 * n + 2));
      }
    }
    frames.push_back(std::move(frame));
  }
  return !frames.empty();
}

void tick(Vdrm_equalizer_q8 &dut) { dut.clk = 0; dut.eval(); dut.clk = 1; dut.eval(); }
int16_t expectedQ8(double value) {
  long result = std::lround(value * 256.0);
  return int16_t(std::clamp<long>(result, INT16_MIN, INT16_MAX));
}
uint16_t expectedUQ8(double value) {
  long result = std::lround(value * 256.0);
  return uint16_t(std::clamp<long>(result, 0, UINT16_MAX));
}
int32_t channelQ7(double value) {
  long result = std::lround(value * 128.0);
  return int32_t(std::clamp<long>(result, -131072, 131071));
}

bool writeCandidate(const char *path, const std::vector<Frame> &reference,
                    const std::vector<std::vector<std::array<uint16_t, 3>>> &got) {
  std::ofstream output(path, std::ios::binary);
  if (!output) { std::perror(path); return false; }
  for (size_t f = 0; f < reference.size(); ++f) {
    auto h = reference[f].header;
    const size_t count = got[f].size();
    std::vector<uint8_t> payload(count * 12);
    for (size_t n = 0; n < count; ++n) {
      putFloat(payload.data() + 12 * n,
               float(int16_t(got[f][n][0])) / 256.0f);
      putFloat(payload.data() + 12 * n + 4,
               float(int16_t(got[f][n][1])) / 256.0f);
      putFloat(payload.data() + 12 * n + 8, float(got[f][n][2]) / 256.0f);
    }
    h[5] = 2; put16(h.data() + 22, uint16_t(payload.size()));
    put32(h.data() + 24, crc32(payload.data(), payload.size()));
    put32(h.data() + 28, crc32(h.data(), 28));
    output.write(reinterpret_cast<const char *>(h.data()), h.size());
    output.write(reinterpret_cast<const char *>(payload.data()), payload.size());
  }
  return bool(output);
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  if (argc != 4 && argc != 5) {
    std::fprintf(stderr, "usage: %s delayed.frames channel.frames equalized.frames [candidate.frames]\n", argv[0]);
    return 2;
  }
  std::vector<Frame> received, channel, expected;
  if (!readFrames(argv[1], received) || !readFrames(argv[2], channel) ||
      !readFrames(argv[3], expected) || received.size() != channel.size() ||
      received.size() != expected.size()) {
    std::fprintf(stderr, "cannot load aligned equalizer oracle frames\n"); return 2;
  }

  Vdrm_equalizer_q8 dut;
  dut.reset_n = 0; dut.in_valid = 0; dut.out_ready = 1;
  for (unsigned n = 0; n < 4; ++n) tick(dut);
  dut.reset_n = 1;

  uint64_t cycles = 0, absSignalError = 0, absChannelError = 0;
  size_t cells = 0, signalOver2 = 0, signalOver8 = 0, channelOver256 = 0;
  unsigned worstSignal = 0, worstChannel = 0;
  std::vector<std::vector<std::array<uint16_t, 3>>> candidate(expected.size());
  for (size_t f = 0; f < expected.size(); ++f) {
    const size_t count = expected[f].i.size();
    if (received[f].encoding != 1 || channel[f].encoding != 5 ||
        expected[f].encoding != 2 || received[f].i.size() != count ||
        channel[f].i.size() != count || received[f].mode != expected[f].mode ||
        channel[f].mode != expected[f].mode || received[f].side != expected[f].side ||
        channel[f].side != expected[f].side) {
      std::fprintf(stderr, "oracle metadata mismatch at frame %zu\n", f); return 1;
    }
    candidate[f].reserve(count);
    for (size_t n = 0; n < count; ++n) {
      dut.received_i = uint16_t(int16_t(received[f].i[n]));
      dut.received_q = uint16_t(int16_t(received[f].q[n]));
      dut.channel_i_q7 = uint32_t(channelQ7(channel[f].i[n])) & 0x3ffffU;
      dut.channel_q_q7 = uint32_t(channelQ7(channel[f].q[n])) & 0x3ffffU;
      dut.carrier = n; dut.in_valid = 1;
      while (true) {
        dut.eval(); const bool ready = dut.in_ready; tick(dut); ++cycles;
        if (ready) break;
      }
      dut.in_valid = 0;
      while (true) {
        dut.out_ready = cycles % 31 != 9;
        dut.eval();
        const bool take = dut.out_valid && dut.out_ready;
        const int16_t gotI = int16_t(dut.signal_i_q8);
        const int16_t gotQ = int16_t(dut.signal_q_q8);
        const uint16_t gotC = dut.channel_mag_q8;
        const unsigned gotCarrier = dut.out_carrier;
        tick(dut); ++cycles;
        if (!take) continue;
        if (gotCarrier != n) { std::fprintf(stderr, "carrier mismatch\n"); return 1; }
        candidate[f].push_back({uint16_t(gotI), uint16_t(gotQ), gotC});
        const int16_t expI = expectedQ8(expected[f].i[n]);
        const int16_t expQ = expectedQ8(expected[f].q[n]);
        const uint16_t expC = expectedUQ8(expected[f].channel[n]);
        const unsigned ei = unsigned(std::abs(int(gotI) - int(expI)));
        const unsigned eq = unsigned(std::abs(int(gotQ) - int(expQ)));
        const unsigned ec = unsigned(std::abs(int(gotC) - int(expC)));
        worstSignal = std::max({worstSignal, ei, eq}); worstChannel = std::max(worstChannel, ec);
        absSignalError += ei + eq; absChannelError += ec;
        signalOver2 += (ei > 2) + (eq > 2); signalOver8 += (ei > 8) + (eq > 8);
        channelOver256 += ec > 256; ++cells;
        break;
      }
    }
  }
  if (argc == 5 && !writeCandidate(argv[4], expected, candidate)) return 2;
  std::printf("verilator-equalizer-q8 frames=%zu cells=%zu cycles=%llu "
              "signal-mae-lsb=%.3f signal-worst-lsb=%u over2=%zu over8=%zu "
              "channel-mae-lsb=%.3f channel-worst-lsb=%u over256=%zu "
              "channel-tolerance=4 verdict=%s\n",
              expected.size(), cells, static_cast<unsigned long long>(cycles),
              double(absSignalError) / (2.0 * cells), worstSignal, signalOver2,
              signalOver8, double(absChannelError) / cells, worstChannel,
              channelOver256,
              (double(absSignalError) / (2.0 * cells) <= 3.0 &&
               worstChannel <= 4 && channelOver256 == 0) ? "PASS" : "FAIL");
  return (double(absSignalError) / (2.0 * cells) <= 3.0 &&
          worstChannel <= 4 && channelOver256 == 0) ? 0 : 1;
}
