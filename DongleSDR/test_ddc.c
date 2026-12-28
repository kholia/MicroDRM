#include "ddc.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static const double tau = 6.2831853071795864769;

static void tone(int offset, double wanted_min, double wanted_max, double image_max)
{
    uint32_t samples[FIR_HISTORY + 2 * ADC_BLOCK];
    const double input_step = tau * (ADC_RATE / 4 + offset) / ADC_RATE;
    const double output_step = tau * offset / IQ_RATE;
    double real = 0, imag = 0, image_real = 0, image_imag = 0;

    for (int n = -FIR_HISTORY; n < 2 * ADC_BLOCK; ++n)
        samples[n + FIR_HISTORY] = (uint32_t)lround(ADC_MID + 1600 * cos(input_step * n));

    for (unsigned block = 0; block < 2; ++block) {
        iq16_t iq[IQ_BLOCK];
        ddc_block(samples + FIR_HISTORY + block * ADC_BLOCK, iq);
        for (unsigned j = 0; j < IQ_BLOCK; ++j) {
            double phase = output_step * (block * IQ_BLOCK + j);
            double c = cos(phase), s = sin(phase);
            real += iq[j].i * c + iq[j].q * s;
            imag += iq[j].q * c - iq[j].i * s;
            image_real += iq[j].i * c - iq[j].q * s;
            image_imag += iq[j].q * c + iq[j].i * s;
        }
    }

    double wanted = hypot(real, imag) / (2 * IQ_BLOCK);
    double image = hypot(image_real, image_imag) / (2 * IQ_BLOCK);
    assert(wanted >= wanted_min && wanted <= wanted_max);
    assert(image <= image_max);
}

int main(void)
{
    uint32_t samples[FIR_HISTORY + ADC_BLOCK];
    iq16_t iq[IQ_BLOCK];
    for (unsigned j = 0; j < FIR_HISTORY + ADC_BLOCK; ++j)
        samples[j] = ADC_MID;
    ddc_block(samples + FIR_HISTORY, iq);
    for (unsigned j = 0; j < IQ_BLOCK; ++j)
        assert(iq[j].i == 0 && iq[j].q == 0);

    tone(10000, 12700, 12900, 12);
    tone(-10000, 12700, 12900, 12);
    tone(30000, 0, 24, 12);
    assert(stream_crc32("123456789", 9) == UINT32_C(0xcbf43926));
    puts("DDC and CRC passed");
}
