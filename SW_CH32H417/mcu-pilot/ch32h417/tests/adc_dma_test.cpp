#include "dream_ch32_adc_dma.h"
#include <cassert>
#include <cstdio>

int main() {
  for (unsigned n = 800u; n <= 1600u; n *= 2u) {
    // At every stable DMA position, only the opposite bank may be read.
    for (unsigned left = 1; left <= 2 * n; ++left) {
      const int completed = left <= n ? 0 : 1;
      const unsigned event = completed ? DREAM_ADC_DMA_FULL : DREAM_ADC_DMA_HALF;
      assert(dream_ch32_adc_completed_bank(event, left, n) == completed);
      assert(!dream_ch32_adc_bank_readable(1u - completed, left, n));
      assert(dream_ch32_adc_completed_bank(event ^ 3u, left, n) == -1);
      assert(dream_ch32_adc_completed_bank(3, left, n) == -1);
    }
    assert(dream_ch32_adc_completed_bank(0, n, n) == -1);
    assert(dream_ch32_adc_completed_bank(2, 0, n) == 1);
    assert(!dream_ch32_adc_bank_readable(0, 0, n));
    assert(dream_ch32_adc_completed_bank(2, 2 * n + 1, n) == -1);
    // A delayed HT IRQ after DMA has wrapped must not read the active bank.
    assert(dream_ch32_adc_completed_bank(1, 2 * n - 100, n) == -1);
    // An initially safe bank becomes unsafe if DMA advances during the DDC.
    assert(dream_ch32_adc_bank_readable(0, n - 50, n));
    assert(!dream_ch32_adc_bank_readable(0, 2 * n - 10, n));
    assert(dream_ch32_adc_bank_readable(1, 2 * n - 10, n));
    assert(!dream_ch32_adc_bank_readable(1, n - 50, n));
  }
  std::puts("ADC DMA: half/full selection, delayed IRQs and ownership boundaries PASS");
}
