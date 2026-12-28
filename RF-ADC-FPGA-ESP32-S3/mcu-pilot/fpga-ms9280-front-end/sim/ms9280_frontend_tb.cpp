#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "Vms9280_frontend_probe.h"
#include "verilated.h"

namespace {

constexpr double kAdcRate = 30720000.0;
constexpr double kPi = 3.14159265358979323846;

void tick(Vms9280_frontend_probe &dut, VerilatedContext &context) {
  dut.adc_clk = 0;
  dut.eval();
  context.timeInc(1);
  dut.adc_clk = 1;
  dut.eval();
  context.timeInc(1);
}

uint64_t parseCycles(int argc, char **argv) {
  if (argc == 1)
    return 3072000;  // 100 ms: enough for three complete Mode-A symbols.
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s [adc-clock-cycles]\n", argv[0]);
    std::exit(2);
  }
  char *end = nullptr;
  const unsigned long long value = std::strtoull(argv[1], &end, 0);
  if (end == argv[1] || *end != '\0' || value < 4096) {
    std::fprintf(stderr, "invalid cycle count: %s\n", argv[1]);
    std::exit(2);
  }
  return value;
}

}  // namespace

int main(int argc, char **argv) {
  VerilatedContext context;
  context.commandArgs(argc, argv);
  Vms9280_frontend_probe dut{&context};

  dut.reset_n = 0;
  dut.stream_ready = 1;
  dut.adc_data = 128;
  for (int i = 0; i < 8; ++i)
    tick(dut, context);
  dut.reset_n = 1;

  const uint64_t cycles = parseCycles(argc, argv);
  uint64_t samples24k = 0;
  uint64_t acceptedBits = 0;
  uint64_t streamHash = UINT64_C(1469598103934665603);
  bool held = false;
  bool heldData = false;
  uint64_t holdViolations = 0;
  double carrierPhase = 0.0;
  double interfererPhase = 0.0;
  const double carrierStep = 2.0 * kPi * 778000.0 / kAdcRate;
  const double interfererStep = 2.0 * kPi * 781125.0 / kAdcRate;
  const auto begin = std::chrono::steady_clock::now();

  for (uint64_t cycle = 0; cycle < cycles; ++cycle) {
    const long adc = std::lround(128.0 + 48.0 * std::cos(carrierPhase) +
                                6.0 * std::cos(interfererPhase));
    dut.adc_data = static_cast<uint8_t>(std::clamp<long>(adc, 0, 255));
    dut.stream_ready = cycle % 7 != 0;
    if (held && (!dut.stream_valid || dut.stream_data != heldData))
      ++holdViolations;
    const bool accepted = dut.stream_valid && dut.stream_ready;
    const bool acceptedData = dut.stream_data;
    held = dut.stream_valid && !dut.stream_ready;
    heldData = dut.stream_data;
    tick(dut, context);
    carrierPhase += carrierStep;
    interfererPhase += interfererStep;
    if (carrierPhase >= 2.0 * kPi)
      carrierPhase -= 2.0 * kPi;
    if (interfererPhase >= 2.0 * kPi)
      interfererPhase -= 2.0 * kPi;

    if (dut.sample_24k)
      ++samples24k;
    if (accepted) {
      ++acceptedBits;
      streamHash ^= static_cast<uint64_t>(acceptedData);
      streamHash *= UINT64_C(1099511628211);
    }
  }
  dut.final();

  const double elapsed = std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - begin)
                             .count();
  const uint64_t nominal = cycles / 1280;
  const bool rateOkay = samples24k + 32 >= nominal && samples24k <= nominal + 2;
  const bool outputAlive = acceptedBits >= 32;
  const bool handshakeOkay = holdViolations == 0;
  std::printf(
      "verilator-smoke cycles=%llu wall=%.3fs rate=%.1f Mcycles/s "
      "samples24k=%llu nominal=%llu accepted-bits=%llu complete-words=%llu "
      "hold-violations=%llu stream-hash=%016llx "
      "verdict=%s\n",
      static_cast<unsigned long long>(cycles), elapsed,
      elapsed > 0.0 ? cycles / elapsed / 1.0e6 : 0.0,
      static_cast<unsigned long long>(samples24k),
      static_cast<unsigned long long>(nominal),
      static_cast<unsigned long long>(acceptedBits),
      static_cast<unsigned long long>(acceptedBits / 32),
      static_cast<unsigned long long>(holdViolations),
      static_cast<unsigned long long>(streamHash),
      rateOkay && outputAlive && handshakeOkay ? "PASS" : "FAIL");
  if (!rateOkay)
    std::fprintf(stderr, "24 ksps cadence is outside startup tolerance\n");
  if (!outputAlive)
    std::fprintf(stderr, "serialized output never became valid\n");
  if (!handshakeOkay)
    std::fprintf(stderr, "serialized output changed while backpressured\n");
  return rateOkay && outputAlive && handshakeOkay ? 0 : 1;
}
