#include <verilated.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vms9280_ddc_24k.h"

namespace {
constexpr double kPi = 3.14159265358979323846;
#ifndef DDC_ADC_RATE
#define DDC_ADC_RATE 30720000.0
#endif
#ifndef DDC_OUTPUT_RATE
#define DDC_OUTPUT_RATE 24000.0
#endif
#ifndef DDC_TUNE_WORD
#define DDC_TUNE_WORD 108772284u
#endif
#ifndef DDC_CLOCKS_PER_OUTPUT
#define DDC_CLOCKS_PER_OUTPUT 1280u
#endif
constexpr double kAdcRate = DDC_ADC_RATE;
constexpr double kOutputRate = DDC_OUTPUT_RATE;
constexpr uint32_t kTuneWord = DDC_TUNE_WORD;
constexpr double kTune = double(kTuneWord) * kAdcRate / 4294967296.0;

struct ComplexSample { double i, q; };
struct RunResult {
  std::vector<ComplexSample> samples;
  uint64_t clocks = 0;
  uint64_t hold_violations = 0;
  uint32_t otr_count = 0;
  bool otr_sticky = false;
  bool overrun = false;
};

void tick(Vms9280_ddc_24k &dut) {
  dut.clk = 0; dut.eval();
  dut.clk = 1; dut.eval();
}

RunResult runTone(double offset_hz, double amplitude, size_t skip,
                  size_t wanted, bool exercise_status) {
  Vms9280_ddc_24k dut;
  dut.reset_n = 0; dut.adc_data = 512; dut.adc_otr = 0;
  dut.phase_increment = kTuneWord; dut.clear_status = 0; dut.iq_ready = 1;
  for (unsigned n = 0; n < 32; ++n) tick(dut);
  dut.reset_n = 1;

  RunResult result;
  double phase = 0.0;
  const double step = 2.0 * kPi * (kTune + offset_hz) / kAdcRate;
  bool holding = false;
  int16_t held_i = 0, held_q = 0;
  size_t seen = 0;
  const uint64_t limit = uint64_t(skip + wanted + 100) *
                         DDC_CLOCKS_PER_OUTPUT;
  for (uint64_t cycle = 0; cycle < limit && result.samples.size() < wanted;
       ++cycle) {
    const long code = std::lround(512.0 + amplitude * std::cos(phase));
    dut.adc_data = uint16_t(std::clamp<long>(code, 0, 1023));
    dut.adc_otr = exercise_status && cycle >= 100 && cycle < 110;
    dut.iq_ready = cycle % 19 != 7;
    dut.eval();
    if (holding && (!dut.iq_valid || int16_t(dut.iq_i) != held_i ||
                    int16_t(dut.iq_q) != held_q))
      ++result.hold_violations;
    const bool accepted = dut.iq_valid && dut.iq_ready;
    holding = dut.iq_valid && !dut.iq_ready;
    held_i = int16_t(dut.iq_i); held_q = int16_t(dut.iq_q);
    tick(dut);
    phase += step;
    if (phase >= 2.0 * kPi) phase -= 2.0 * kPi;
    if (accepted && seen++ >= skip)
      result.samples.push_back({double(held_i), double(held_q)});
    result.clocks = cycle + 1;
  }
  result.otr_count = dut.otr_count;
  result.otr_sticky = dut.otr_sticky;
  result.overrun = dut.output_overrun;
  dut.final();
  return result;
}

double toneAmplitude(const std::vector<ComplexSample> &samples, double hz) {
  double real = 0.0, imag = 0.0;
  for (size_t n = 0; n < samples.size(); ++n) {
    const double angle = -2.0 * kPi * hz * double(n) / kOutputRate;
    const double c = std::cos(angle), s = std::sin(angle);
    real += samples[n].i * c - samples[n].q * s;
    imag += samples[n].i * s + samples[n].q * c;
  }
  return samples.empty() ? 0.0 : std::hypot(real, imag) / samples.size();
}

double largestOtherBin(const std::vector<ComplexSample> &samples,
                       int wanted_bin) {
  double largest = 0.0;
  const int bins = int(samples.size());
  for (int bin = 0; bin < bins; ++bin) {
    const int signed_bin = bin <= bins / 2 ? bin : bin - bins;
    if (std::abs(signed_bin - wanted_bin) <= 1) continue;
    largest = std::max(largest, toneAmplitude(
        samples, double(signed_bin) * kOutputRate / double(bins)));
  }
  return largest;
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  constexpr size_t kSkip = 300;
  constexpr size_t kSamples = 960;
  const RunResult pass1 = runTone(1000.0, 400.0, kSkip, kSamples, true);
  const RunResult pass5 = runTone(5000.0, 400.0, kSkip, kSamples, false);
  const RunResult stop20 = runTone(20000.0, 400.0, kSkip, kSamples, false);
  const RunResult cicAlias43 = runTone(43000.0, 400.0, kSkip, kSamples, false);
  const double a1 = toneAmplitude(pass1.samples, 1000.0);
  const double a5 = toneAmplitude(pass5.samples, 5000.0);
  /* 20 kHz aliases to -4 kHz after the final /2. */
  const double a20 = toneAmplitude(stop20.samples, -4000.0);
  /* 43 kHz is the closest CIC alias image of the +5 kHz pass-band edge. */
  const double a43 = toneAmplitude(cicAlias43.samples, -5000.0);
  const double largest_spur = largestOtherBin(pass1.samples, 40);
  const double sfdr_db = 20.0 * std::log10(std::max(a1, 1e-12) /
                                           std::max(largest_spur, 1e-12));
  const double droop_db = 20.0 * std::log10(std::max(a5, 1e-12) /
                                            std::max(a1, 1e-12));
  const double rejection_db = 20.0 * std::log10(std::max(a20, 1e-12) /
                                                std::max(a1, 1e-12));
  const double cic_alias_rejection_db =
      20.0 * std::log10(std::max(a43, 1e-12) / std::max(a1, 1e-12));
  const bool sizes = pass1.samples.size() == kSamples &&
                     pass5.samples.size() == kSamples &&
                     stop20.samples.size() == kSamples &&
                     cicAlias43.samples.size() == kSamples;
  const bool pass = sizes && a1 > 1000.0 && droop_db > -1.25 && droop_db < 0.25 &&
                    rejection_db < -60.0 && cic_alias_rejection_db < -50.0 &&
                    sfdr_db > 48.0 &&
                    pass1.hold_violations == 0 &&
                    pass5.hold_violations == 0 && stop20.hold_violations == 0 &&
                    cicAlias43.hold_violations == 0 &&
                    pass1.otr_count == 10 && pass1.otr_sticky &&
                    !pass1.overrun && !pass5.overrun && !stop20.overrun;
  std::printf("verilator-ms9280-ddc tune=%.6fHz samples=%zu "
              "gain1k=%.3f gain5k=%.3f droop5k-db=%.3f "
              "alias20k=%.6f rejection-db=%.3f "
              "cic-alias43k=%.6f cic-rejection-db=%.3f sfdr-db=%.3f "
              "hold-violations=%llu "
              "otr-count=%u otr-sticky=%u overrun=%u verdict=%s\n",
              kTune, pass1.samples.size(), a1, a5, droop_db, a20,
              rejection_db, a43, cic_alias_rejection_db, sfdr_db,
              static_cast<unsigned long long>(pass1.hold_violations),
              pass1.otr_count, pass1.otr_sticky, pass1.overrun,
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
