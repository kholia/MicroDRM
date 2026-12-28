#include <verilated.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vdrm_equalized_spi_tx.h"

namespace {
struct Cell { int16_t i, q; uint16_t channel; };

void tick(Vdrm_equalized_spi_tx &d) { d.clk = 0; d.eval(); d.clk = 1; d.eval(); }
uint16_t crc16(const uint8_t *bytes, size_t size) {
  uint16_t crc = 0xffff;
  for (size_t n = 0; n < size; ++n) {
    crc ^= uint16_t(bytes[n]) << 8;
    for (unsigned b = 0; b < 8; ++b)
      crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
  }
  return crc;
}

bool runFrame(Vdrm_equalized_spi_tx &d, uint32_t sequence, uint8_t mode,
              uint8_t occupancy, int8_t symbol,
              const std::vector<Cell> &cells, uint64_t &cycles) {
  while (!d.frame_ready) { tick(d); ++cycles; }
  d.frame_sequence = sequence; d.frame_cell_count = cells.size();
  d.frame_robustness_mode = mode; d.frame_spectrum_occupancy = occupancy;
  d.frame_symbol_id = uint8_t(symbol); d.frame_valid = 1;
  tick(d); ++cycles; d.frame_valid = 0;
  for (const Cell &c : cells) {
    while (!d.cell_ready) { tick(d); ++cycles; }
    d.cell_i_q8 = uint16_t(c.i); d.cell_q_q8 = uint16_t(c.q);
    d.cell_channel_q8 = c.channel; d.cell_valid = 1;
    tick(d); ++cycles; d.cell_valid = 0;
  }

  std::vector<uint8_t> bytes;
  unsigned bitCount = 0;
  bool previousClock = d.spi_clk;
  uint8_t byte = 0;
  const size_t expectedBytes = 16 + 6 * cells.size() + 2;
  for (uint64_t guard = 0; guard < 2000000 && bytes.size() < expectedBytes; ++guard) {
    tick(d); ++cycles;
    if (!d.spi_cs_n && !previousClock && d.spi_clk) {
      byte = uint8_t((byte << 1) | d.spi_data);
      if (++bitCount == 8) { bytes.push_back(byte); byte = 0; bitCount = 0; }
    }
    previousClock = d.spi_clk;
  }
  if (bytes.size() != expectedBytes || bitCount != 0) {
    std::fprintf(stderr, "SPI length mismatch got=%zu expected=%zu bits=%u\n",
                 bytes.size(), expectedBytes, bitCount); return false;
  }
  while (!d.frame_done) { tick(d); ++cycles; }
  bool pass = bytes[0] == 'D' && bytes[1] == 'E' && bytes[2] == 'Q' &&
              bytes[3] == '1' && bytes[4] == 1 && bytes[5] == mode &&
              bytes[6] == occupancy && bytes[7] == 1;
  const uint32_t gotSequence = uint32_t(bytes[8]) << 24 |
      uint32_t(bytes[9]) << 16 | uint32_t(bytes[10]) << 8 | bytes[11];
  const uint16_t gotCount = uint16_t(bytes[12]) << 8 | bytes[13];
  const int16_t gotSymbol = int16_t(uint16_t(bytes[14]) << 8 | bytes[15]);
  pass &= gotSequence == sequence && gotCount == cells.size() && gotSymbol == symbol;
  for (size_t n = 0; n < cells.size(); ++n) {
    const size_t p = 16 + 6 * n;
    pass &= int16_t(uint16_t(bytes[p]) << 8 | bytes[p + 1]) == cells[n].i;
    pass &= int16_t(uint16_t(bytes[p + 2]) << 8 | bytes[p + 3]) == cells[n].q;
    pass &= (uint16_t(uint16_t(bytes[p + 4]) << 8 | bytes[p + 5]) ==
             cells[n].channel);
  }
  const uint16_t expectedCrc = crc16(bytes.data(), bytes.size() - 2);
  const uint16_t gotCrc = uint16_t(bytes[bytes.size() - 2]) << 8 | bytes.back();
  pass &= gotCrc == expectedCrc && !d.format_error;
  if (!pass)
    std::fprintf(stderr, "SPI content mismatch seq=%u crc=%04x expected=%04x\n",
                 sequence, gotCrc, expectedCrc);
  return pass;
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  Vdrm_equalized_spi_tx d;
  d.reset_n = 0; d.frame_valid = 0; d.cell_valid = 0;
  for (unsigned n = 0; n < 8; ++n) tick(d);
  d.reset_n = 1;
  uint64_t cycles = 0;
  bool pass = runFrame(d, 0x12345678, 1, 3, -11,
                       {{-32768, 32767, 0xffff}}, cycles);
  std::vector<Cell> cells(207);
  uint32_t state = 0x91e10da5;
  for (Cell &c : cells) {
    state ^= state << 13; state ^= state >> 17; state ^= state << 5;
    c.i = int16_t(state); c.q = int16_t(state >> 16);
    c.channel = uint16_t(state ^ 0xa55a);
  }
  pass &= runFrame(d, 0x89abcdef, 0, 2, 14, cells, cycles);
  std::printf("verilator-equalized-spi frames=2 cells=208 cycles=%llu "
              "wire=DEQ1/Q8.8 crc=CCITT-FALSE verdict=%s\n",
              static_cast<unsigned long long>(cycles), pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
