#ifndef DREAM_CH32_PCM_FILTER_H
#define DREAM_CH32_PCM_FILTER_H

#include <stdint.h>
#include <cstring>

/* Mono 38.4 or 48 -> 32 kHz anti-alias filter, before rational interpolation.
 * Symmetric 63-tap Q15 FIR: passband 0..13 kHz, stopband from 16 kHz to Nyquist.
 * Input has the decoder's mono /2 headroom: |x| <= 16384. Coefficient
 * absolute sum at most 69576 bounds every int32 MAC, including all partial sums.
 * The state persists across AUs and uses no heap. */
class DreamCh32PcmFilter {
public:
    DreamCh32PcmFilter() { Reset(); }
    void Reset() { std::memset(history, 0, sizeof(history)); next = 0; }
    int16_t Push(int16_t sample, bool input48k = false) {
        static const int16_t coeff38400[32] = {
            6, 3, -10, 11, -1, -19, 35, -28, -11, 65, -91, 53,
            52, -165, 197, -85, -145, 359, -382, 120, 341, -726,
            714, -152, -772, 1529, -1469, 174, 2256, -5142, 7478, 24394
        };
        static const int16_t coeff48000[32] = {
            2, -15, -18, 22, 10, -44, 15, 60, -66, -45, 131, -26,
            -170, 156, 129, -307, 37, 394, -326, -306, 657, -46, -866, 682,
            725, -1514, 53, 2358, -2038, -2988, 9910, 19606
        };
        const int16_t* coeff = input48k ? coeff48000 : coeff38400;
        history[next] = sample;
        int32_t sum = int32_t(coeff[31]) * history[(next - 31u) & 63u];
        for (unsigned i = 0; i < 31; ++i)
            sum += int32_t(coeff[i]) *
                (int32_t(history[(next - i) & 63u]) +
                 history[(next - (62u - i)) & 63u]);
        next = (next + 1u) & 63u;
        const int32_t value = sum / 32768;
        return int16_t(value < -32768 ? -32768 : value > 32767 ? 32767 : value);
    }
private:
    int16_t history[64];
    unsigned next;
};
#endif
