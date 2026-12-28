#ifndef DREAM_CH32_BANKED_IQ_H
#define DREAM_CH32_BANKED_IQ_H
#include <stddef.h>
#include <stdint.h>

/* The H743 port uses the same logical-ring/physical-bank separation. An
   ADC block or foreground read must stop at the returned bank boundary. */
template <size_t PrimaryPairs, size_t SpillPairs>
inline uint32_t *dream_ch32_banked_iq_span(uint32_t counter,
    uint32_t *primary, uint32_t *spill, size_t *available) {
  constexpr size_t capacity = PrimaryPairs + SpillPairs;
  static_assert(capacity && !(capacity & (capacity - 1)), "power-of-two ring");
  const size_t index = counter & (capacity - 1);
  if (index < PrimaryPairs) {
    *available = PrimaryPairs - index;
    return primary + index;
  }
  *available = capacity - index;
  return spill + (index - PrimaryPairs);
}
#endif
