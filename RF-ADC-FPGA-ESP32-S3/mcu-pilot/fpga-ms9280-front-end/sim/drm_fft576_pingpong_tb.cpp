#include <verilated.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vdrm_fft576_pingpong.h"

extern "C" {
#include "dream_fixed.h"
}

namespace {
constexpr size_t kFrameSamples = 576;
constexpr size_t kFrames = 3;
constexpr uint64_t kSamplePeriod = 1280;  // 30.72 MHz / 24 ksps

void tick(Vdrm_fft576_pingpong &dut) {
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
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  std::array<std::vector<int16_t>, kFrames> input;
  std::array<std::vector<int16_t>, kFrames> expected;
  uint32_t random = UINT32_C(0xc001d00d);
  for (size_t frame = 0; frame < kFrames; ++frame) {
    input[frame].resize(2 * kFrameSamples);
    for (int16_t &component : input[frame])
      component = static_cast<int16_t>(
          static_cast<int32_t>(prng(random) & UINT32_C(0x3fff)) - 8192);
    expected[frame] = input[frame];
    dream_q15_fft1152 fft{};
    if (dream_q15_fft576_init(&fft) != 0 ||
        dream_q15_fft1152_process(&fft, expected[frame].data()) != 0) {
      std::fprintf(stderr, "scalar FFT reference failed for frame %zu\n", frame);
      return EXIT_FAILURE;
    }
    dream_q15_fft1152_deinit(&fft);
  }

  Vdrm_fft576_pingpong dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 0;
  for (unsigned cycle = 0; cycle < 4; ++cycle)
    tick(dut);
  dut.reset_n = 1;

  size_t sent = 0;
  size_t received = 0;
  size_t completed = 0;
  size_t input_stalls = 0;
  size_t mismatches = 0;
  unsigned worst = 0;
  unsigned max_buffer_mask = 0;
  uint64_t cycle = 0;
  const uint64_t timeout = kFrames * kFrameSamples * kSamplePeriod + 1000000;
  while ((received < kFrames * kFrameSamples || completed < kFrames) &&
         cycle < timeout) {
    const bool sample_due = sent < kFrames * kFrameSamples &&
                            cycle == sent * kSamplePeriod;
    const size_t input_frame = sent / kFrameSamples;
    const size_t input_index = sent % kFrameSamples;
    dut.in_valid = sample_due;
    dut.in_i = sample_due
                   ? static_cast<uint16_t>(input[input_frame][2 * input_index])
                   : 0;
    dut.in_q = sample_due
                   ? static_cast<uint16_t>(input[input_frame][2 * input_index + 1])
                   : 0;
    dut.out_ready = cycle % 29 != 7;
    dut.eval();

    const bool take_input = dut.in_valid && dut.in_ready;
    const bool take_output = dut.out_valid && dut.out_ready;
    const bool done = dut.frame_done;
    const unsigned output_bin = dut.out_bin;
    const int16_t output_i = static_cast<int16_t>(dut.out_i);
    const int16_t output_q = static_cast<int16_t>(dut.out_q);
    max_buffer_mask = std::max(max_buffer_mask,
                               static_cast<unsigned>(dut.buffered_frames));
    tick(dut);

    if (sample_due) {
      if (!take_input) {
        ++input_stalls;
        std::fprintf(stderr,
                     "continuous ingress stalled at cycle=%llu frame=%zu sample=%zu\n",
                     static_cast<unsigned long long>(cycle), input_frame,
                     input_index);
        break;
      }
      ++sent;
    }
    if (take_output) {
      const size_t output_frame = received / kFrameSamples;
      const size_t output_index = received % kFrameSamples;
      if (output_bin != output_index) {
        std::fprintf(stderr, "bin order error: frame=%zu got=%u expected=%zu\n",
                     output_frame, output_bin, output_index);
        return EXIT_FAILURE;
      }
      const unsigned error_i = static_cast<unsigned>(std::abs(
          static_cast<int>(output_i) - expected[output_frame][2 * output_index]));
      const unsigned error_q = static_cast<unsigned>(std::abs(
          static_cast<int>(output_q) - expected[output_frame][2 * output_index + 1]));
      worst = std::max({worst, error_i, error_q});
      if (error_i > 4 || error_q > 4) {
        if (mismatches < 8)
          std::fprintf(stderr,
                       "frame=%zu bin=%zu expected=(%d,%d) actual=(%d,%d) error=(%u,%u)\n",
                       output_frame, output_index,
                       expected[output_frame][2 * output_index],
                       expected[output_frame][2 * output_index + 1], output_i,
                       output_q, error_i, error_q);
        ++mismatches;
      }
      ++received;
    }
    if (done)
      ++completed;
    ++cycle;
  }

  const bool pass = sent == kFrames * kFrameSamples &&
                    received == kFrames * kFrameSamples &&
                    completed == kFrames && input_stalls == 0 &&
                    mismatches == 0;
  std::printf(
      "verilator-fft576-pingpong frames=%zu sent=%zu received=%zu done=%zu "
      "cycles=%llu input-stalls=%zu max-bank-mask=0x%x worst-lsb=%u "
      "mismatches=%zu verdict=%s\n",
      kFrames, sent, received, completed,
      static_cast<unsigned long long>(cycle), input_stalls, max_buffer_mask,
      worst, mismatches, pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
