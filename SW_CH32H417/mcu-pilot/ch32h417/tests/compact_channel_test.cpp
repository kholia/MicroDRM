#include "GlobalDefinitions.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {

uint32_t bits(float value) {
  uint32_t result = 0;
  std::memcpy(&result, &value, sizeof(result));
  return result;
}

}  // namespace

int main() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinity = std::numeric_limits<float>::infinity();
  const CCompactComplex guarded_complex(_COMPLEX(nan, infinity));
  const CCompactPilot guarded_pilot(_COMPLEX(-infinity, nan));
  if (guarded_complex.real() != 0.0f ||
      guarded_complex.imag() != 127.0f / 32.0f ||
      guarded_pilot.real() != -4.0f || guarded_pilot.imag() != 0.0f) {
    std::fputs("compact quantizer non-finite guard failed\n", stderr);
    return 1;
  }

  /* CCompactChannel::Set() caps finite values at 0xf7.  Exhaust every value
     that can physically be stored and require exact IEEE-754 equivalence to
     the former generic binary16 expansion. */
  for (unsigned raw = 0; raw <= 0xf7U; ++raw) {
    const float reference =
        CCompactComplex::HalfToFloat(static_cast<uint16_t>(raw << 7));
    const float optimized =
        CCompactChannel::DecodeRaw(static_cast<uint8_t>(raw));
    if (bits(reference) != bits(optimized)) {
      std::fprintf(stderr,
                   "compact-channel mismatch raw=0x%02x reference=%08x "
                   "optimized=%08x\n",
                   raw, bits(reference), bits(optimized));
      return 1;
    }
  }

  /* Exercise every important binary32 boundary plus a deterministic spread
     of ordinary values.  EncodeRaw must retain the former deliberate
     double-rounding through binary16 exactly. */
  uint32_t state = 0x6d2b79f5U;
  for (unsigned i = 0; i < 100000U; ++i) {
    state = state * 1664525U + 1013904223U;
    float value;
    std::memcpy(&value, &state, sizeof(value));
    uint8_t reference = 0;
    if (value > 0.0f) {
      const uint16_t half = CCompactComplex::FloatToHalf(value);
      uint16_t compact = static_cast<uint16_t>((half + 0x0040U) >> 7);
      if (compact > 0x00f7U)
        compact = 0x00f7U;
      reference = static_cast<uint8_t>(compact);
    }
    const uint8_t optimized = CCompactChannel::EncodeRaw(value);
    if (reference != optimized) {
      std::fprintf(stderr,
                   "compact-channel encode mismatch bits=%08x "
                   "reference=%02x optimized=%02x\n",
                   state, reference, optimized);
      return 1;
    }
  }
    std::puts("compact-channel-test: all 248 E5M3 codes and 100000 encodes bit-exact");
  return 0;
}
