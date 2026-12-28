#include "ddc.h"

/* 193-tap Blackman-windowed sinc, 20 kHz cutoff at 640 kHz, Q15.
 * Symmetric taps folded and signed for the Fs/4 mixer. */
static const int16_t i_taps[FIR_HISTORY / 4] = {
        0,     0,     0,     0,    -1,     1,    -1,     1,
        0,    -2,     4,    -7,    10,   -11,    10,    -7,
        0,    10,   -21,    33,   -41,    44,   -39,    25,
        0,   -32,    68,  -102,   125,  -131,   114,   -70,
        0,    89,  -185,   274,  -336,   353,  -309,   192,
        0,  -261,   577,  -922,  1267, -1581,  1831, -1992,
};
static const int16_t q_taps[FIR_HISTORY / 4] = {
        0,     0,     0,     1,    -1,     1,    -1,     1,
        1,    -3,     6,    -8,    11,   -11,     9,    -4,
       -5,    15,   -27,    37,   -44,    43,   -33,    13,
       15,   -50,    86,  -115,   131,  -126,    95,   -38,
      -43,   137,  -232,   310,  -351,   339,  -260,   105,
      123,  -414,   747, -1097,  1430, -1715,  1924, -2034,
};
enum { CENTER_TAP = 2048 };

static int16_t pcm16(int32_t value)
{
    value >>= 11; /* Q15 taps, with 16x gain on the ADC counts. */
    if (value > INT16_MAX)
        return INT16_MAX;
    if (value < INT16_MIN)
        return INT16_MIN;
    return (int16_t)value;
}

void ddc_block(const uint32_t *input, iq16_t output[IQ_BLOCK])
{
    for (unsigned j = 0; j < IQ_BLOCK; ++j, input += DECIMATION) {
        const uint32_t *front = input;
        const uint32_t *back = input - FIR_HISTORY;
        int32_t i = CENTER_TAP * ((int32_t)input[-FIR_HISTORY / 2] - ADC_MID);
        int32_t q = 0;

        /* At every retained sample, exp(-j*pi*n/2) is 1.
         * Paired I taps have equal signs, paired Q taps opposite signs. */
        for (unsigned k = 0; k < FIR_HISTORY / 4; ++k, front -= 2, back += 2) {
            i += i_taps[k] * ((int32_t)(front[0] + back[0]) - 2 * ADC_MID);
            q += q_taps[k] * ((int32_t)front[-1] - (int32_t)back[1]);
        }
        output[j] = (iq16_t){pcm16(i), pcm16(q)};
    }
}

uint32_t stream_crc32(const void *data, unsigned length)
{
    static const uint32_t table[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    const uint8_t *bytes = data;
    uint32_t crc = UINT32_MAX;
    while (length--) {
        crc ^= *bytes++;
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return ~crc;
}
