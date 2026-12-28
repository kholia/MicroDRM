#include <verilated.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#include "Vdrm_mode_a_cp_framer.h"

namespace {
constexpr size_t kUseful = 576;
constexpr size_t kGuard = 64;
constexpr size_t kSymbol = kUseful + kGuard;
constexpr size_t kPrefix = 173;
constexpr size_t kSymbols = 14;
constexpr uint64_t kSamplePeriod = 32;

struct Complex {
  int16_t i;
  int16_t q;
  bool operator==(const Complex &other) const {
    return i == other.i && q == other.q;
  }
};

uint32_t randomWord(uint32_t &state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

void tick(Vdrm_mode_a_cp_framer &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}

bool runRecorded(const char *path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    std::fprintf(stderr, "cannot open recorded IQ %s\n", path);
    return false;
  }
  std::vector<Complex> samples;
  char bytes[4];
  while (input.read(bytes, sizeof(bytes))) {
    const uint16_t ui = static_cast<uint8_t>(bytes[0]) |
                        (static_cast<uint16_t>(static_cast<uint8_t>(bytes[1])) << 8);
    const uint16_t uq = static_cast<uint8_t>(bytes[2]) |
                        (static_cast<uint16_t>(static_cast<uint8_t>(bytes[3])) << 8);
    samples.push_back({static_cast<int16_t>(ui), static_cast<int16_t>(uq)});
  }
  Vdrm_mode_a_cp_framer dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 1;
  for (unsigned n = 0; n < 5; ++n)
    tick(dut);
  dut.reset_n = 1;
  size_t sent = 0, emitted = 0, complete = 0, length = 0;
  size_t length_errors = 0, lock_events = 0, lock_losses = 0;
  unsigned acquired_phase = 0;
  unsigned max_stable = 0;
  uint64_t cycle = 0;
  while (sent != samples.size() || dut.out_valid) {
    const bool due = sent < samples.size() && cycle % kSamplePeriod == 0;
    dut.in_valid = due;
    dut.in_i = due ? static_cast<uint16_t>(samples[sent].i) : 0;
    dut.in_q = due ? static_cast<uint16_t>(samples[sent].q) : 0;
    dut.out_ready = cycle % 31 != 9;
    dut.eval();
    const bool take_in = dut.in_valid && dut.in_ready;
    const bool take_out = dut.out_valid && dut.out_ready;
    const bool first = dut.out_first;
    const bool last = dut.out_last;
    const bool newly_locked = dut.locked && lock_events == lock_losses;
    max_stable = std::max(max_stable, static_cast<unsigned>(dut.stable_epochs));
    if (newly_locked) {
      ++lock_events;
      acquired_phase = dut.locked_end_phase;
    }
    if (dut.lock_lost)
      ++lock_losses;
    tick(dut);
    if (due && !take_in) {
      std::fprintf(stderr, "recorded IQ ingress stalled at sample %zu\n", sent);
      return false;
    }
    if (take_in)
      ++sent;
    if (take_out) {
      if (first && length != 0)
        ++length_errors;
      ++length;
      ++emitted;
      if (last) {
        if (length != kUseful)
          ++length_errors;
        length = 0;
        ++complete;
      }
    }
    ++cycle;
  }
  /* The fixed capture's independently measured CP end is around phase 172.
     Allow the full correlation plateau while rejecting a noise-only lock. */
  const bool phase_ok = acquired_phase >= 150 && acquired_phase <= 200;
  const bool pass = lock_events >= 1 && lock_losses == 0 && complete > 100 &&
                    length_errors == 0 && phase_ok;
  std::printf(
      "verilator-mode-a-cp-recorded samples=%zu locks=%zu losses=%zu "
      "end-phase=%u candidate-phase=%u max-stable=%u emitted=%zu symbols=%zu "
      "length-errors=%zu verdict=%s\n",
      sent, lock_events, lock_losses, acquired_phase,
      static_cast<unsigned>(dut.locked_end_phase), max_stable, emitted, complete,
      length_errors, pass ? "PASS" : "FAIL");
  return pass;
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  uint32_t random = UINT32_C(0x91e10da5);
  std::vector<Complex> stream;
  std::array<std::vector<Complex>, kSymbols> useful;
  for (size_t n = 0; n < kPrefix; ++n)
    stream.push_back({static_cast<int16_t>(randomWord(random) >> 18),
                      static_cast<int16_t>(randomWord(random) >> 18)});
  for (auto &symbol : useful) {
    symbol.reserve(kUseful);
    for (size_t n = 0; n < kUseful; ++n) {
      const int16_t i = static_cast<int16_t>(
          static_cast<int32_t>(randomWord(random) & 0x3fff) - 8192);
      const int16_t q = static_cast<int16_t>(
          static_cast<int32_t>(randomWord(random) & 0x3fff) - 8192);
      symbol.push_back({i, q});
    }
    stream.insert(stream.end(), symbol.end() - kGuard, symbol.end());
    stream.insert(stream.end(), symbol.begin(), symbol.end());
  }

  Vdrm_mode_a_cp_framer dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 0;
  for (unsigned n = 0; n < 5; ++n)
    tick(dut);
  dut.reset_n = 1;

  size_t sent = 0;
  size_t output_count = 0;
  size_t completed = 0;
  size_t matched_symbol = 0;
  size_t errors = 0;
  std::vector<Complex> output;
  bool saw_lock = false;
  unsigned lock_phase = 0;
  uint64_t cycle = 0;
  const uint64_t timeout = stream.size() * kSamplePeriod + 200000;
  while (cycle < timeout && (sent != stream.size() || dut.out_valid)) {
    const bool due = sent < stream.size() && cycle % kSamplePeriod == 0;
    dut.in_valid = due;
    dut.in_i = due ? static_cast<uint16_t>(stream[sent].i) : 0;
    dut.in_q = due ? static_cast<uint16_t>(stream[sent].q) : 0;
    dut.out_ready = cycle % 17 != 5;
    dut.eval();
    const bool take_in = dut.in_valid && dut.in_ready;
    const bool take_out = dut.out_valid && dut.out_ready;
    const Complex value{static_cast<int16_t>(dut.out_i),
                        static_cast<int16_t>(dut.out_q)};
    const bool first = dut.out_first;
    const bool last = dut.out_last;
    if (dut.locked && !saw_lock) {
      saw_lock = true;
      lock_phase = dut.locked_end_phase;
    }
    tick(dut);
    if (due && !take_in) {
      std::fprintf(stderr, "input stalled at sample %zu cycle %llu\n", sent,
                   static_cast<unsigned long long>(cycle));
      return EXIT_FAILURE;
    }
    if (take_in)
      ++sent;
    if (take_out) {
      if (output.empty() != first) {
        std::fprintf(stderr, "bad first marker at output %zu\n", output_count);
        ++errors;
      }
      output.push_back(value);
      ++output_count;
      if (last) {
        if (output.size() != kUseful) {
          std::fprintf(stderr, "bad symbol length %zu\n", output.size());
          ++errors;
        } else {
          bool found = false;
          for (size_t candidate = matched_symbol; candidate < kSymbols;
               ++candidate) {
            for (size_t advance = 0; advance <= 32; ++advance) {
              bool same = true;
              for (size_t n = 0; n < kUseful; ++n)
                same = same && output[n] == useful[candidate][
                    (n + kUseful - advance) % kUseful];
              if (same) {
                matched_symbol = candidate + 1;
                found = true;
                break;
              }
            }
            if (found) break;
          }
          if (!found) {
            std::fprintf(stderr, "emitted useful symbol did not match source\n");
            ++errors;
          }
        }
        output.clear();
        ++completed;
      }
    }
    ++cycle;
  }

  bool pass = saw_lock && completed >= 6 && output.empty() && errors == 0 &&
              !dut.lock_lost;
  std::printf(
      "verilator-mode-a-cp input=%zu lock=%s end-phase=%u symbols=%zu "
      "matched-through=%zu errors=%zu verdict=%s\n",
      sent, saw_lock ? "yes" : "no", lock_phase, completed, matched_symbol,
      errors, pass ? "PASS" : "FAIL");
  if (argc >= 2)
    pass = runRecorded(argv[1]) && pass;
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
