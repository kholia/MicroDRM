#include <verilated.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Viq_i2s_tx.h"

static void tick(Viq_i2s_tx &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  Viq_i2s_tx dut;
  dut.reset_n = 0;
  dut.sample_valid = 0;
  for (int i = 0; i < 8; ++i) tick(dut);
  dut.reset_n = 1;

  const uint16_t words[][2] = {{0x1234, 0xabcd}, {0x8001, 0x7ffe},
                               {0x55aa, 0x0ff0}};
  size_t offered = 0;
  std::vector<uint16_t> left, right;
  uint16_t assembling = 0;
  int bits = 0;
  bool previous_bclk = false;
  uint64_t last_frame_cycle = 0;
  std::vector<uint64_t> frame_periods;

  for (uint64_t cycle = 0; cycle < 5000 && right.size() < 3; ++cycle) {
    dut.sample_valid = offered < 3;
    if (offered < 3) {
      dut.sample_i = words[offered][0];
      dut.sample_q = words[offered][1];
    }
    dut.eval();
    const bool accepted = dut.sample_valid && dut.sample_ready;
    tick(dut);
    if (accepted) ++offered;

    if (!previous_bclk && dut.bclk) {
      assembling = uint16_t((assembling << 1) | unsigned(dut.data));
      ++bits;
      if (bits == 16) {
        if (dut.ws != 0) return std::fprintf(stderr, "WS high in I slot\n"), 1;
        left.push_back(assembling);
        assembling = 0;
      } else if (bits == 32) {
        if (dut.ws != 1) return std::fprintf(stderr, "WS low in Q slot\n"), 1;
        right.push_back(assembling);
        assembling = 0;
        bits = 0;
      }
    }
    if (dut.frame_done) {
      if (last_frame_cycle) frame_periods.push_back(cycle - last_frame_cycle);
      last_frame_cycle = cycle;
    }
    previous_bclk = dut.bclk;
  }

  bool pass = left.size() == 3 && right.size() == 3 && !dut.underrun;
  for (size_t n = 0; n < left.size() && n < 3; ++n)
    pass &= left[n] == words[n][0] && right[n] == words[n][1];
  for (uint64_t period : frame_periods) pass &= period == 625;
  std::printf("verilator-iq-i2s frames=%zu periods=%zu underrun=%u verdict=%s\n",
              left.size(), frame_periods.size(), unsigned(dut.underrun),
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
