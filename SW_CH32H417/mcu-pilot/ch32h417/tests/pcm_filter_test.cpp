#include "dream_ch32_pcm_filter.h"
#include <cassert>
#include <cmath>
#include <cstdio>

static double tone(double hz, unsigned rate = 38400) {
    DreamCh32PcmFilter filter;
    double power = 0;
    for (unsigned i = 0; i < rate; ++i) {
        const int16_t x = int16_t(10000 * std::sin(2 * 3.141592653589793 * hz * i / rate));
        const int16_t y = filter.Push(x, rate == 48000);
        if (i >= 128) power += double(y) * y;
    }
    return std::sqrt(power / (rate - 128));
}
int main() {
    const double pass = tone(1000), edge = tone(13000), stop = tone(17000);
    assert(pass > 7000 && pass < 7150);
    assert(edge > 7000 && edge < 7150);
    assert(tone(1000, 48000) > 7000 && tone(13000, 48000) > 7000);
    assert(tone(17000, 48000) < 5 && tone(23000, 48000) < 5);
    assert(stop < 5); // >63 dB stopband rejection at 17 kHz, with S16 rounding.
    DreamCh32PcmFilter filter;
    for (unsigned i = 0; i < 10000; ++i)
        filter.Push((i * 7919u & 1u) ? 16383 : -16384);
    filter.Reset();
    for (unsigned i = 0; i < 128; ++i) assert(filter.Push(0) == 0);
    std::printf("PASS: PCM FIR RMS at 1/13/17 kHz = %.2f/%.2f/%.2f; reset and bounded full-scale input\n", pass, edge, stop);
}
