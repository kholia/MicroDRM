#include <verilated.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "Vdrm_frame_ingress.h"

namespace {
uint64_t fnv1a(const std::vector<uint8_t> &bytes) {
  uint64_t hash = UINT64_C(1469598103934665603);
  for (uint8_t byte : bytes) {
    hash ^= byte;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

void tick(Vdrm_frame_ingress &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s INPUT.frames OUTPUT.frames\n", argv[0]);
    return 2;
  }
  std::ifstream input_file(argv[1], std::ios::binary);
  if (!input_file) {
    std::perror(argv[1]);
    return 2;
  }
  const std::vector<uint8_t> input{
      std::istreambuf_iterator<char>(input_file),
      std::istreambuf_iterator<char>()};
  if (input.empty()) {
    std::fprintf(stderr, "empty input capture: %s\n", argv[1]);
    return 2;
  }

  Vdrm_frame_ingress dut;
  dut.reset_n = 0;
  dut.in_valid = 0;
  dut.out_ready = 0;
  tick(dut);
  tick(dut);
  dut.reset_n = 1;

  std::vector<uint8_t> output;
  output.reserve(input.size());
  size_t sent = 0;
  uint64_t cycles = 0;
  uint64_t stalls = 0;
  while (output.size() != input.size()) {
    // Deterministic gaps exercise both producer and consumer backpressure.
    const bool source_gap = (cycles % 29u) == 7u;
    const bool sink_stall = (cycles % 17u) == 3u || (cycles % 41u) == 11u;
    dut.in_valid = sent < input.size() && !source_gap;
    dut.in_data = sent < input.size() ? input[sent] : 0;
    dut.out_ready = !sink_stall;
    dut.eval();
    const bool accepted_input = dut.in_valid && dut.in_ready;
    const bool accepted_output = dut.out_valid && dut.out_ready;
    const uint8_t output_byte = dut.out_data;
    if (dut.out_valid && !dut.out_ready)
      ++stalls;
    tick(dut);
    if (accepted_input)
      ++sent;
    if (accepted_output)
      output.push_back(output_byte);
    if (++cycles > input.size() * 4u + 100u) {
      std::fprintf(stderr, "RTL transport did not drain\n");
      return 1;
    }
  }

  if (output != input) {
    size_t mismatch = 0;
    while (mismatch < output.size() && output[mismatch] == input[mismatch])
      ++mismatch;
    std::fprintf(stderr, "RTL frame mismatch at byte %zu\n", mismatch);
    return 1;
  }
  const std::filesystem::path output_path(argv[2]);
  std::filesystem::create_directories(output_path.parent_path());
  std::ofstream output_file(output_path, std::ios::binary);
  output_file.write(reinterpret_cast<const char *>(output.data()),
                    static_cast<std::streamsize>(output.size()));
  if (!output_file) {
    std::perror(argv[2]);
    return 2;
  }
  std::printf(
      "PASS: Verilated DOFM transport bytes=%zu cycles=%llu stalls=%llu "
      "input-hash=%016llx output-hash=%016llx\n",
      input.size(), static_cast<unsigned long long>(cycles),
      static_cast<unsigned long long>(stalls),
      static_cast<unsigned long long>(fnv1a(input)),
      static_cast<unsigned long long>(fnv1a(output)));
  return 0;
}
