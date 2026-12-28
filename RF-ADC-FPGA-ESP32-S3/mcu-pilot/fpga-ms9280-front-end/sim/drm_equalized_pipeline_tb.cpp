#include <verilated.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#ifdef DREAM_EQUALIZED_LINK_TB
#include "ofdm_wire.h"
#endif

#ifdef DREAM_EQUALIZED_LINK_TB
#include "Vdrm_equalized_link.h"
using Dut = Vdrm_equalized_link;
#else
#include "Vdrm_equalized_pipeline.h"
using Dut = Vdrm_equalized_pipeline;
#endif

namespace {
constexpr size_t kHeaderBytes = 32;
uint16_t get16(const uint8_t *p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
uint32_t get32(const uint8_t *p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 |
         uint32_t(p[2]) << 8 | p[3];
}
void put16(uint8_t *p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = UINT32_C(0xffffffff);
  for (size_t n = 0; n < size; ++n) {
    crc ^= data[n];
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
  uint32_t sequence = 0;
  std::vector<double> i, q, channel;
};

bool readFrames(const char *path, std::vector<Frame> &frames) {
  std::ifstream input(path, std::ios::binary);
  if (!input) { std::perror(path); return false; }
  while (true) {
    Frame f;
    input.read(reinterpret_cast<char *>(f.header.data()), f.header.size());
    if (input.gcount() == 0) break;
    const auto &h = f.header;
    if (input.gcount() != std::streamsize(h.size()) ||
        std::memcmp(h.data(), "DOFM", 4) || h[4] != 1 ||
        get16(h.data() + 6) != kHeaderBytes ||
        crc32(h.data(), 28) != get32(h.data() + 28)) return false;
    const size_t count = get16(h.data() + 16);
    const size_t bytes = get16(h.data() + 22);
    f.encoding = h[5]; f.sequence = get32(h.data() + 8);
    f.mode = h[18]; f.occupancy = h[19];
    f.side = int16_t(get16(h.data() + 20));
    const size_t itemBytes = f.encoding == 2 ? 12 : f.encoding == 5 ? 8 : 4;
    if (bytes != count * itemBytes) return false;
    std::vector<uint8_t> payload(bytes);
    input.read(reinterpret_cast<char *>(payload.data()), payload.size());
    if (input.gcount() != std::streamsize(payload.size()) ||
        crc32(payload.data(), payload.size()) != get32(h.data() + 24)) return false;
    f.i.resize(count); f.q.resize(count); f.channel.resize(count);
    for (size_t n = 0; n < count; ++n) {
      if (f.encoding == 2) {
        f.i[n] = getFloat(payload.data() + 12 * n);
        f.q[n] = getFloat(payload.data() + 12 * n + 4);
        f.channel[n] = getFloat(payload.data() + 12 * n + 8);
      } else if (f.encoding == 5) {
        f.i[n] = getFloat(payload.data() + 8 * n);
        f.q[n] = getFloat(payload.data() + 8 * n + 4);
      } else {
        f.i[n] = int16_t(get16(payload.data() + 4 * n));
        f.q[n] = int16_t(get16(payload.data() + 4 * n + 2));
      }
    }
    frames.push_back(std::move(f));
  }
  return !frames.empty();
}

void tick(Dut &d) { d.clk = 0; d.eval(); d.clk = 1; d.eval(); }
int16_t q14(double x, size_t &sat) {
  long v = std::lround(x * 16384.0);
  if (v < INT16_MIN) { v = INT16_MIN; ++sat; }
  if (v > INT16_MAX) { v = INT16_MAX; ++sat; }
  return int16_t(v);
}
int32_t q7(double x, size_t &sat) {
  long v = std::lround(x * 128.0);
  if (v < -131072) { v = -131072; ++sat; }
  if (v > 131071) { v = 131071; ++sat; }
  return int32_t(v);
}
int16_t expectedQ8(double x) {
  return int16_t(std::clamp<long>(std::lround(x * 256.0), INT16_MIN, INT16_MAX));
}
uint16_t expectedUQ8(double x) {
  return uint16_t(std::clamp<long>(std::lround(x * 256.0), 0, UINT16_MAX));
}

bool writeCandidate(const char *path, const std::vector<Frame> &reference,
                    const std::vector<std::vector<std::array<uint16_t, 3>>> &got) {
  std::ofstream output(path, std::ios::binary);
  if (!output) { std::perror(path); return false; }
  for (size_t f = 0; f < got.size(); ++f) {
    auto h = reference[f].header;
    std::vector<uint8_t> payload(got[f].size() * 12);
    for (size_t n = 0; n < got[f].size(); ++n) {
      putFloat(payload.data() + 12 * n, float(int16_t(got[f][n][0])) / 256.0f);
      putFloat(payload.data() + 12 * n + 4, float(int16_t(got[f][n][1])) / 256.0f);
      putFloat(payload.data() + 12 * n + 8, float(got[f][n][2]) / 256.0f);
    }
    h[5] = 2; put16(h.data() + 16, uint16_t(got[f].size()));
    put16(h.data() + 22, uint16_t(payload.size()));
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
  if (argc != 6 && argc != 7) {
    std::fprintf(stderr, "usage: %s pilots coeff delayed expected channel-float [candidate]\n", argv[0]);
    return 2;
  }
  std::vector<Frame> pilots, coeff, delayed, expected, channel;
  if (!readFrames(argv[1], pilots) || !readFrames(argv[2], coeff) ||
      !readFrames(argv[3], delayed) || !readFrames(argv[4], expected) ||
      !readFrames(argv[5], channel) || pilots.size() != coeff.size() ||
      pilots.size() != delayed.size() || pilots.size() != expected.size() ||
      pilots.size() != channel.size()) {
    std::fprintf(stderr, "cannot load aligned pipeline oracle frames\n"); return 2;
  }

  Dut d;
  d.reset_n = 0; d.cfg_valid = d.coeff_valid = d.pilot_valid = 0;
  d.received_valid = d.start = 0;
#ifndef DREAM_EQUALIZED_LINK_TB
  d.out_ready = 1;
#endif
  for (unsigned n = 0; n < 6; ++n) tick(d);
  d.reset_n = 1;

  uint64_t cycles = 0, absSignal = 0, absChannel = 0;
  size_t cells = 0, saturations = 0, badSignal = 0, badChannel = 0;
  unsigned worstSignal = 0, worstChannel = 0;
  std::vector<std::vector<std::array<uint16_t, 3>>> got(expected.size());
  for (size_t f = 0; f < expected.size(); ++f) {
    const size_t carriers = delayed[f].i.size(), pilotCount = pilots[f].i.size();
    const size_t taps = uint16_t(coeff[f].side) >> 8;
    if (pilots[f].encoding != 5 || coeff[f].encoding != 5 ||
        delayed[f].encoding != 1 || expected[f].encoding != 2 ||
        channel[f].encoding != 5 || expected[f].i.size() != carriers ||
        channel[f].i.size() != carriers || coeff[f].i.size() != carriers * taps ||
        pilots[f].mode != expected[f].mode || delayed[f].side != expected[f].side) {
      std::fprintf(stderr, "metadata mismatch at frame %zu\n", f); return 1;
    }
    d.cfg_sequence = f; d.cfg_carrier_count = carriers;
    d.cfg_pilot_count = pilotCount; d.cfg_tap_count = taps;
    d.cfg_robustness_mode = expected[f].mode;
    d.cfg_spectrum_occupancy = expected[f].occupancy;
    d.cfg_symbol_id = uint8_t(expected[f].side);
    d.cfg_valid = 1;
    do { d.eval(); bool ready = d.cfg_ready; tick(d); ++cycles; if (ready) break; } while (true);
    d.cfg_valid = 0;

    for (size_t n = 0; n < coeff[f].i.size(); ++n) {
      d.coeff_i = uint16_t(q14(coeff[f].i[n], saturations));
      d.coeff_q = uint16_t(q14(coeff[f].q[n], saturations));
      d.coeff_last = n + 1 == coeff[f].i.size(); d.coeff_valid = 1;
      do { d.eval(); bool ready = d.coeff_ready; tick(d); ++cycles; if (ready) break; } while (true);
    }
    d.coeff_valid = d.coeff_last = 0;
    for (size_t n = 0; n < pilotCount; ++n) {
      d.pilot_i_q7 = uint32_t(q7(pilots[f].i[n], saturations)) & 0x3ffff;
      d.pilot_q_q7 = uint32_t(q7(pilots[f].q[n], saturations)) & 0x3ffff;
      d.pilot_last = n + 1 == pilotCount; d.pilot_valid = 1;
      do { d.eval(); bool ready = d.pilot_ready; tick(d); ++cycles; if (ready) break; } while (true);
    }
    d.pilot_valid = d.pilot_last = 0;
    for (size_t n = 0; n < carriers; ++n) {
      d.received_i = uint16_t(int16_t(delayed[f].i[n]));
      d.received_q = uint16_t(int16_t(delayed[f].q[n]));
      d.received_last = n + 1 == carriers; d.received_valid = 1;
      do { d.eval(); bool ready = d.received_ready; tick(d); ++cycles; if (ready) break; } while (true);
    }
    d.received_valid = d.received_last = 0;
    d.start = 1;
    do { d.eval(); bool ready = d.start_ready; tick(d); ++cycles; if (ready) break; } while (true);
    d.start = 0;

    got[f].reserve(carriers);
#ifdef DREAM_EQUALIZED_LINK_TB
    std::vector<uint8_t> wire;
    uint8_t wireByte = 0;
    unsigned wireBits = 0;
    bool previousSpiClock = d.spi_clk;
    const size_t expectedWireBytes = 16 + 6 * carriers + 2;
    while (!d.frame_done && cycles < UINT64_C(100000000)) {
      tick(d); ++cycles;
      if (!d.spi_cs_n && !previousSpiClock && d.spi_clk) {
        wireByte = uint8_t((wireByte << 1) | d.spi_data);
        if (++wireBits == 8) {
          wire.push_back(wireByte); wireByte = 0; wireBits = 0;
        }
      }
      previousSpiClock = d.spi_clk;
    }
    dream_fpga_eq_header parsed{};
    if (wire.size() != expectedWireBytes || wireBits != 0 ||
        dream_fpga_eq_parse(wire.data(), wire.size(), carriers, &parsed) != 0 ||
        parsed.sequence != f || parsed.cell_count != carriers ||
        parsed.symbol_id != expected[f].side ||
        parsed.robustness_mode != expected[f].mode ||
        parsed.spectrum_occupancy != expected[f].occupancy) {
      std::fprintf(stderr, "invalid physical wire frame=%zu bytes=%zu expected=%zu\n",
                   f, wire.size(), expectedWireBytes); return 1;
    }
    if (f == 0) {
      std::vector<uint8_t> corrupted = wire;
      corrupted[16] ^= 1;
      dream_fpga_eq_header rejected{};
      if (dream_fpga_eq_parse(corrupted.data(), corrupted.size(), carriers,
                              &rejected) != -3 ||
          dream_fpga_eq_parse(wire.data(), wire.size() - 1, carriers,
                              &rejected) != -2) {
        std::fprintf(stderr, "physical wire corruption was not rejected\n");
        return 1;
      }
    }
    for (size_t n = 0; n < carriers; ++n) {
      const uint8_t *p = wire.data() + 16 + 6 * n;
      const int16_t gi = int16_t(get16(p)), gq = int16_t(get16(p + 2));
      const uint16_t gc = get16(p + 4);
      got[f].push_back({uint16_t(gi), uint16_t(gq), gc});
      const unsigned ei = unsigned(std::abs(int(gi) - int(expectedQ8(expected[f].i[n]))));
      const unsigned eq = unsigned(std::abs(int(gq) - int(expectedQ8(expected[f].q[n]))));
      const unsigned ec = unsigned(std::abs(int(gc) - int(expectedUQ8(expected[f].channel[n]))));
      worstSignal = std::max({worstSignal, ei, eq}); worstChannel = std::max(worstChannel, ec);
      absSignal += ei + eq; absChannel += ec; badSignal += (ei > 8) + (eq > 8);
      badChannel += ec > 4; ++cells;
    }
#else
    while (got[f].size() < carriers && cycles < UINT64_C(100000000)) {
      d.out_ready = cycles % 37 != 13; d.eval();
      if (d.debug_received_valid) {
        const size_t c = d.debug_received_carrier;
        if (c >= carriers || int16_t(d.debug_received_i) != int16_t(delayed[f].i[c]) ||
            int16_t(d.debug_received_q) != int16_t(delayed[f].q[c])) {
          std::fprintf(stderr,
                       "history RAM mismatch frame=%zu carrier=%zu expected=(%d,%d) got=(%d,%d)\n",
                       f, c, c < carriers ? int16_t(delayed[f].i[c]) : 0,
                       c < carriers ? int16_t(delayed[f].q[c]) : 0,
                       int16_t(d.debug_received_i), int16_t(d.debug_received_q));
          return 1;
        }
      }
      const bool take = d.out_valid && d.out_ready;
      const int16_t gi = int16_t(d.signal_i_q8), gq = int16_t(d.signal_q_q8);
      const uint16_t gc = d.channel_mag_q8; const unsigned carrierIndex = d.out_carrier;
      tick(d); ++cycles;
      if (!take) continue;
      if (carrierIndex != got[f].size() || d.out_sequence != f ||
          int8_t(d.out_symbol_id) != int8_t(expected[f].side)) {
        std::fprintf(stderr, "ordering mismatch frame=%zu carrier=%u\n", f, carrierIndex); return 1;
      }
      got[f].push_back({uint16_t(gi), uint16_t(gq), gc});
      const unsigned ei = unsigned(std::abs(int(gi) - int(expectedQ8(expected[f].i[carrierIndex]))));
      const unsigned eq = unsigned(std::abs(int(gq) - int(expectedQ8(expected[f].q[carrierIndex]))));
      const unsigned ec = unsigned(std::abs(int(gc) - int(expectedUQ8(expected[f].channel[carrierIndex]))));
      worstSignal = std::max({worstSignal, ei, eq}); worstChannel = std::max(worstChannel, ec);
      absSignal += ei + eq; absChannel += ec; badSignal += (ei > 8) + (eq > 8);
      badChannel += ec > 4; ++cells;
    }
#endif
    if (got[f].size() != carriers || d.format_error) {
      std::fprintf(stderr, "incomplete pipeline frame=%zu cells=%zu format=%u\n",
                   f, got[f].size(), unsigned(d.format_error)); return 1;
    }
  }
  if (argc == 7 && !writeCandidate(argv[6], expected, got)) return 2;
  const double signalMae = double(absSignal) / (2.0 * cells);
  const double channelMae = double(absChannel) / cells;
  const bool pass = saturations == 0 && signalMae <= 3.0 &&
                    worstChannel <= 4 && badChannel == 0;
  std::printf("verilator-equalized-%s frames=%zu cells=%zu cycles=%llu "
              "q-saturations=%zu signal-mae-lsb=%.3f worst=%u over8=%zu "
              "channel-mae-lsb=%.3f worst=%u over4=%zu verdict=%s\n",

#ifdef DREAM_EQUALIZED_LINK_TB
              "link",
#else
              "pipeline",
#endif
              expected.size(), cells, static_cast<unsigned long long>(cycles),
              saturations, signalMae, worstSignal, badSignal, channelMae,
              worstChannel, badChannel, pass ? "PASS" : "FAIL");
  return pass ? 0 : 1;
}
