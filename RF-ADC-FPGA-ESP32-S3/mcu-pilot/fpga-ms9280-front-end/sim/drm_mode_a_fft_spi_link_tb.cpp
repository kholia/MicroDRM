#include <verilated.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vdrm_mode_a_fft_spi_link.h"
extern "C" {
#include "ofdm_wire.h"
}

namespace {
void tick(Vdrm_mode_a_fft_spi_link &d) {
  d.clk = 0; d.eval(); d.clk = 1; d.eval();
}
}

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  std::vector<int16_t> cells(410);
  uint32_t random = UINT32_C(0x6419cafe);
  for (int16_t &value : cells) {
    random ^= random << 13; random ^= random >> 17; random ^= random << 5;
    value = static_cast<int16_t>(random);
  }
  Vdrm_mode_a_fft_spi_link d;
  d.reset_n = 0; d.carrier_valid = 0;
  for (unsigned n = 0; n < 8; ++n) tick(d);
  d.reset_n = 1;

  size_t sent = 0;
  std::vector<uint8_t> wire;
  uint8_t byte = 0; unsigned bits = 0;
  bool previous_clock = d.spi_clk;
  bool done = false;
  uint64_t cycles = 0;
  const size_t wanted = DREAM_FPGA_FFT_HEADER_BYTES + 205 * 4 + 2;
  for (; cycles < 1000000 && !done; ++cycles) {
    d.carrier_valid = sent < 205;
    d.carrier_i = sent < 205 ? static_cast<uint16_t>(cells[2 * sent]) : 0;
    d.carrier_q = sent < 205 ? static_cast<uint16_t>(cells[2 * sent + 1]) : 0;
    d.carrier_index = sent;
    d.symbol_sequence = UINT32_C(0x1234abcd);
    d.carrier_first = sent == 0;
    d.carrier_last = sent == 204;
    d.eval();
    const bool take = d.carrier_valid && d.carrier_ready;
    tick(d);
    if (take) ++sent;
    if (!d.spi_cs_n && !previous_clock && d.spi_clk) {
      byte = static_cast<uint8_t>((byte << 1) | d.spi_data);
      if (++bits == 8) { wire.push_back(byte); byte = 0; bits = 0; }
    }
    previous_clock = d.spi_clk;
    done = d.frame_done;
  }

  dream_fpga_fft_header header{};
  bool pass = sent == 205 && wire.size() == wanted && bits == 0 &&
      dream_fpga_fft_parse(wire.data(), wire.size(), 205, &header) == 0 &&
      header.sequence == UINT32_C(0x1234abcd) && header.carrier_count == 205 &&
      header.robustness_mode == 0 && header.spectrum_occupancy == 2 &&
      header.time_correction == 0 && !d.format_error;
  if (pass) {
    const uint8_t *payload = wire.data() + DREAM_FPGA_FFT_HEADER_BYTES;
    for (size_t n = 0; n < 205; ++n)
      pass = pass &&
          static_cast<int16_t>(dream_ofdm_get_u16(payload + 4 * n)) == cells[2 * n] &&
          static_cast<int16_t>(dream_ofdm_get_u16(payload + 4 * n + 2)) == cells[2 * n + 1];
  }
  bool corruption_rejected = false;
  int corruption_rc = 0;
  if (wire.size() == wanted) {
    wire[37] ^= 0x40;
    corruption_rc = dream_fpga_fft_parse(wire.data(), wire.size(), 205, &header);
    corruption_rejected = corruption_rc == -3;
  }
  pass = pass && corruption_rejected;
  std::printf("verilator-mode-a-fft-spi carriers=%zu bytes=%zu cycles=%llu "
              "crc-corruption=%s(rc=%d) verdict=%s\n", sent, wire.size(),
              static_cast<unsigned long long>(cycles),
              corruption_rejected ? "rejected" : "accepted",
              corruption_rc,
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
