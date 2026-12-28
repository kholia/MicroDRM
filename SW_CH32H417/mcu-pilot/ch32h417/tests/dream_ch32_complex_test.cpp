#include <assert.h>
#include <cmath>
#include <complex>

extern "C" __complex__ float __divsc3(float, float, float, float);
extern "C" __complex__ float __mulsc3(float, float, float, float);

static bool close(float actual, float expected) {
  const float scale = std::fmax(1.0f, std::fabs(expected));
  return std::fabs(actual - expected) <= 3.0e-5f * scale;
}

int main() {
  const float values[] = {-1000.0f, -3.25f, -0.125f, 0.25f, 2.5f, 8192.0f};
  for (float a : values) {
    for (float b : values) {
      for (float c : values) {
        for (float d : values) {
          const std::complex<double> lhs(a, b);
          const std::complex<double> rhs(c, d);

          const __complex__ float quotient = __divsc3(a, b, c, d);
          const std::complex<double> expected_quotient = lhs / rhs;
          assert(close(__real__ quotient,
                       static_cast<float>(expected_quotient.real())));
          assert(close(__imag__ quotient,
                       static_cast<float>(expected_quotient.imag())));

          const __complex__ float product = __mulsc3(a, b, c, d);
          const std::complex<double> expected_product = lhs * rhs;
          assert(close(__real__ product,
                       static_cast<float>(expected_product.real())));
          assert(close(__imag__ product,
                       static_cast<float>(expected_product.imag())));
        }
      }
    }
  }
}
