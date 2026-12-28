#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "Vfpga_i2s_tone_core.h"

namespace {
constexpr int16_t kSine[48] = {
       0,  1566,  3106,  4592,  6000,  7305,  8485,  9518,
   10392, 11087, 11591, 11897, 12000, 11897, 11591, 11087,
   10392,  9518,  8485,  7305,  6000,  4592,  3106,  1566,
       0, -1566, -3106, -4592, -6000, -7305, -8485, -9518,
  -10392,-11087,-11591,-11897,-12000,-11897,-11591,-11087,
  -10392, -9518, -8485, -7305, -6000, -4592, -3106, -1566,
};

void tick(Vfpga_i2s_tone_core &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}
}  // namespace

int main() {
  Vfpga_i2s_tone_core dut;
  dut.reset_n = 0;
  for (int n = 0; n < 32; ++n) tick(dut);
  dut.reset_n = 1;

  bool previous_bclk = dut.bclk;
  uint16_t left = 0;
  uint16_t right = 0;
  unsigned left_bits = 0;
  unsigned right_bits = 0;
  std::vector<int16_t> left_samples;
  std::vector<int16_t> right_samples;
  std::vector<unsigned> frame_done_cycles;
  unsigned previous_edge_cycle = 0;
  unsigned shortest_edge = std::numeric_limits<unsigned>::max();
  unsigned longest_edge = 0;
  bool have_previous_edge = false;

  for (unsigned cycle = 0;
       cycle < 4000000 &&
       (left_samples.size() < 96 || right_samples.size() < 96 ||
        frame_done_cycles.size() < 96); ++cycle) {
    tick(dut);
    if (dut.frame_done) frame_done_cycles.push_back(cycle);
    if (previous_bclk != bool(dut.bclk)) {
      if (have_previous_edge) {
        const unsigned spacing = cycle - previous_edge_cycle;
        if (spacing < shortest_edge) shortest_edge = spacing;
        if (spacing > longest_edge) longest_edge = spacing;
      }
      previous_edge_cycle = cycle;
      have_previous_edge = true;
    }
    const bool rising = !previous_bclk && dut.bclk;
    previous_bclk = dut.bclk;
    if (!rising) continue;
    if (!dut.ws) {
      left = uint16_t((left << 1) | dut.data);
      if (++left_bits == 16) {
        left_samples.push_back(static_cast<int16_t>(left));
        left = 0;
        left_bits = 0;
      }
    } else {
      right = uint16_t((right << 1) | dut.data);
      if (++right_bits == 16) {
        right_samples.push_back(static_cast<int16_t>(right));
        right = 0;
        right_bits = 0;
      }
    }
  }

  bool pass = left_samples.size() == 96 && right_samples.size() == 96 &&
              frame_done_cycles.size() == 96 && !dut.underrun &&
              shortest_edge == 9 && longest_edge == 10;
  for (size_t n = 1; pass && n < frame_done_cycles.size(); ++n) {
    if (frame_done_cycles[n] - frame_done_cycles[n - 1] != 625) {
      std::fprintf(stderr, "frame %zu period=%u clocks, expected 625\n", n,
                   frame_done_cycles[n] - frame_done_cycles[n - 1]);
      pass = false;
    }
  }
  for (size_t n = 0; pass && n < 96; ++n) {
    const int16_t expected = kSine[n % 48];
    if (left_samples[n] != expected || right_samples[n] != expected) {
      std::fprintf(stderr,
                   "sample %zu: got L=%d R=%d expected=%d\n", n,
                   left_samples[n], right_samples[n], expected);
      pass = false;
    }
  }

  std::printf("verilator-fpga-i2s-tone frames=%zu clocks/frame=625 "
              "edge-spacing=%u..%u peak=12000 rate=48ksps tone=1kHz "
              "underrun=%d verdict=%s\n",
              left_samples.size(), shortest_edge, longest_edge,
              int(dut.underrun),
              pass ? "PASS" : "FAIL");
  return pass ? 0 : 1;
}
