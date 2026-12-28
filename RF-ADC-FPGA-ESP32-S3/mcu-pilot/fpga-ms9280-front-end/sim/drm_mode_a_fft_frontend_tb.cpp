#include <verilated.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vdrm_mode_a_fft_frontend.h"

namespace {
constexpr size_t kUseful = 576;
constexpr size_t kGuard = 64;
constexpr size_t kSymbols = 10;
constexpr size_t kPrefix = 92;
constexpr uint64_t kSamplePeriod = 160;
constexpr uint64_t kExpectedOutputHash = UINT64_C(0xacd1065b9d4ac6c6);

struct Complex { int16_t i, q; };

uint32_t randomWord(uint32_t &state) {
  state ^= state << 13; state ^= state >> 17; state ^= state << 5;
  return state;
}

void tick(Vdrm_mode_a_fft_frontend &dut) {
  dut.clk = 0; dut.eval(); dut.clk = 1; dut.eval();
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  uint32_t random = UINT32_C(0xd5a7913b);
  std::vector<Complex> stream;
  for (size_t n = 0; n < kPrefix; ++n)
    stream.push_back({static_cast<int16_t>(randomWord(random) & 0x1fff),
                      static_cast<int16_t>(randomWord(random) & 0x1fff)});
  for (size_t symbol = 0; symbol < kSymbols; ++symbol) {
    std::vector<Complex> useful;
    for (size_t n = 0; n < kUseful; ++n) {
      const int16_t i = static_cast<int16_t>(
          static_cast<int32_t>(randomWord(random) & 0x3fff) - 8192);
      const int16_t q = static_cast<int16_t>(
          static_cast<int32_t>(randomWord(random) & 0x3fff) - 8192);
      useful.push_back({i, q});
    }
    stream.insert(stream.end(), useful.end() - kGuard, useful.end());
    stream.insert(stream.end(), useful.begin(), useful.end());
  }

  Vdrm_mode_a_fft_frontend dut;
  dut.reset_n = 0; dut.iq_valid = 0; dut.carrier_ready = 0;
  for (unsigned n = 0; n < 5; ++n) tick(dut);
  dut.reset_n = 1;
  size_t sent = 0, frame_component = 0, frames = 0, nonzero = 0;
  size_t errors = 0; bool saw_lock = false;
  uint64_t output_hash = UINT64_C(1469598103934665603);
  std::vector<int16_t> actual;
  uint64_t cycle = 0;
  const uint64_t timeout = stream.size() * kSamplePeriod + 1000000;
  while (cycle < timeout && (sent != stream.size() || dut.carrier_valid)) {
    const bool due = sent < stream.size() && cycle % kSamplePeriod == 0;
    dut.iq_valid = due;
    dut.iq_i = due ? static_cast<uint16_t>(stream[sent].i) : 0;
    dut.iq_q = due ? static_cast<uint16_t>(stream[sent].q) : 0;
    dut.carrier_ready = cycle % 23 != 11;
    dut.eval();
    const bool take_in = dut.iq_valid && dut.iq_ready;
    const bool take_out = dut.carrier_valid && dut.carrier_ready;
    const int16_t oi = static_cast<int16_t>(dut.carrier_i);
    const int16_t oq = static_cast<int16_t>(dut.carrier_q);
    const bool first = dut.carrier_first, last = dut.carrier_last;
    saw_lock = saw_lock || dut.timing_locked;
    tick(dut);
    if (due && !take_in) {
      std::fprintf(stderr, "IQ stalled at sample %zu cycle %llu\n", sent,
                   static_cast<unsigned long long>(cycle));
      return EXIT_FAILURE;
    }
    if (take_in) ++sent;
    if (take_out) {
      if ((actual.empty()) != first || dut.carrier_index != actual.size() / 2)
        ++errors;
      actual.push_back(oi); actual.push_back(oq);
      for (const int16_t value : {oi, oq}) {
        const uint16_t bits = static_cast<uint16_t>(value);
        output_hash ^= bits & 0xffu; output_hash *= UINT64_C(1099511628211);
        output_hash ^= bits >> 8; output_hash *= UINT64_C(1099511628211);
        if (value != 0) ++nonzero;
      }
      frame_component += 2;
      if (last) {
        if (actual.size() != 410)
          ++errors;
        actual.clear(); ++frames;
      }
    }
    ++cycle;
  }
  const bool pass = sent == stream.size() && saw_lock && frames >= 5 &&
                    nonzero > frame_component / 2 && actual.empty() &&
                    errors == 0 && !dut.overflow &&
                    output_hash == kExpectedOutputHash;
  std::printf(
      "verilator-mode-a-fft input=%zu lock=%s frames=%zu components=%zu "
      "nonzero=%zu hash=%016llx end-phase=%u overflow=%u errors=%zu verdict=%s\n",
      sent, saw_lock ? "yes" : "no", frames, frame_component, nonzero,
      static_cast<unsigned long long>(output_hash),
      static_cast<unsigned>(dut.timing_end_phase),
      static_cast<unsigned>(dut.overflow), errors,
      pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
