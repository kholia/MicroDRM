#include <math.h>

/* GCC lowers std::complex<float> division/multiplication to these helpers.
   libgcc's IEEE edge-case recovery promotes intermediates to double, which is
   especially expensive on the single-precision V5F. DRM samples and channel
   estimates are finite, so use Smith's scaled float division and direct float
   multiplication. */
extern "C" __complex__ float __divsc3(float a, float b, float c, float d) {
  __complex__ float result;
  float real;
  float imaginary;

  if (fabsf(c) >= fabsf(d)) {
    const float ratio = d / c;
    const float denominator = c + d * ratio;
    real = (a + b * ratio) / denominator;
    imaginary = (b - a * ratio) / denominator;
  } else {
    const float ratio = c / d;
    const float denominator = d + c * ratio;
    real = (a * ratio + b) / denominator;
    imaginary = (b * ratio - a) / denominator;
  }

  __real__ result = real;
  __imag__ result = imaginary;
  return result;
}

extern "C" __complex__ float __mulsc3(float a, float b, float c, float d) {
  __complex__ float result;
  __real__ result = a * c - b * d;
  __imag__ result = a * d + b * c;
  return result;
}
