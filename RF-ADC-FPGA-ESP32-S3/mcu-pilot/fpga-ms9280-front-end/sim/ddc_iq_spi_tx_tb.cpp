#include <verilated.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "Vddc_iq_spi_tx.h"

namespace {
uint16_t crc16(const std::array<uint8_t, 8> &bytes) {
  uint16_t crc = 0xffff;
  for (uint8_t byte : bytes) {
    for (int bit = 7; bit >= 0; --bit) {
      const bool feedback = ((crc >> 15) & 1u) ^ ((byte >> bit) & 1u);
      crc = uint16_t(crc << 1);
      if (feedback) crc ^= 0x1021;
    }
  }
  return crc;
}

void clock(Vddc_iq_spi_tx &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}

bool sendAndCheck(Vddc_iq_spi_tx &dut, uint8_t sequence, uint8_t flags,
                  int16_t i, int16_t q) {
  while (!dut.iq_ready) clock(dut);
  dut.flags = flags;
  dut.iq_i = uint16_t(i);
  dut.iq_q = uint16_t(q);
  dut.iq_valid = 1;
  clock(dut);
  dut.iq_valid = 0;

  std::array<uint8_t, 10> received{};
  unsigned bits = 0;
  bool previous_clock = dut.spi_clk;
  for (unsigned cycles = 0; cycles < 4096 && bits < 80; ++cycles) {
    clock(dut);
    if (!dut.spi_cs_n && !previous_clock && dut.spi_clk) {
      received[bits / 8] |= uint8_t(dut.spi_data) << (7 - bits % 8);
      ++bits;
    }
    previous_clock = dut.spi_clk;
  }

  const std::array<uint8_t, 8> payload = {
      0xd2, 0x4c, sequence, flags,
      uint8_t(uint16_t(i) >> 8), uint8_t(i),
      uint8_t(uint16_t(q) >> 8), uint8_t(q)};
  const uint16_t expected_crc = crc16(payload);
  bool pass = bits == 80;
  for (unsigned n = 0; n < payload.size(); ++n)
    pass &= received[n] == payload[n];
  pass &= received[8] == uint8_t(expected_crc >> 8);
  pass &= received[9] == uint8_t(expected_crc);
  if (!pass) {
    std::fprintf(stderr,
                 "SPI frame %u mismatch: bits=%u crc=%02x%02x expected=%04x\n",
                 sequence, bits, received[8], received[9], expected_crc);
  }
  return pass;
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  Vddc_iq_spi_tx dut;
  dut.reset_n = 0;
  dut.iq_valid = 0;
  dut.flags = 0;
  dut.iq_i = 0;
  dut.iq_q = 0;
  for (unsigned n = 0; n < 8; ++n) clock(dut);
  dut.reset_n = 1;

  bool pass = sendAndCheck(dut, 0, 0x03, int16_t(0x1234), int16_t(-2));
  pass &= sendAndCheck(dut, 1, 0x00, int16_t(-32768), int16_t(32767));
  pass &= sendAndCheck(dut, 2, 0xa5, int16_t(-1234), int16_t(5678));
  dut.final();
  std::printf("verilator-ddc-spi frames=3 bits-per-frame=80 crc=CCITT-FALSE "
              "verdict=%s\n", pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
