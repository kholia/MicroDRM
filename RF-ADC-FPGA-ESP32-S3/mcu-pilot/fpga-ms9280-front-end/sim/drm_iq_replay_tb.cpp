#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

#include "Vdrm_iq_ingress.h"
#include "verilated.h"

namespace {

void tick(Vdrm_iq_ingress &dut, VerilatedContext &context) {
  dut.clk = 0;
  dut.eval();
  context.timeInc(1);
  dut.clk = 1;
  dut.eval();
  context.timeInc(1);
}

void hashByte(uint64_t &hash, uint8_t value) {
  hash ^= value;
  hash *= UINT64_C(1099511628211);
}

void hashSample(uint64_t &hash, int16_t i, int16_t q) {
  hashByte(hash, static_cast<uint8_t>(i));
  hashByte(hash, static_cast<uint8_t>(static_cast<uint16_t>(i) >> 8));
  hashByte(hash, static_cast<uint8_t>(q));
  hashByte(hash, static_cast<uint8_t>(static_cast<uint16_t>(q) >> 8));
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s fixture.cs8\n", argv[0]);
    return 2;
  }
  std::ifstream input(argv[1], std::ios::binary);
  if (!input) {
    std::perror(argv[1]);
    return 2;
  }
  const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),
                                   std::istreambuf_iterator<char>()};
  if (bytes.empty() || bytes.size() % 2 != 0) {
    std::fprintf(stderr, "invalid interleaved CS8 input\n");
    return 2;
  }

  VerilatedContext context;
  context.commandArgs(argc, argv);
  Vdrm_iq_ingress dut{&context};
  dut.reset_n = 0;
  dut.input_valid = 0;
  dut.output_ready = 0;
  for (int cycle = 0; cycle < 8; ++cycle)
    tick(dut, context);
  dut.reset_n = 1;

  std::deque<std::pair<int16_t, int16_t>> expected;
  size_t offset = 0;
  uint64_t cycles = 0;
  uint64_t accepted = 0;
  uint64_t inputHash = UINT64_C(1469598103934665603);
  uint64_t outputHash = UINT64_C(1469598103934665603);
  bool held = false;
  int16_t heldI = 0;
  int16_t heldQ = 0;
  uint64_t holdViolations = 0;
  uint64_t dataMismatches = 0;
  const uint64_t maximumCycles = bytes.size() * 4 + 1024;

  while ((offset != bytes.size() || dut.output_valid || !expected.empty()) &&
         cycles < maximumCycles) {
    const bool haveInput = offset != bytes.size();
    dut.input_valid = haveInput && cycles % 13 != 0;
    if (haveInput) {
      dut.input_i = bytes[offset];
      dut.input_q = bytes[offset + 1];
    }
    dut.output_ready = cycles % 11 != 0;
    dut.eval();  // Settle ready/valid after changing combinational inputs.

    if (held && (!dut.output_valid ||
                 static_cast<int16_t>(dut.output_i) != heldI ||
                 static_cast<int16_t>(dut.output_q) != heldQ))
      ++holdViolations;
    const bool takeInput = dut.input_valid && dut.input_ready;
    const bool takeOutput = dut.output_valid && dut.output_ready;
    const int16_t actualI = static_cast<int16_t>(dut.output_i);
    const int16_t actualQ = static_cast<int16_t>(dut.output_q);
    held = dut.output_valid && !dut.output_ready;
    heldI = actualI;
    heldQ = actualQ;

    if (takeOutput) {
      if (expected.empty()) {
        ++dataMismatches;
      } else {
        const auto wanted = expected.front();
        expected.pop_front();
        if (wanted.first != actualI || wanted.second != actualQ)
          ++dataMismatches;
        hashSample(outputHash, actualI, actualQ);
        ++accepted;
      }
    }
    if (takeInput) {
      const int16_t expectedI = static_cast<int16_t>(
          static_cast<int8_t>(bytes[offset]) * 256);
      const int16_t expectedQ = static_cast<int16_t>(
          static_cast<int8_t>(bytes[offset + 1]) * 256);
      expected.emplace_back(expectedI, expectedQ);
      hashSample(inputHash, expectedI, expectedQ);
      offset += 2;
    }
    tick(dut, context);
    ++cycles;
  }
  dut.final();

  const uint64_t complexSamples = bytes.size() / 2;
  const bool pass = offset == bytes.size() && expected.empty() &&
                    !dut.output_valid && accepted == complexSamples &&
                    inputHash == outputHash && dataMismatches == 0 &&
                    holdViolations == 0;
  std::printf(
      "verilator-iq-replay bytes=%llu complex=%llu accepted=%llu cycles=%llu "
      "input-hash=%016llx output-hash=%016llx mismatches=%llu "
      "hold-violations=%llu verdict=%s\n",
      static_cast<unsigned long long>(bytes.size()),
      static_cast<unsigned long long>(complexSamples),
      static_cast<unsigned long long>(accepted),
      static_cast<unsigned long long>(cycles),
      static_cast<unsigned long long>(inputHash),
      static_cast<unsigned long long>(outputHash),
      static_cast<unsigned long long>(dataMismatches),
      static_cast<unsigned long long>(holdViolations), pass ? "PASS" : "FAIL");
  return pass ? 0 : 1;
}
