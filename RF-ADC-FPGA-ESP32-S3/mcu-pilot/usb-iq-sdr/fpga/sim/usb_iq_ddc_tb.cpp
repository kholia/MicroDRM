#include <verilated.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Vad9226_ddc_48k.h"

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kAdcRate = 30000000.0;
constexpr double kOutputRate = 48000.0;
constexpr uint32_t kTuneWord = 113387137u;
constexpr double kTune = double(kTuneWord) * kAdcRate / 4294967296.0;

void tick(Vad9226_ddc_48k &dut) {
  dut.clk = 0; dut.eval();
  dut.clk = 1; dut.eval();
}

struct Sample { double i, q; };

std::vector<Sample> run(double offset_hz, double adc_amplitude,
                        size_t skip, size_t wanted) {
  Vad9226_ddc_48k dut;
  dut.reset_n = 0; dut.adc_data = 2048; dut.adc_otr = 0;
  dut.phase_increment = kTuneWord; dut.iq_ready = 1;
  for (int n = 0; n < 32; ++n) tick(dut);
  dut.reset_n = 1;
  double phase = 0;
  const double step = 2 * kPi * (kTune + offset_hz) / kAdcRate;
  size_t seen = 0;
  std::vector<Sample> out;
  for (uint64_t cycle = 0; cycle < (skip + wanted + 20) * 625ULL &&
                           out.size() < wanted; ++cycle) {
    const long code = std::lround(2048.0 + adc_amplitude * std::cos(phase));
    dut.adc_data = uint16_t(std::clamp<long>(code, 0, 4095));
    dut.eval();
    const bool accepted = dut.iq_valid && dut.iq_ready;
    const int16_t i = int16_t(dut.iq_i), q = int16_t(dut.iq_q);
    tick(dut);
    phase += step;
    if (phase >= 2 * kPi) phase -= 2 * kPi;
    if (accepted && seen++ >= skip) out.push_back({double(i), double(q)});
  }
  return out;
}

double amplitude(const std::vector<Sample> &samples, double hz) {
  double re = 0, im = 0;
  for (size_t n = 0; n < samples.size(); ++n) {
    const double a = -2 * kPi * hz * double(n) / kOutputRate;
    re += samples[n].i * std::cos(a) - samples[n].q * std::sin(a);
    im += samples[n].i * std::sin(a) + samples[n].q * std::cos(a);
  }
  return samples.empty() ? 0 : std::hypot(re, im) / samples.size();
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  const auto wanted = run(1000.0, 200.0, 160, 480);
  const auto weak = run(1000.0, 3.0, 160, 480);
  /* 30 kHz is already outside the 48-ksps Nyquist band and folds to -18 kHz.
     It is a much harder and more honest alias test than a tone beside the
     CIC's exact 48-kHz null. */
  const auto image = run(30000.0, 200.0, 160, 480);
  const double wanted_amp = amplitude(wanted, 1000.0);
  const double weak_amp = amplitude(weak, 1000.0);
  const double image_amp = amplitude(image, -18000.0);
  const double rejection = 20 * std::log10(std::max(image_amp, 1e-12) /
                                            std::max(wanted_amp, 1e-12));
  const bool pass = wanted.size() == 480 && weak.size() == 480 &&
                    image.size() == 480 && wanted_amp > 4000 &&
                    weak_amp > 50 && rejection < -30.0;
  std::printf("verilator-usb-iq-ddc tune=%.3fHz output=48ksps gain1k=%.2f "
              "weak3code=%.2f alias30k=%.4f rejection-db=%.2f verdict=%s\n",
              kTune, wanted_amp, weak_amp, image_amp, rejection,
              pass ? "PASS" : "FAIL");
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
