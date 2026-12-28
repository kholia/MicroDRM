#include <verilated.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#include "Vdrm_mode_a_fft_frontend.h"
extern "C" {
#include "ofdm_wire.h"
}

namespace {
void tick(Vdrm_mode_a_fft_frontend &d) {
  d.clk = 0; d.eval(); d.clk = 1; d.eval();
}
void writeFrame(std::ofstream &out, uint32_t sequence,
                const std::vector<uint8_t> &payload) {
  uint8_t header[DREAM_OFDM_HEADER_BYTES]{};
  memcpy(header, DREAM_OFDM_MAGIC, 4);
  header[4] = DREAM_OFDM_WIRE_VERSION;
  header[5] = DREAM_SPLIT_FORMAT_Q15_OFDM;
  dream_ofdm_put_u16(header + 6, DREAM_OFDM_HEADER_BYTES);
  dream_ofdm_put_u32(header + 8, sequence);
  dream_ofdm_put_u32(header + 12, 24000);
  dream_ofdm_put_u16(header + 16, 205);
  header[18] = 0; header[19] = 2;
  /* This field is a per-symbol timing slip, not the fixed FFT-window offset.
     A clock-locked FPGA slicer therefore reports zero. */
  dream_ofdm_put_u16(header + 20, 0);
  dream_ofdm_put_u16(header + 22, payload.size());
  dream_ofdm_put_u32(header + 24,
                     dream_ofdm_crc32(payload.data(), payload.size()));
  dream_ofdm_put_u32(header + 28, dream_ofdm_crc32(header, 28));
  out.write(reinterpret_cast<const char *>(header), sizeof(header));
  out.write(reinterpret_cast<const char *>(payload.data()), payload.size());
}
}

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  if (argc != 3 && argc != 4) {
    std::fprintf(stderr,
                 "usage: %s input-s16.iq24 output.frames [warmup-frames]\n",
                 argv[0]);
    return 2;
  }
  const size_t warmup_frames = argc == 4
      ? static_cast<size_t>(std::strtoul(argv[3], nullptr, 0)) : 0;
  std::ifstream input(argv[1], std::ios::binary);
  std::ofstream output(argv[2], std::ios::binary | std::ios::trunc);
  if (!input || !output) return 2;
  std::vector<int16_t> iq;
  char bytes[2];
  while (input.read(bytes, 2))
    iq.push_back(static_cast<int16_t>(
        static_cast<uint8_t>(bytes[0]) |
        (static_cast<uint16_t>(static_cast<uint8_t>(bytes[1])) << 8)));
  if ((iq.size() & 1) != 0) return 2;

  Vdrm_mode_a_fft_frontend d;
  d.reset_n = 0; d.iq_valid = 0; d.carrier_ready = 1;
  for (unsigned n = 0; n < 8; ++n) tick(d);
  d.reset_n = 1;
  /* Keep the accelerated simulation above the measured serialized-FFT
     service time. Hardware has 1280 clocks/sample and therefore 5x margin. */
  constexpr uint64_t period = 256;
  size_t sample = 0, frames = 0, complete_frames = 0, malformed = 0;
  size_t lock_sample = 0;
  bool saw_lock = false;
  std::vector<uint8_t> payload;
  uint32_t sequence = 0;
  const uint64_t limit = (iq.size() / 2) * period + 500000;
  for (uint64_t cycle = 0; cycle < limit; ++cycle) {
    const bool due = sample < iq.size() / 2 && cycle % period == 0;
    d.iq_valid = due;
    d.iq_i = due ? static_cast<uint16_t>(iq[2 * sample]) : 0;
    d.iq_q = due ? static_cast<uint16_t>(iq[2 * sample + 1]) : 0;
    d.carrier_ready = cycle % 29 != 13;
    d.eval();
    const bool take_in = d.iq_valid && d.iq_ready;
    const bool take_out = d.carrier_valid && d.carrier_ready;
    const int16_t ci = static_cast<int16_t>(d.carrier_i);
    const int16_t cq = static_cast<int16_t>(d.carrier_q);
    const bool first = d.carrier_first, last = d.carrier_last;
    if (d.timing_locked && !saw_lock) {
      saw_lock = true;
      lock_sample = sample;
    }
    tick(d);
    if (due && !take_in) {
      std::fprintf(stderr, "capture ingress overrun at sample %zu\n", sample);
      return 1;
    }
    if (take_in) ++sample;
    if (take_out) {
      if (first) payload.clear();
      uint8_t cell[4];
      dream_ofdm_put_u16(cell, static_cast<uint16_t>(ci));
      dream_ofdm_put_u16(cell + 2, static_cast<uint16_t>(cq));
      payload.insert(payload.end(), cell, cell + 4);
      if (last) {
        if (payload.size() == 820) {
          if (complete_frames >= warmup_frames) {
            writeFrame(output, sequence++, payload);
            ++frames;
          }
          ++complete_frames;
        } else {
          ++malformed;
        }
        payload.clear();
      }
    }
  }
  output.close();
  const bool pass = sample == iq.size() / 2 && frames > 100 && malformed == 0 &&
                    !d.overflow;
  std::printf("verilator-mode-a-fft-capture samples=%zu lock-sample=%zu "
              "frames=%zu warmup=%zu malformed=%zu end-phase=%u overflow=%u verdict=%s\n",
              sample, lock_sample, frames, warmup_frames, malformed,
              static_cast<unsigned>(d.timing_end_phase),
              static_cast<unsigned>(d.overflow), pass ? "PASS" : "FAIL");
  return pass ? 0 : 1;
}
