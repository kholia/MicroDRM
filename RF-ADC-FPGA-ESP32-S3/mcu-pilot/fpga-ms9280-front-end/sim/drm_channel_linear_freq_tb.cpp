#include <verilated.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Vdrm_channel_linear_freq_q15.h"

namespace {
constexpr size_t kHeaderBytes = 32;

uint16_t get16(const uint8_t *p) {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t get32(const uint8_t *p) {
  return (static_cast<uint32_t>(p[0]) << 24) |
         (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = UINT32_C(0xffffffff);
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^
            (UINT32_C(0xedb88320) & static_cast<uint32_t>(
                -static_cast<int32_t>(crc & 1)));
  }
  return ~crc;
}

struct Frame {
  uint32_t sequence = 0;
  uint8_t mode = 0;
  uint8_t occupancy = 0;
  int16_t symbol = 0;
  std::vector<int16_t> values;
};

bool readFrames(const char *path, std::vector<Frame> &frames) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    std::perror(path);
    return false;
  }
  while (true) {
    std::array<uint8_t, kHeaderBytes> header{};
    input.read(reinterpret_cast<char *>(header.data()), header.size());
    if (input.gcount() == 0)
      break;
    const uint16_t count = get16(header.data() + 16);
    const uint16_t bytes = get16(header.data() + 22);
    if (input.gcount() != static_cast<std::streamsize>(header.size()) ||
        std::memcmp(header.data(), "DOFM", 4) != 0 || header[4] != 1 ||
        header[5] != 1 || get16(header.data() + 6) != kHeaderBytes ||
        bytes != count * 4u || crc32(header.data(), 28) != get32(header.data() + 28))
      return false;
    std::vector<uint8_t> payload(bytes);
    input.read(reinterpret_cast<char *>(payload.data()), payload.size());
    if (input.gcount() != static_cast<std::streamsize>(payload.size()) ||
        crc32(payload.data(), payload.size()) != get32(header.data() + 24))
      return false;
    Frame frame;
    frame.sequence = get32(header.data() + 8);
    frame.mode = header[18];
    frame.occupancy = header[19];
    frame.symbol = static_cast<int16_t>(get16(header.data() + 20));
    frame.values.resize(static_cast<size_t>(count) * 2);
    for (size_t i = 0; i < frame.values.size(); ++i)
      frame.values[i] = static_cast<int16_t>(get16(payload.data() + 2 * i));
    frames.push_back(std::move(frame));
  }
  return !frames.empty();
}

void tick(Vdrm_channel_linear_freq_q15 &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s timepilots.frames channel.frames\n", argv[0]);
    return 2;
  }
  std::vector<Frame> pilots;
  std::vector<Frame> channels;
  if (!readFrames(argv[1], pilots) || !readFrames(argv[2], channels) ||
      pilots.size() != channels.size()) {
    std::fprintf(stderr, "cannot load aligned channel oracle frames\n");
    return 2;
  }

  Vdrm_channel_linear_freq_q15 dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.in_last = 0;
  dut.out_ready = 1;
  for (unsigned i = 0; i < 4; ++i)
    tick(dut);
  dut.reset_n = 1;

  size_t tested = 0;
  size_t skipped = 0;
  size_t components = 0;
  size_t mismatches = 0;
  unsigned worst = 0;
  uint64_t cycles = 0;
  for (size_t frame_index = 0; frame_index < pilots.size(); ++frame_index) {
    const Frame &input = pilots[frame_index];
    const Frame &expected = channels[frame_index];
    if (input.mode != expected.mode || input.occupancy != expected.occupancy ||
        input.symbol != expected.symbol) {
      std::fprintf(stderr, "metadata mismatch at frame %zu\n", frame_index);
      return EXIT_FAILURE;
    }
    if (input.mode != 0) {
      ++skipped;
      continue;
    }
    const size_t input_count = input.values.size() / 2;
    const size_t output_count = expected.values.size() / 2;
    if ((input_count != 52 && input_count != 58) ||
        output_count != 4 * (input_count - 1) + 1) {
      std::fprintf(stderr, "unsupported Mode-A dimensions at frame %zu\n", frame_index);
      return EXIT_FAILURE;
    }

    size_t sent = 0;
    size_t received = 0;
    while (received < output_count && cycles < UINT64_C(10000000)) {
      const bool source_gap = cycles % 17 == 3;
      const bool sink_stall = cycles % 23 == 7;
      dut.in_valid = sent < input_count && !source_gap;
      dut.in_last = sent + 1 == input_count;
      dut.in_i = sent < input_count ? static_cast<uint16_t>(input.values[2 * sent]) : 0;
      dut.in_q = sent < input_count ? static_cast<uint16_t>(input.values[2 * sent + 1]) : 0;
      dut.out_ready = !sink_stall;
      dut.eval();
      const bool take_in = dut.in_valid && dut.in_ready;
      const bool take_out = dut.out_valid && dut.out_ready;
      const unsigned carrier = dut.out_carrier;
      const int16_t got_i = static_cast<int16_t>(dut.out_i);
      const int16_t got_q = static_cast<int16_t>(dut.out_q);
      tick(dut);
      if (take_in)
        ++sent;
      if (take_out) {
        if (carrier != received) {
          std::fprintf(stderr, "carrier order mismatch frame=%zu got=%u expected=%zu\n",
                       frame_index, carrier, received);
          return EXIT_FAILURE;
        }
        const unsigned error_i = static_cast<unsigned>(std::abs(
            static_cast<int>(got_i) - expected.values[2 * received]));
        const unsigned error_q = static_cast<unsigned>(std::abs(
            static_cast<int>(got_q) - expected.values[2 * received + 1]));
        worst = std::max({worst, error_i, error_q});
        if (error_i > 2 || error_q > 2) {
          if (mismatches < 8)
            std::fprintf(stderr,
                         "frame=%zu carrier=%zu expected=(%d,%d) got=(%d,%d) error=(%u,%u)\n",
                         frame_index, received, expected.values[2 * received],
                         expected.values[2 * received + 1], got_i, got_q,
                         error_i, error_q);
          ++mismatches;
        }
        components += 2;
        ++received;
      }
      ++cycles;
    }
    if (sent != input_count || received != output_count || dut.format_error) {
      std::fprintf(stderr, "incomplete frame %zu sent=%zu received=%zu format=%u\n",
                   frame_index, sent, received, dut.format_error);
      return EXIT_FAILURE;
    }
    ++tested;
  }

  const bool pass = mismatches == 0 && tested != 0;
  std::printf("verilator-channel-linear frames=%zu skipped=%zu components=%zu "
              "cycles=%llu worst-lsb=%u mismatches=%zu tolerance=2 verdict=%s\n",
              tested, skipped, components,
              static_cast<unsigned long long>(cycles), worst, mismatches,
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
