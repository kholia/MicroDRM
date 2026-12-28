#ifndef DREAM_CH32_COMPLEX_BFLOAT_H
#define DREAM_CH32_COMPLEX_BFLOAT_H
#include <complex>
#include <stdint.h>
#include <cstring>

/* Optional delayed FFT storage. bfloat16 retains the full float exponent,
 * unlike fixed-point equalized cells, and rounds each component to nearest.
 * Arithmetic and both Wiener interpolators still use float. */
class DreamCh32ComplexBfloat {
    uint16_t re, im;
    static uint16_t Pack(float x) {
        uint32_t word;
        std::memcpy(&word, &x, 4);
        if ((word & 0x7f800000u) != 0x7f800000u)
            word += 0x7fffu + ((word >> 16) & 1u);
        return uint16_t(word >> 16);
    }
    static float Unpack(uint16_t x) {
        uint32_t word = uint32_t(x) << 16;
        float result;
        std::memcpy(&result, &word, 4);
        return result;
    }
public:
    DreamCh32ComplexBfloat() : re(0), im(0) {}
    DreamCh32ComplexBfloat(std::complex<float> x) : re(Pack(x.real())), im(Pack(x.imag())) {}
    operator std::complex<float>() const { return {Unpack(re), Unpack(im)}; }
};
static_assert(sizeof(DreamCh32ComplexBfloat) == 4, "complex history must occupy four bytes");
#endif
