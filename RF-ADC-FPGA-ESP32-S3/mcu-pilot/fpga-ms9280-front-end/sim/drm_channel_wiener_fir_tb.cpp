#include <verilated.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Vdrm_channel_wiener_fir_q15.h"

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
  const uint32_t bits = get32(p);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}
void putFloat(uint8_t *p, float value) {
  uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); put32(p, bits);
}

struct Frame {
  std::array<uint8_t, kHeaderBytes> header{};
  uint8_t encoding = 0, mode = 0, occupancy = 0;
  int16_t side = 0;
  std::vector<double> values;
};

bool readFrames(const char *path, std::vector<Frame> &frames) {
  std::ifstream input(path, std::ios::binary);
  if (!input) { std::perror(path); return false; }
  while (true) {
    Frame frame;
    auto &h = frame.header;
    input.read(reinterpret_cast<char *>(h.data()), h.size());
    if (input.gcount() == 0) break;
    if (input.gcount() != std::streamsize(h.size()) ||
        std::memcmp(h.data(), "DOFM", 4) != 0 || h[4] != 1 ||
        get16(h.data() + 6) != kHeaderBytes ||
        crc32(h.data(), 28) != get32(h.data() + 28)) return false;
    const uint16_t count = get16(h.data() + 16);
    const uint16_t bytes = get16(h.data() + 22);
    const size_t itemBytes = h[5] == 5 ? 8 : 4;
    if (bytes != count * itemBytes) return false;
    std::vector<uint8_t> payload(bytes);
    input.read(reinterpret_cast<char *>(payload.data()), payload.size());
    if (input.gcount() != std::streamsize(payload.size()) ||
        crc32(payload.data(), payload.size()) != get32(h.data() + 24)) return false;
    frame.encoding = h[5]; frame.mode = h[18]; frame.occupancy = h[19];
    frame.side = int16_t(get16(h.data() + 20));
    frame.values.resize(size_t(count) * 2);
    for (size_t i = 0; i < count; ++i) {
      if (frame.encoding == 5) {
        frame.values[2 * i] = getFloat(payload.data() + 8 * i);
        frame.values[2 * i + 1] = getFloat(payload.data() + 8 * i + 4);
      } else {
        frame.values[2 * i] = int16_t(get16(payload.data() + 4 * i));
        frame.values[2 * i + 1] = int16_t(get16(payload.data() + 4 * i + 2));
      }
    }
    frames.push_back(std::move(frame));
  }
  return !frames.empty();
}

bool writeCandidate(
    const char *path, const std::vector<Frame> &reference,
    const std::vector<std::vector<std::array<int32_t, 2>>> &got) {
  std::ofstream output(path, std::ios::binary);
  if (!output) { std::perror(path); return false; }
  for (size_t f = 0; f < reference.size(); ++f) {
    auto h = reference[f].header;
    const size_t count = got[f].size();
    std::vector<uint8_t> payload(count * 8);
    for (size_t n = 0; n < count; ++n) {
      putFloat(payload.data() + 8 * n, float(got[f][n][0]) / 128.0f);
      putFloat(payload.data() + 8 * n + 4, float(got[f][n][1]) / 128.0f);
    }
    h[5] = 5;
    put16(h.data() + 16, uint16_t(count));
    put16(h.data() + 22, uint16_t(payload.size()));
    put32(h.data() + 24, crc32(payload.data(), payload.size()));
    put32(h.data() + 28, crc32(h.data(), 28));
    output.write(reinterpret_cast<const char *>(h.data()), h.size());
    output.write(reinterpret_cast<const char *>(payload.data()), payload.size());
  }
  return bool(output);
}

