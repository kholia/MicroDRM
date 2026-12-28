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

#include "Vdrm_fft576_q15.h"

extern "C" {
#include "dream_fixed.h"
}

namespace {

constexpr size_t kSamples = 576;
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

struct WireFrame {
  uint8_t encoding = 0;
  uint32_t sequence = 0;
  uint32_t sample_rate = 0;
  uint8_t mode = 0;
  uint8_t occupancy = 0;
  int16_t side_information = 0;
  std::vector<int16_t> values;
};

bool readFrames(const char *path, std::vector<WireFrame> &frames) {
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
    if (input.gcount() != static_cast<std::streamsize>(header.size()) ||
        std::memcmp(header.data(), "DOFM", 4) != 0 || header[4] != 1 ||
        get16(header.data() + 6) != kHeaderBytes ||
        crc32(header.data(), 28) != get32(header.data() + 28)) {
      std::fprintf(stderr, "%s: invalid frame header at index %zu\n", path,
                   frames.size());
      return false;
    }
    const uint16_t count = get16(header.data() + 16);
    const uint16_t payload_bytes = get16(header.data() + 22);
    if (payload_bytes != count * 4u) {
      std::fprintf(stderr, "%s: invalid payload size at index %zu\n", path,
                   frames.size());
      return false;
    }
    std::vector<uint8_t> payload(payload_bytes);
    input.read(reinterpret_cast<char *>(payload.data()), payload.size());
    if (input.gcount() != static_cast<std::streamsize>(payload.size()) ||
        crc32(payload.data(), payload.size()) != get32(header.data() + 24)) {
      std::fprintf(stderr, "%s: invalid payload at index %zu\n", path,
                   frames.size());
      return false;
    }
    WireFrame frame;
    frame.encoding = header[5];
    frame.sequence = get32(header.data() + 8);
    frame.sample_rate = get32(header.data() + 12);
    frame.mode = header[18];
    frame.occupancy = header[19];
    frame.side_information = static_cast<int16_t>(get16(header.data() + 20));
    frame.values.resize(static_cast<size_t>(count) * 2);
    for (size_t i = 0; i < frame.values.size(); ++i)
      frame.values[i] = static_cast<int16_t>(get16(payload.data() + 2 * i));
    frames.push_back(std::move(frame));
  }
  return !frames.empty();
}

void tick(Vdrm_fft576_q15 &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}

