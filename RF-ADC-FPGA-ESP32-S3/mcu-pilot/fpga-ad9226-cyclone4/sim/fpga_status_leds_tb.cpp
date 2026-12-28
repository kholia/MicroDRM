#include "Vfpga_status_leds.h"

#include <cstdint>
#include <cstdio>

static void tick(Vfpga_status_leds &dut) {
  dut.clk = 0;
  dut.eval();
  dut.clk = 1;
  dut.eval();
}

static bool led_on(const Vfpga_status_leds &dut, unsigned index) {
  return ((dut.led_n >> index) & 1u) == 0;
}

static int require(bool condition, const char *message) {
  if (condition)
    return 0;
  std::fprintf(stderr, "status LED regression failed: %s\n", message);
  return 1;
}

int main() {
  Vfpga_status_leds dut;
  dut.reset_n = 0;
  dut.adc_data = 0;
  dut.adc_otr = 0;
  dut.otr_sticky = 0;
  dut.ddc_overrun = 0;
  dut.fft_overflow = 0;
  dut.format_error = 0;
  dut.frame_done = 0;
  tick(dut);
  if (require((dut.led_n & 0x1f) == 0x1f,
              "all indicators must be off during reset"))
    return 1;

  dut.reset_n = 1;
  for (unsigned n = 0; n < 8; ++n) {
    dut.adc_data = n + 1;
    tick(dut);
  }
  if (require(led_on(dut, 3), "ADC activity was not detected") ||
      require(led_on(dut, 2), "healthy ADC did not assert OK"))
    return 1;

  for (unsigned n = 0; n < 8; ++n)
    tick(dut);
  if (require(!led_on(dut, 3), "static ADC bus still reports activity") ||
      require(!led_on(dut, 2), "static ADC bus still reports healthy"))
    return 1;

  for (unsigned n = 0; n < 8; ++n) {
    dut.adc_data ^= 1;
    tick(dut);
  }
  dut.adc_otr = 1;
  dut.eval();
  if (require(led_on(dut, 1), "OTR did not light the fault LED") ||
      require(!led_on(dut, 2), "OTR did not extinguish ADC OK"))
    return 1;
  dut.adc_otr = 0;

  dut.frame_done = 1;
  tick(dut);
  dut.frame_done = 0;
  for (unsigned n = 0; n < 7; ++n)
    tick(dut);
  if (require(led_on(dut, 0), "completed DFT1 frame was not displayed"))
    return 1;
  for (unsigned n = 0; n < 8; ++n)
    tick(dut);
  if (require(!led_on(dut, 0), "stale DFT1 activity did not clear"))
    return 1;

  std::puts("PASS: active-low heartbeat/ADC/OK/fault/DFT1 LED semantics");
  return 0;
}
