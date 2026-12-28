#ifndef DONGLESDR_DDC_H
#define DONGLESDR_DDC_H

#include <stdint.h>

enum {
    ADC_RATE = 640000,
    ADC_BLOCK = 1024,
    ADC_MID = 2048,
    DECIMATION = 16,
    IQ_RATE = ADC_RATE / DECIMATION,
    IQ_BLOCK = ADC_BLOCK / DECIMATION,
    FIR_HISTORY = 192
};

typedef struct {
    int16_t i;
    int16_t q;
} iq16_t;

/* Input points to the beginning of a block with FIR_HISTORY preceding words. */
void ddc_block(const uint32_t *input, iq16_t output[IQ_BLOCK]);
uint32_t stream_crc32(const void *data, unsigned length);

#endif