uint32_t prng(uint32_t &state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

std::vector<int16_t> makeVector(unsigned kind) {
  std::vector<int16_t> samples(2 * kSamples);
  if (kind == 0) {
    samples[0] = 16384;
    samples[1] = -8192;
  } else if (kind == 1) {
    // A complex bin-centred tone exercises every coefficient quadrant.
    for (size_t n = 0; n < kSamples; ++n) {
      const double angle = 6.2831853071795864769 * 73.0 * n / kSamples;
      samples[2 * n] = static_cast<int16_t>(std::lround(12000.0 * std::cos(angle)));
      samples[2 * n + 1] = static_cast<int16_t>(std::lround(12000.0 * std::sin(angle)));
    }
  } else {
    uint32_t state = UINT32_C(0x7f4a7c15);
    for (int16_t &sample : samples)
      sample = static_cast<int16_t>(static_cast<int32_t>(prng(state) & 0x3fffu) - 8192);
  }
  return samples;
}

bool runVector(unsigned kind, uint64_t &total_cycles, unsigned &global_worst) {
  std::vector<int16_t> input = makeVector(kind);
  std::vector<int16_t> reference = input;
  dream_q15_fft1152 fft{};
  if (dream_q15_fft576_init(&fft) != 0 ||
      dream_q15_fft1152_process(&fft, reference.data()) != 0) {
    std::fprintf(stderr, "scalar FFT reference failed\n");
    return false;
  }
  dream_q15_fft1152_deinit(&fft);

  Vdrm_fft576_q15 dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 0;
  for (unsigned i = 0; i < 4; ++i)
    tick(dut);
  dut.reset_n = 1;

  size_t sent = 0;
  size_t received = 0;
  uint64_t cycles = 0;
  unsigned worst = 0;
  size_t mismatches = 0;
  while (received < kSamples && cycles < 500000) {
    const bool source_gap = cycles % 31 == 9;
    const bool sink_stall = cycles % 23 == 5;
    dut.in_valid = sent < kSamples && !source_gap;
    dut.in_i = sent < kSamples ? static_cast<uint16_t>(input[2 * sent]) : 0;
    dut.in_q = sent < kSamples ? static_cast<uint16_t>(input[2 * sent + 1]) : 0;
    dut.out_ready = !sink_stall;
    dut.eval();
    const bool take_in = dut.in_valid && dut.in_ready;
    const bool take_out = dut.out_valid && dut.out_ready;
    const int16_t actual_i = static_cast<int16_t>(dut.out_i);
    const int16_t actual_q = static_cast<int16_t>(dut.out_q);
    const unsigned actual_bin = dut.out_bin;
    tick(dut);
    if (take_in)
      ++sent;
    if (take_out) {
      if (actual_bin != received) {
        std::fprintf(stderr, "output order error: got bin %u expected %zu\n",
                     actual_bin, received);
        return false;
      }
      const unsigned error_i = static_cast<unsigned>(
          std::abs(static_cast<int>(actual_i) - reference[2 * received]));
      const unsigned error_q = static_cast<unsigned>(
          std::abs(static_cast<int>(actual_q) - reference[2 * received + 1]));
      worst = std::max({worst, error_i, error_q});
      if (error_i > 4 || error_q > 4) {
        if (mismatches < 8)
          std::fprintf(stderr,
                       "kind=%u bin=%zu expected=(%d,%d) actual=(%d,%d) error=(%u,%u)\n",
                       kind, received, reference[2 * received],
                       reference[2 * received + 1], actual_i, actual_q,
                       error_i, error_q);
        ++mismatches;
      }
      ++received;
    }
    ++cycles;
  }
  total_cycles += cycles;
  global_worst = std::max(global_worst, worst);
  std::printf("fft576-vector kind=%u sent=%zu received=%zu cycles=%llu worst-lsb=%u mismatches=%zu\n",
              kind, sent, received, static_cast<unsigned long long>(cycles),
              worst, mismatches);
  return sent == kSamples && received == kSamples && mismatches == 0;
}

bool runCapturedFrame(const WireFrame &input, const WireFrame &expected,
                      unsigned &worst, size_t &mismatches,
                      uint64_t &cycles) {
  Vdrm_fft576_q15 dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 1;
  for (unsigned i = 0; i < 4; ++i)
    tick(dut);
  dut.reset_n = 1;

  std::array<int16_t, 2 * kSamples> actual{};
  size_t sent = 0;
  size_t received = 0;
  for (cycles = 0; received < kSamples && cycles < 500000; ++cycles) {
    dut.in_valid = sent < kSamples;
    dut.in_i = sent < kSamples ? static_cast<uint16_t>(input.values[2 * sent]) : 0;
    dut.in_q = sent < kSamples ? static_cast<uint16_t>(input.values[2 * sent + 1]) : 0;
    dut.eval();
    const bool take_in = dut.in_valid && dut.in_ready;
    const bool take_out = dut.out_valid && dut.out_ready;
    const unsigned bin = dut.out_bin;
    const int16_t value_i = static_cast<int16_t>(dut.out_i);
    const int16_t value_q = static_cast<int16_t>(dut.out_q);
    tick(dut);
    if (take_in)
      ++sent;
    if (take_out) {
      if (bin != received)
        return false;
      actual[2 * received] = value_i;
      actual[2 * received + 1] = value_q;
      ++received;
    }
  }
  if (sent != kSamples || received != kSamples)
    return false;

  int first_bin = -1;
  if (expected.occupancy == 2)
    first_bin = 42;
  else if (expected.occupancy == 3)
    first_bin = 30;
  if (first_bin < 0 ||
      static_cast<size_t>(first_bin) + expected.values.size() / 2 > kSamples)
    return false;
  for (size_t i = 0; i < expected.values.size(); ++i) {
    const size_t carrier = i / 2;
    const size_t component = i & 1;
    const int got = actual[2 * (static_cast<size_t>(first_bin) + carrier) + component];
    const unsigned error = static_cast<unsigned>(
        std::abs(got - static_cast<int>(expected.values[i])));
    worst = std::max(worst, error);
    if (error > 4) {
      if (mismatches < 8)
        std::fprintf(stderr,
                     "capture seq=%u bin=%zu expected=%d actual=%d error=%u\n",
                     input.sequence, static_cast<size_t>(first_bin) + carrier,
                     expected.values[i], got, error);
      ++mismatches;
    }
  }
  return true;
}

bool runCapture(const char *prefft_path, const char *ofdm_path,
                size_t max_frames) {
  std::vector<WireFrame> inputs;
  std::vector<WireFrame> outputs;
  if (!readFrames(prefft_path, inputs) || !readFrames(ofdm_path, outputs))
    return false;
  const size_t common = std::min(inputs.size(), outputs.size());
  size_t tested = 0;
  size_t skipped = 0;
  size_t mismatches = 0;
  size_t components = 0;
  unsigned worst = 0;
  uint64_t total_cycles = 0;
  for (size_t i = 0; i < common && tested < max_frames; ++i) {
    const WireFrame &input = inputs[i];
    const WireFrame &expected = outputs[i];
    if (input.sequence != expected.sequence ||
        input.sample_rate != expected.sample_rate || input.mode != expected.mode ||
        input.occupancy != expected.occupancy ||
        input.side_information != expected.side_information) {
      std::fprintf(stderr, "capture metadata diverged at frame %zu\n", i);
      return false;
    }
    if (input.encoding != 3 || expected.encoding != 1 || input.mode != 0 ||
        input.values.size() != 2 * kSamples) {
      ++skipped;
      continue;
    }
    uint64_t frame_cycles = 0;
    if (!runCapturedFrame(input, expected, worst, mismatches, frame_cycles)) {
      std::fprintf(stderr, "RTL replay failed at frame %zu\n", i);
      return false;
    }
    total_cycles += frame_cycles;
    components += expected.values.size();
    ++tested;
  }
  const bool pass = tested != 0 && mismatches == 0;
  std::printf(
      "verilator-fft576-capture frames=%zu skipped=%zu components=%zu "
      "cycles=%llu worst-lsb=%u mismatches=%zu tolerance=4 verdict=%s\n",
      tested, skipped, components,
      static_cast<unsigned long long>(total_cycles), worst, mismatches,
      pass ? "PASS" : "FAIL");
  return pass;
}

}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  uint64_t cycles = 0;
  unsigned worst = 0;
  bool pass = true;
  for (unsigned kind = 0; kind < 3; ++kind)
    pass = runVector(kind, cycles, worst) && pass;
  std::printf("verilator-fft576 vectors=3 total-cycles=%llu worst-lsb=%u tolerance=4 verdict=%s\n",
              static_cast<unsigned long long>(cycles), worst,
              pass ? "PASS" : "FAIL");
  if (argc >= 3) {
    const size_t max_frames = argc >= 4
                                  ? static_cast<size_t>(std::strtoul(argv[3], nullptr, 10))
                                  : 64;
    pass = runCapture(argv[1], argv[2], max_frames) && pass;
  }
  return pass ? 0 : 1;
}
