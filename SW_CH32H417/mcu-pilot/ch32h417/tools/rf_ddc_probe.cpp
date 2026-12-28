// Native shared-library entry point used by analyze_rf_precision.py.
#include "dream_ch32_rf_ddc.h"
extern "C" size_t convert_frame(const uint16_t *raw, size_t count, int16_t *out) {
  if (count % 8u != 0u) return 0;
  dream_ch32_rf_ddc state{};
  if (dream_ch32_rf_ddc_init(&state, 778000, 0)) return 0;
  size_t written = 0;
  for (size_t offset = 0; offset < count;) {
    const size_t chunk = count - offset < 800 ? count - offset : 800;
    written += dream_ch32_rf_ddc_process(&state, raw + offset, chunk,
        out + 2 * written, 20);
    offset += chunk;
  }
  return written;
}
