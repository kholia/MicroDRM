#include <verilated.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "Vcomplex_channel_fir_63.h"

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;

void tick(Vcomplex_channel_fir_63 &dut) {
  dut.clk = 0; dut.eval();
  dut.clk = 1; dut.eval();
}

double response(double frequency) {
  Vcomplex_channel_fir_63 dut;
  dut.reset_n = 0;
  dut.sample_valid = 0;
  dut.filtered_ready = 1;
  for (int n = 0; n < 8; ++n) tick(dut);
  dut.reset_n = 1;

  constexpr int kAmplitude = 10000;
  double magnitude_sum = 0;
  int measured = 0;
  for (int n = 0; n < 800; ++n) {
    while (!dut.sample_ready) tick(dut);
    const double phase = 2 * kPi * frequency * n / kRate;
    dut.sample_i = int16_t(std::lround(kAmplitude * std::cos(phase)));
    dut.sample_q = int16_t(std::lround(kAmplitude * std::sin(phase)));
    dut.sample_valid = 1;
    tick(dut);
    dut.sample_valid = 0;

    for (int wait = 0; wait < 400 && !dut.filtered_valid; ++wait) tick(dut);
    if (!dut.filtered_valid) return -1;
    if (n >= 160) {
      const auto i = int16_t(dut.filtered_i);
      const auto q = int16_t(dut.filtered_q);
      magnitude_sum += std::hypot(double(i), double(q));
      ++measured;
    }
    tick(dut);
  }
  return measured ? magnitude_sum / measured / kAmplitude : -1;
}
}  // namespace

int main(int argc, char **argv) {
  Verilated::commandArgs(argc, argv);
  const double gain1k = response(1000);
  const double gain5k = response(5000);
  const double gain8k = response(8000);
  const double gain9k = response(9000);
  const auto db = [](double value) {
    return 20 * std::log10(std::max(value, 1e-12));
  };
#ifdef PANORAMA_MODE
  const double gain11k = response(11000);
  const double gain11200 = response(11200);
  const double gain15k = response(15000);
  const auto cic5 = [](double frequency) {
    const double x = frequency / kRate;
    const double sinc = x == 0 ? 1.0 : std::sin(kPi * x) / (kPi * x);
    return std::pow(sinc, 5);
  };
  const double combined1k = gain1k * cic5(1000);
  const double combined5k = gain5k * cic5(5000);
  const double combined11k = gain11k * cic5(11000);
  const double combined11200 = gain11200 * cic5(11200);
  const double combined15k = gain15k * cic5(15000);
  const bool pass = std::abs(db(combined1k)) < 0.03 &&
                    std::abs(db(combined5k)) < 0.03 &&
                    std::abs(db(combined11k)) < 0.03 &&
                    std::abs(db(combined11200)) < 0.03 &&
                    db(combined15k) < -65.0;
  std::printf("verilator-panorama-fir combined-gain-db 1k=%.2f 5k=%.2f "
              "11k=%.2f 11.2k=%.2f 15k=%.2f verdict=%s\n",
              db(combined1k), db(combined5k), db(combined11k),
              db(combined11200), db(combined15k), pass ? "PASS" : "FAIL");
#else
  const bool pass = gain1k > 0.99 && gain1k < 1.01 && gain5k > 0.98 &&
                    gain8k < 0.01 && gain9k < 0.002;
  std::printf("verilator-channel-fir gain-db 1k=%.2f 5k=%.2f 8k=%.2f "
              "9k=%.2f verdict=%s\n", db(gain1k), db(gain5k),
              db(gain8k), db(gain9k), pass ? "PASS" : "FAIL");
#endif
  return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}
