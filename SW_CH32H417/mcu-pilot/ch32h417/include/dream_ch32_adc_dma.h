#ifndef DREAM_CH32_ADC_DMA_H
#define DREAM_CH32_ADC_DMA_H
#include <stdint.h>

/* Circular DMA contains two equally sized banks. The completed bank is
   selected by the hardware event, never by the number of IRQs serviced.
   CNTR identifies which bank DMA still owns. At terminal count zero the
   just-completed upper bank is readable until DMA reaches it again; the
   lower bank is about to be reused and remains unsafe. */
enum { DREAM_ADC_DMA_HALF = 1, DREAM_ADC_DMA_FULL = 2 };
static inline int dream_ch32_adc_bank_readable(
    unsigned bank, uint32_t remaining, uint32_t bank_samples) {
  if (remaining > 2u * bank_samples) return 0;
  if (!remaining) return bank == 1;
  return bank == 0 ? remaining <= bank_samples :
         bank == 1 ? remaining > bank_samples : 0;
}
static inline int dream_ch32_adc_completed_bank(
    unsigned events, uint32_t remaining, uint32_t bank_samples) {
  const int bank = events == DREAM_ADC_DMA_HALF ? 0 :
                   events == DREAM_ADC_DMA_FULL ? 1 : -1;
  return bank >= 0 && dream_ch32_adc_bank_readable(
      (unsigned)bank, remaining, bank_samples) ? bank : -1;
}
#endif