void tick(Vdrm_channel_wiener_fir_q15 &dut) {
  dut.clk = 0; dut.eval(); dut.clk = 1; dut.eval();
}
int16_t q14(double value, size_t &saturations) {
  long v = std::lround(value * 16384.0);
  if (v < INT16_MIN) { v = INT16_MIN; ++saturations; }
  if (v > INT16_MAX) { v = INT16_MAX; ++saturations; }
  return int16_t(v);
}
int32_t q7(double value, size_t &saturations) {
  long v = std::lround(value * 128.0);
  if (v < -131072) { v = -131072; ++saturations; }
  if (v > 131071) { v = 131071; ++saturations; }
  return int32_t(v);
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  if (argc != 5 && argc != 6) {
    std::fprintf(stderr, "usage: %s timepilots.frames wienercoeff.frames channel.frames channelfloat.frames [candidate.frames]\n", argv[0]);
    return 2;
  }
  std::vector<Frame> pilots, coefficients, channels, channelsFloat;
  if (!readFrames(argv[1], pilots) || !readFrames(argv[2], coefficients) ||
      !readFrames(argv[3], channels) || !readFrames(argv[4], channelsFloat) ||
      pilots.size() != coefficients.size() || pilots.size() != channels.size() ||
      pilots.size() != channelsFloat.size()) {
    std::fprintf(stderr, "cannot load aligned Wiener oracle frames\n");
    return 2;
  }

  Vdrm_channel_wiener_fir_q15 dut;
  dut.reset_n = 0; dut.cfg_valid = 0; dut.coeff_valid = 0;
  dut.pilot_valid = 0; dut.start = 0; dut.out_ready = 1;
  for (unsigned i = 0; i < 4; ++i) tick(dut);
  dut.reset_n = 1;

  uint64_t cycles = 0;
  size_t components = 0, mismatches = 0, q7Mismatches = 0, saturations = 0;
  unsigned worst = 0, q7Worst = 0;
  std::vector<std::vector<std::array<int32_t, 2>>> candidate(pilots.size());
  for (size_t frameIndex = 0; frameIndex < pilots.size(); ++frameIndex) {
    const Frame &p = pilots[frameIndex], &c = coefficients[frameIndex];
    const Frame &e = channels[frameIndex], &ef = channelsFloat[frameIndex];
    const unsigned taps = uint16_t(c.side) >> 8;
    const int symbol = int8_t(uint16_t(c.side) & 0xff);
    const size_t pilotCount = p.values.size() / 2;
    const size_t carrierCount = e.values.size() / 2;
    candidate[frameIndex].reserve(carrierCount);
    if (p.encoding != 5 || c.encoding != 5 || e.encoding != 1 ||
        p.mode != c.mode || p.mode != e.mode || p.occupancy != c.occupancy ||
        p.occupancy != e.occupancy || p.side != e.side || p.side != symbol ||
        ef.encoding != 5 || ef.values.size() / 2 != carrierCount ||
        c.values.size() / 2 != carrierCount * taps) {
      std::fprintf(stderr, "oracle metadata mismatch at frame %zu\n", frameIndex);
      return EXIT_FAILURE;
    }

    dut.cfg_carrier_count = carrierCount;
    dut.cfg_pilot_count = pilotCount;
    dut.cfg_tap_count = taps;
    dut.cfg_valid = 1;
    while (true) {
      dut.eval(); const bool ready = dut.cfg_ready; tick(dut); ++cycles;
      if (ready) break;
    }
    dut.cfg_valid = 0;

    for (size_t i = 0; i < carrierCount * taps; ++i) {
      dut.coeff_i = uint16_t(q14(c.values[2 * i], saturations));
      dut.coeff_q = uint16_t(q14(c.values[2 * i + 1], saturations));
      dut.coeff_last = i + 1 == carrierCount * taps;
      dut.coeff_valid = 1;
      while (true) {
        dut.eval(); const bool ready = dut.coeff_ready; tick(dut); ++cycles;
        if (ready) break;
      }
    }
    dut.coeff_valid = 0; dut.coeff_last = 0;
    for (size_t i = 0; i < pilotCount; ++i) {
      dut.pilot_i_q7 = uint32_t(q7(p.values[2 * i], saturations)) & 0x3ffffU;
      dut.pilot_q_q7 = uint32_t(q7(p.values[2 * i + 1], saturations)) & 0x3ffffU;
      dut.pilot_last = i + 1 == pilotCount;
      dut.pilot_valid = 1;
      while (true) {
        dut.eval(); const bool ready = dut.pilot_ready; tick(dut); ++cycles;
        if (ready) break;
      }
    }
    dut.pilot_valid = 0; dut.pilot_last = 0;
    dut.start = 1;
    while (true) {
      dut.eval(); const bool ready = dut.start_ready; tick(dut); ++cycles;
      if (ready) break;
    }
    dut.start = 0;

    size_t received = 0;
    while (received < carrierCount && cycles < UINT64_C(30000000)) {
      dut.out_ready = cycles % 29 != 11;
      dut.eval();
      const bool take = dut.out_valid && dut.out_ready;
      const unsigned carrier = dut.out_carrier;
      const int16_t gotI = int16_t(dut.out_i), gotQ = int16_t(dut.out_q);
      const int32_t gotI7 = int32_t(dut.out_i_q7 << 14) >> 14;
      const int32_t gotQ7 = int32_t(dut.out_q_q7 << 14) >> 14;
      tick(dut); ++cycles;
      if (!take) continue;
      candidate[frameIndex].push_back({gotI7, gotQ7});
      if (carrier != received) {
        std::fprintf(stderr, "carrier mismatch frame=%zu got=%u expected=%zu\n",
                     frameIndex, carrier, received);
        return EXIT_FAILURE;
      }
      const unsigned errorI = unsigned(std::abs(int(gotI) - int(e.values[2 * received])));
      const unsigned errorQ = unsigned(std::abs(int(gotQ) - int(e.values[2 * received + 1])));
      worst = std::max({worst, errorI, errorQ});
      if (errorI > 2 || errorQ > 2) {
        if (mismatches < 8)
          std::fprintf(stderr, "frame=%zu carrier=%zu expected=(%.0f,%.0f) got=(%d,%d) error=(%u,%u)\n",
                       frameIndex, received, e.values[2 * received],
                       e.values[2 * received + 1], gotI, gotQ, errorI, errorQ);
        ++mismatches;
      }
      const int32_t expI7 = int32_t(std::lround(ef.values[2 * received] * 128.0));
      const int32_t expQ7 = int32_t(std::lround(ef.values[2 * received + 1] * 128.0));
      const unsigned errorI7 = unsigned(std::abs(gotI7 - expI7));
      const unsigned errorQ7 = unsigned(std::abs(gotQ7 - expQ7));
      q7Worst = std::max({q7Worst, errorI7, errorQ7});
      if (errorI7 > 2 || errorQ7 > 2) {
        if (q7Mismatches < 8)
          std::fprintf(stderr, "q7 frame=%zu carrier=%zu expected=(%d,%d) got=(%d,%d) error=(%u,%u)\n",
                       frameIndex, received, expI7, expQ7, gotI7, gotQ7,
                       errorI7, errorQ7);
        ++q7Mismatches;
      }
      components += 2; ++received;
    }
    if (dut.format_error || received != carrierCount) {
      std::fprintf(stderr, "incomplete frame %zu received=%zu format=%u\n",
                   frameIndex, received, dut.format_error);
      return EXIT_FAILURE;
    }
  }
  if (argc == 6 && !writeCandidate(argv[5], channelsFloat, candidate)) return 2;
  const bool pass = mismatches == 0 && q7Mismatches == 0 && saturations == 0;
  std::printf("verilator-channel-wiener frames=%zu components=%zu cycles=%llu "
              "q2.14-saturations=%zu q15-worst-lsb=%u q15-mismatches=%zu "
              "q7-worst-lsb=%u q7-mismatches=%zu q7-tolerance=2 verdict=%s\n",
              pilots.size(), components, static_cast<unsigned long long>(cycles),
              saturations, worst, mismatches, q7Worst, q7Mismatches,
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
