#ifndef DREAM_CH32H417_TINY_INFLATE_H
#define DREAM_CH32H417_TINY_INFLATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One-shot RFC 1951 decoder. Returns zero on success. */
int dream_tiny_inflate_raw(uint8_t *output, size_t output_capacity,
                           size_t *output_size, const uint8_t *input,
                           size_t input_size);

#ifdef __cplusplus
}
#endif

#endif
