#include "dream_ch32_rf_ddc.h"

#include <string.h>

extern "C" {
volatile uint32_t dream_ch32_rf_fir_max_cycles = 0;
volatile uint32_t dream_ch32_rf_channel_max_cycles = 0;
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
volatile uint32_t dream_ch32_rf_fir_total_cycles_lo = 0;
volatile uint32_t dream_ch32_rf_fir_total_cycles_hi = 0;
volatile uint32_t dream_ch32_rf_channel_total_cycles_lo = 0;
volatile uint32_t dream_ch32_rf_channel_total_cycles_hi = 0;
#endif
}

#ifndef DREAM_CH32_RF_CIC_GAIN_SHIFT
#define DREAM_CH32_RF_CIC_GAIN_SHIFT 0u
#endif
#ifndef DREAM_CH32_RF_POST_GAIN_SHIFT
#define DREAM_CH32_RF_POST_GAIN_SHIFT 0u
#endif

namespace {

#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
__attribute__((always_inline)) inline uint32_t rf_cycle_now() {
  uint32_t cycles;
  __asm__ volatile("csrr %0, cycle" : "=r"(cycles));
  return cycles;
}
#endif

constexpr uint32_t kNcoIndexShift = 22u;
constexpr uint32_t kNcoIndexMask = 1023u;
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
/* TIM3 /225 and CIC-8 produce 500000/9 Hz. Advance 125/108
   intermediate samples per output, with 27 stored fractional phases. */
constexpr uint32_t kFirPhases = 27u;
constexpr uint32_t kFirAdvance = 1u;
constexpr uint32_t kFirPhaseAdvance = 17u;
constexpr uint32_t kFirClockPhases = 108u;
#else
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u && DREAM_CH32_RF_CIC_DECIMATION == 16u
/* TIM3 /125 and CIC-16 yield 50 ksps. The 25:24 conversion keeps the
   48 ksps decoder and audio timing used by the other RF profiles. */
constexpr uint32_t kFirPhases = 24u;
constexpr uint32_t kFirAdvance = 1u;
constexpr uint32_t kFirPhaseAdvance = 1u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
/* TIM3 /125 at 100 MHz and CIC-4 give 200 ksps. Convert to 48 kHz
   with an exact 25:6 rational resampler. */
constexpr uint32_t kFirPhases = 6u;
constexpr uint32_t kFirAdvance = 4u;
constexpr uint32_t kFirPhaseAdvance = 1u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
/* TIM3 /45 at 100 MHz, then CIC-10, gives a 125:27 conversion to 48 kHz. */
constexpr uint32_t kFirPhases = 27u;
constexpr uint32_t kFirAdvance = 4u;
constexpr uint32_t kFirPhaseAdvance = 17u;
#else
constexpr uint32_t kFirPhases = 24u;
constexpr uint32_t kFirAdvance = 5u;
constexpr uint32_t kFirPhaseAdvance = 5u;
#endif
constexpr uint32_t kFirClockPhases = kFirPhases;
#endif
constexpr uint32_t kFirStoredTaps = 39u;
#ifdef DREAM_CH32_RF_TRIM_RESAMPLER
#ifndef DREAM_CH32_RF_TRIM_RESAMPLER_TAPS
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
#define DREAM_CH32_RF_TRIM_RESAMPLER_TAPS 9u
#else
#define DREAM_CH32_RF_TRIM_RESAMPLER_TAPS 6u
#endif
#endif
constexpr uint32_t kFirTrim = DREAM_CH32_RF_TRIM_RESAMPLER_TAPS;
#else
constexpr uint32_t kFirTrim = 0u;
#endif
constexpr uint32_t kFirTaps = kFirStoredTaps - 2u * kFirTrim;
constexpr uint32_t kFirCenter = kFirTaps / 2u;
static_assert(kFirTrim < kFirStoredTaps / 2u,
              "resampler trim would remove its center tap");
constexpr uint32_t kHistoryMask = DREAM_CH32_RF_HISTORY_SIZE - 1u;
constexpr uint32_t kChannelTaps = 79u;
constexpr uint32_t kChannelCenter = kChannelTaps / 2u;
#ifdef DREAM_CH32_RF_SHORT_NARROW_FIR
constexpr uint32_t kNarrowChannelTaps = 55u;
#else
constexpr uint32_t kNarrowChannelTaps = kChannelTaps;
#endif
constexpr uint32_t kNarrowChannelCenter = kNarrowChannelTaps / 2u;
constexpr uint32_t kChannelHistoryMask =
    DREAM_CH32_RF_CHANNEL_HISTORY_SIZE - 1u;
constexpr uint32_t kInputStride = DREAM_CH32_RF_INPUT_STRIDE;

#if (DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u) && DREAM_CH32_RF_INPUT_STRIDE == 1u
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
constexpr uint32_t kOneMhzPhaseIncrement = 1932735283u;
constexpr size_t kOneMhzTableSize = 20u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u
constexpr size_t kOneMhzTableSize = DREAM_CH32_RF_CIC_DECIMATION;
constexpr uint32_t kOneMhzPhaseIncrement = 3435973837u;
#else
constexpr size_t kOneMhzTableSize = DREAM_CH32_RF_CIC_DECIMATION;
constexpr uint32_t kOneMhzPhaseIncrement = 1717986918u;
#endif

constexpr uint32_t pack_oscillator(int16_t cosine, int16_t sine) {
  return (static_cast<uint32_t>(static_cast<uint16_t>(cosine)) << 16) |
         static_cast<uint16_t>(sine);
}

/* Exact periodic oscillators for the 1 MHz profiles. At 1.25 Msps the
   negative-frequency image preserves RF sideband order. */
constexpr uint32_t kOneMhzOscillator[kOneMhzTableSize] = {
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
    pack_oscillator(32767, 0), pack_oscillator(-31163, 10126),
    pack_oscillator(26509, -19260), pack_oscillator(-19260, 26509),
    pack_oscillator(10126, -31163), pack_oscillator(0, 32767),
    pack_oscillator(-10126, -31163), pack_oscillator(19260, 26509),
    pack_oscillator(-26509, -19260), pack_oscillator(31163, 10126),
    pack_oscillator(-32767, 0), pack_oscillator(31163, -10126),
    pack_oscillator(-26509, 19260), pack_oscillator(19260, -26509),
    pack_oscillator(-10126, 31163), pack_oscillator(0, -32767),
    pack_oscillator(10126, 31163), pack_oscillator(-19260, -26509),
    pack_oscillator(26509, 19260), pack_oscillator(-31163, -10126),
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u
    pack_oscillator(32767, 0), pack_oscillator(10126, -31163),
    pack_oscillator(-26509, -19260), pack_oscillator(-26509, 19260),
    pack_oscillator(10126, 31163),
#else
    pack_oscillator(32767, 0), pack_oscillator(-26509, 19260),
    pack_oscillator(10126, -31163), pack_oscillator(10126, 31163),
    pack_oscillator(-26509, -19260),
    pack_oscillator(32767, 0), pack_oscillator(-26509, 19260),
    pack_oscillator(10126, -31163), pack_oscillator(10126, 31163),
    pack_oscillator(-26509, -19260),
#endif
};
#endif

#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
static_assert(kInputStride == 1u && DREAM_CH32_RF_CIC_DECIMATION == 8u,
              "444.444 ksps resampler requires stride 1 and CIC-8");
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
static_assert(kInputStride == 1u && (DREAM_CH32_RF_CIC_DECIMATION == 4u ||
              DREAM_CH32_RF_CIC_DECIMATION == 16u),
              "800 ksps resampler needs a supported CIC ratio");
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
static_assert(kInputStride == 1u && DREAM_CH32_RF_CIC_DECIMATION == 10u,
              "2.222 Msps resampler requires stride 1 and CIC-10");
#else
static_assert(kInputStride != 0u &&
                  DREAM_CH32_RF_ADC_SAMPLE_RATE %
                          (kInputStride * DREAM_CH32_RF_CIC_DECIMATION) ==
                      0u &&
                  DREAM_CH32_RF_ADC_SAMPLE_RATE /
                          (kInputStride * DREAM_CH32_RF_CIC_DECIMATION) ==
                      250000u,
              "RF stride and CIC must produce 250 ksps");
#endif
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
static_assert(DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u &&
                  DREAM_CH32_RF_CIC_DECIMATION == 4u,
              "stride-2 high-pass is qualified for 2 Msps / CIC-4");
#endif
#if defined(DREAM_CH32_RF_PREFILTER_8X)
static_assert(DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u &&
                  DREAM_CH32_RF_INPUT_STRIDE == 8u &&
                  DREAM_CH32_RF_CIC_DECIMATION == 1u,
              "17-tap prefilter is qualified for 2 Msps / stride 8");
/* Symmetric Q15 filter before 8:1 sampling. For a 782.5 kHz wanted center,
   zeros at 32.5/217.5/282.5/467.5/532.5/717.5/967.5 kHz reject every other
   image that would fold into the same 9 kHz channel. An extra zero at
   521 kHz retains rejection of the observed strong blocker. Constructed
   as the product of [1, -2*cos(2*pi*f/2e6), 1] for those eight frequencies,
   normalized at 782.5 kHz and rounded to Q15. The old filter notched the
   521/531/950 kHz blockers but admitted noise from the other alias bands. */
constexpr int16_t kPrefilter8x[9] = {
    2500, -3548, 5502, -4986, 2232, 1525, -4597, 5605, -7518};
constexpr int32_t kPrefilter8xMidpoint = INT32_C(2048) *
    (2 * (kPrefilter8x[0] + kPrefilter8x[1] + kPrefilter8x[2] +
          kPrefilter8x[3] + kPrefilter8x[4] + kPrefilter8x[5] +
          kPrefilter8x[6] + kPrefilter8x[7]) + kPrefilter8x[8]);
static_assert(DREAM_CH32_RF_PREFILTER_FRACTION_BITS <= 2u,
              "fractional RF samples exceed the signed mixer product bound");
/* L1=68508 in Q15 bounds the centered Q2 sample and its NCO product. */
static_assert(((INT64_C(2048) * 68508 + 4096) >> 13) * 32768 < INT32_MAX,
              "prefilter/NCO product needs a wider accumulator");
#endif

static_assert((DREAM_CH32_RF_HISTORY_SIZE &
               (DREAM_CH32_RF_HISTORY_SIZE - 1u)) == 0,
              "DDC history must be a power of two");
static_assert((DREAM_CH32_RF_CHANNEL_HISTORY_SIZE &
               (DREAM_CH32_RF_CHANNEL_HISTORY_SIZE - 1u)) == 0,
              "channel-filter history must be a power of two");
static_assert(DREAM_CH32_RF_CHANNEL_HISTORY_SIZE >= kChannelTaps,
              "channel-filter history is shorter than its impulse response");
static_assert(DREAM_CH32_RF_POST_GAIN_SHIFT <= 6u,
              "post-filter gain leaves insufficient signed headroom");

/* One aligned load supplies both oscillator components. Low half is sine;
   high half is cosine. This halves RF-rate coefficient bandwidth. */
const uint32_t kSinCosFull[1024] = {
  UINT32_C(0x7fff0000), UINT32_C(0x7ffe00c9), UINT32_C(0x7ffd0192), UINT32_C(0x7ff9025b), UINT32_C(0x7ff50324), UINT32_C(0x7ff003ed),
  UINT32_C(0x7fe904b6), UINT32_C(0x7fe1057f), UINT32_C(0x7fd80648), UINT32_C(0x7fcd0711), UINT32_C(0x7fc107d9), UINT32_C(0x7fb408a2),
  UINT32_C(0x7fa6096a), UINT32_C(0x7f970a33), UINT32_C(0x7f860afb), UINT32_C(0x7f740bc4), UINT32_C(0x7f610c8c), UINT32_C(0x7f4d0d54),
  UINT32_C(0x7f370e1c), UINT32_C(0x7f210ee3), UINT32_C(0x7f090fab), UINT32_C(0x7eef1072), UINT32_C(0x7ed5113a), UINT32_C(0x7eb91201),
  UINT32_C(0x7e9c12c8), UINT32_C(0x7e7e138f), UINT32_C(0x7e5f1455), UINT32_C(0x7e3e151c), UINT32_C(0x7e1d15e2), UINT32_C(0x7dfa16a8),
  UINT32_C(0x7dd5176e), UINT32_C(0x7db01833), UINT32_C(0x7d8918f9), UINT32_C(0x7d6219be), UINT32_C(0x7d391a82), UINT32_C(0x7d0e1b47),
  UINT32_C(0x7ce31c0b), UINT32_C(0x7cb61ccf), UINT32_C(0x7c881d93), UINT32_C(0x7c591e57), UINT32_C(0x7c291f1a), UINT32_C(0x7bf81fdd),
  UINT32_C(0x7bc5209f), UINT32_C(0x7b912161), UINT32_C(0x7b5c2223), UINT32_C(0x7b2622e5), UINT32_C(0x7aee23a6), UINT32_C(0x7ab62467),
  UINT32_C(0x7a7c2528), UINT32_C(0x7a4125e8), UINT32_C(0x7a0526a8), UINT32_C(0x79c82767), UINT32_C(0x79892826), UINT32_C(0x794a28e5),
  UINT32_C(0x790929a3), UINT32_C(0x78c72a61), UINT32_C(0x78842b1f), UINT32_C(0x783f2bdc), UINT32_C(0x77fa2c99), UINT32_C(0x77b32d55),
  UINT32_C(0x776b2e11), UINT32_C(0x77222ecc), UINT32_C(0x76d82f87), UINT32_C(0x768d3041), UINT32_C(0x764130fb), UINT32_C(0x75f331b5),
  UINT32_C(0x75a5326e), UINT32_C(0x75553326), UINT32_C(0x750433df), UINT32_C(0x74b23496), UINT32_C(0x745f354d), UINT32_C(0x740a3604),
  UINT32_C(0x73b536ba), UINT32_C(0x735e376f), UINT32_C(0x73073824), UINT32_C(0x72ae38d9), UINT32_C(0x7254398c), UINT32_C(0x71f93a40),
  UINT32_C(0x719d3af2), UINT32_C(0x71403ba5), UINT32_C(0x70e23c56), UINT32_C(0x70833d07), UINT32_C(0x70223db8), UINT32_C(0x6fc13e68),
  UINT32_C(0x6f5e3f17), UINT32_C(0x6efb3fc5), UINT32_C(0x6e964073), UINT32_C(0x6e304121), UINT32_C(0x6dc941ce), UINT32_C(0x6d61427a),
  UINT32_C(0x6cf84325), UINT32_C(0x6c8e43d0), UINT32_C(0x6c23447a), UINT32_C(0x6bb74524), UINT32_C(0x6b4a45cd), UINT32_C(0x6adc4675),
  UINT32_C(0x6a6d471c), UINT32_C(0x69fd47c3), UINT32_C(0x698b4869), UINT32_C(0x6919490f), UINT32_C(0x68a649b4), UINT32_C(0x68324a58),
  UINT32_C(0x67bc4afb), UINT32_C(0x67464b9d), UINT32_C(0x66cf4c3f), UINT32_C(0x66564ce0), UINT32_C(0x65dd4d81), UINT32_C(0x65634e20),
  UINT32_C(0x64e84ebf), UINT32_C(0x646c4f5d), UINT32_C(0x63ee4ffb), UINT32_C(0x63705097), UINT32_C(0x62f15133), UINT32_C(0x627151ce),
  UINT32_C(0x61f05268), UINT32_C(0x616e5302), UINT32_C(0x60eb539b), UINT32_C(0x60685432), UINT32_C(0x5fe354c9), UINT32_C(0x5f5d5560),
  UINT32_C(0x5ed755f5), UINT32_C(0x5e4f568a), UINT32_C(0x5dc7571d), UINT32_C(0x5d3e57b0), UINT32_C(0x5cb35842), UINT32_C(0x5c2858d3),
  UINT32_C(0x5b9c5964), UINT32_C(0x5b0f59f3), UINT32_C(0x5a825a82), UINT32_C(0x59f35b0f), UINT32_C(0x59645b9c), UINT32_C(0x58d35c28),
  UINT32_C(0x58425cb3), UINT32_C(0x57b05d3e), UINT32_C(0x571d5dc7), UINT32_C(0x568a5e4f), UINT32_C(0x55f55ed7), UINT32_C(0x55605f5d),
  UINT32_C(0x54c95fe3), UINT32_C(0x54326068), UINT32_C(0x539b60eb), UINT32_C(0x5302616e), UINT32_C(0x526861f0), UINT32_C(0x51ce6271),
  UINT32_C(0x513362f1), UINT32_C(0x50976370), UINT32_C(0x4ffb63ee), UINT32_C(0x4f5d646c), UINT32_C(0x4ebf64e8), UINT32_C(0x4e206563),
  UINT32_C(0x4d8165dd), UINT32_C(0x4ce06656), UINT32_C(0x4c3f66cf), UINT32_C(0x4b9d6746), UINT32_C(0x4afb67bc), UINT32_C(0x4a586832),
  UINT32_C(0x49b468a6), UINT32_C(0x490f6919), UINT32_C(0x4869698b), UINT32_C(0x47c369fd), UINT32_C(0x471c6a6d), UINT32_C(0x46756adc),
  UINT32_C(0x45cd6b4a), UINT32_C(0x45246bb7), UINT32_C(0x447a6c23), UINT32_C(0x43d06c8e), UINT32_C(0x43256cf8), UINT32_C(0x427a6d61),
  UINT32_C(0x41ce6dc9), UINT32_C(0x41216e30), UINT32_C(0x40736e96), UINT32_C(0x3fc56efb), UINT32_C(0x3f176f5e), UINT32_C(0x3e686fc1),
  UINT32_C(0x3db87022), UINT32_C(0x3d077083), UINT32_C(0x3c5670e2), UINT32_C(0x3ba57140), UINT32_C(0x3af2719d), UINT32_C(0x3a4071f9),
  UINT32_C(0x398c7254), UINT32_C(0x38d972ae), UINT32_C(0x38247307), UINT32_C(0x376f735e), UINT32_C(0x36ba73b5), UINT32_C(0x3604740a),
  UINT32_C(0x354d745f), UINT32_C(0x349674b2), UINT32_C(0x33df7504), UINT32_C(0x33267555), UINT32_C(0x326e75a5), UINT32_C(0x31b575f3),
  UINT32_C(0x30fb7641), UINT32_C(0x3041768d), UINT32_C(0x2f8776d8), UINT32_C(0x2ecc7722), UINT32_C(0x2e11776b), UINT32_C(0x2d5577b3),
  UINT32_C(0x2c9977fa), UINT32_C(0x2bdc783f), UINT32_C(0x2b1f7884), UINT32_C(0x2a6178c7), UINT32_C(0x29a37909), UINT32_C(0x28e5794a),
  UINT32_C(0x28267989), UINT32_C(0x276779c8), UINT32_C(0x26a87a05), UINT32_C(0x25e87a41), UINT32_C(0x25287a7c), UINT32_C(0x24677ab6),
  UINT32_C(0x23a67aee), UINT32_C(0x22e57b26), UINT32_C(0x22237b5c), UINT32_C(0x21617b91), UINT32_C(0x209f7bc5), UINT32_C(0x1fdd7bf8),
  UINT32_C(0x1f1a7c29), UINT32_C(0x1e577c59), UINT32_C(0x1d937c88), UINT32_C(0x1ccf7cb6), UINT32_C(0x1c0b7ce3), UINT32_C(0x1b477d0e),
  UINT32_C(0x1a827d39), UINT32_C(0x19be7d62), UINT32_C(0x18f97d89), UINT32_C(0x18337db0), UINT32_C(0x176e7dd5), UINT32_C(0x16a87dfa),
  UINT32_C(0x15e27e1d), UINT32_C(0x151c7e3e), UINT32_C(0x14557e5f), UINT32_C(0x138f7e7e), UINT32_C(0x12c87e9c), UINT32_C(0x12017eb9),
  UINT32_C(0x113a7ed5), UINT32_C(0x10727eef), UINT32_C(0x0fab7f09), UINT32_C(0x0ee37f21), UINT32_C(0x0e1c7f37), UINT32_C(0x0d547f4d),
  UINT32_C(0x0c8c7f61), UINT32_C(0x0bc47f74), UINT32_C(0x0afb7f86), UINT32_C(0x0a337f97), UINT32_C(0x096a7fa6), UINT32_C(0x08a27fb4),
  UINT32_C(0x07d97fc1), UINT32_C(0x07117fcd), UINT32_C(0x06487fd8), UINT32_C(0x057f7fe1), UINT32_C(0x04b67fe9), UINT32_C(0x03ed7ff0),
  UINT32_C(0x03247ff5), UINT32_C(0x025b7ff9), UINT32_C(0x01927ffd), UINT32_C(0x00c97ffe), UINT32_C(0x00007fff), UINT32_C(0xff377ffe),
  UINT32_C(0xfe6e7ffd), UINT32_C(0xfda57ff9), UINT32_C(0xfcdc7ff5), UINT32_C(0xfc137ff0), UINT32_C(0xfb4a7fe9), UINT32_C(0xfa817fe1),
  UINT32_C(0xf9b87fd8), UINT32_C(0xf8ef7fcd), UINT32_C(0xf8277fc1), UINT32_C(0xf75e7fb4), UINT32_C(0xf6967fa6), UINT32_C(0xf5cd7f97),
  UINT32_C(0xf5057f86), UINT32_C(0xf43c7f74), UINT32_C(0xf3747f61), UINT32_C(0xf2ac7f4d), UINT32_C(0xf1e47f37), UINT32_C(0xf11d7f21),
  UINT32_C(0xf0557f09), UINT32_C(0xef8e7eef), UINT32_C(0xeec67ed5), UINT32_C(0xedff7eb9), UINT32_C(0xed387e9c), UINT32_C(0xec717e7e),
  UINT32_C(0xebab7e5f), UINT32_C(0xeae47e3e), UINT32_C(0xea1e7e1d), UINT32_C(0xe9587dfa), UINT32_C(0xe8927dd5), UINT32_C(0xe7cd7db0),
  UINT32_C(0xe7077d89), UINT32_C(0xe6427d62), UINT32_C(0xe57e7d39), UINT32_C(0xe4b97d0e), UINT32_C(0xe3f57ce3), UINT32_C(0xe3317cb6),
  UINT32_C(0xe26d7c88), UINT32_C(0xe1a97c59), UINT32_C(0xe0e67c29), UINT32_C(0xe0237bf8), UINT32_C(0xdf617bc5), UINT32_C(0xde9f7b91),
  UINT32_C(0xdddd7b5c), UINT32_C(0xdd1b7b26), UINT32_C(0xdc5a7aee), UINT32_C(0xdb997ab6), UINT32_C(0xdad87a7c), UINT32_C(0xda187a41),
  UINT32_C(0xd9587a05), UINT32_C(0xd89979c8), UINT32_C(0xd7da7989), UINT32_C(0xd71b794a), UINT32_C(0xd65d7909), UINT32_C(0xd59f78c7),
  UINT32_C(0xd4e17884), UINT32_C(0xd424783f), UINT32_C(0xd36777fa), UINT32_C(0xd2ab77b3), UINT32_C(0xd1ef776b), UINT32_C(0xd1347722),
  UINT32_C(0xd07976d8), UINT32_C(0xcfbf768d), UINT32_C(0xcf057641), UINT32_C(0xce4b75f3), UINT32_C(0xcd9275a5), UINT32_C(0xccda7555),
  UINT32_C(0xcc217504), UINT32_C(0xcb6a74b2), UINT32_C(0xcab3745f), UINT32_C(0xc9fc740a), UINT32_C(0xc94673b5), UINT32_C(0xc891735e),
  UINT32_C(0xc7dc7307), UINT32_C(0xc72772ae), UINT32_C(0xc6747254), UINT32_C(0xc5c071f9), UINT32_C(0xc50e719d), UINT32_C(0xc45b7140),
  UINT32_C(0xc3aa70e2), UINT32_C(0xc2f97083), UINT32_C(0xc2487022), UINT32_C(0xc1986fc1), UINT32_C(0xc0e96f5e), UINT32_C(0xc03b6efb),
  UINT32_C(0xbf8d6e96), UINT32_C(0xbedf6e30), UINT32_C(0xbe326dc9), UINT32_C(0xbd866d61), UINT32_C(0xbcdb6cf8), UINT32_C(0xbc306c8e),
  UINT32_C(0xbb866c23), UINT32_C(0xbadc6bb7), UINT32_C(0xba336b4a), UINT32_C(0xb98b6adc), UINT32_C(0xb8e46a6d), UINT32_C(0xb83d69fd),
  UINT32_C(0xb797698b), UINT32_C(0xb6f16919), UINT32_C(0xb64c68a6), UINT32_C(0xb5a86832), UINT32_C(0xb50567bc), UINT32_C(0xb4636746),
  UINT32_C(0xb3c166cf), UINT32_C(0xb3206656), UINT32_C(0xb27f65dd), UINT32_C(0xb1e06563), UINT32_C(0xb14164e8), UINT32_C(0xb0a3646c),
  UINT32_C(0xb00563ee), UINT32_C(0xaf696370), UINT32_C(0xaecd62f1), UINT32_C(0xae326271), UINT32_C(0xad9861f0), UINT32_C(0xacfe616e),
  UINT32_C(0xac6560eb), UINT32_C(0xabce6068), UINT32_C(0xab375fe3), UINT32_C(0xaaa05f5d), UINT32_C(0xaa0b5ed7), UINT32_C(0xa9765e4f),
  UINT32_C(0xa8e35dc7), UINT32_C(0xa8505d3e), UINT32_C(0xa7be5cb3), UINT32_C(0xa72d5c28), UINT32_C(0xa69c5b9c), UINT32_C(0xa60d5b0f),
  UINT32_C(0xa57e5a82), UINT32_C(0xa4f159f3), UINT32_C(0xa4645964), UINT32_C(0xa3d858d3), UINT32_C(0xa34d5842), UINT32_C(0xa2c257b0),
  UINT32_C(0xa239571d), UINT32_C(0xa1b1568a), UINT32_C(0xa12955f5), UINT32_C(0xa0a35560), UINT32_C(0xa01d54c9), UINT32_C(0x9f985432),
  UINT32_C(0x9f15539b), UINT32_C(0x9e925302), UINT32_C(0x9e105268), UINT32_C(0x9d8f51ce), UINT32_C(0x9d0f5133), UINT32_C(0x9c905097),
  UINT32_C(0x9c124ffb), UINT32_C(0x9b944f5d), UINT32_C(0x9b184ebf), UINT32_C(0x9a9d4e20), UINT32_C(0x9a234d81), UINT32_C(0x99aa4ce0),
  UINT32_C(0x99314c3f), UINT32_C(0x98ba4b9d), UINT32_C(0x98444afb), UINT32_C(0x97ce4a58), UINT32_C(0x975a49b4), UINT32_C(0x96e7490f),
  UINT32_C(0x96754869), UINT32_C(0x960347c3), UINT32_C(0x9593471c), UINT32_C(0x95244675), UINT32_C(0x94b645cd), UINT32_C(0x94494524),
  UINT32_C(0x93dd447a), UINT32_C(0x937243d0), UINT32_C(0x93084325), UINT32_C(0x929f427a), UINT32_C(0x923741ce), UINT32_C(0x91d04121),
  UINT32_C(0x916a4073), UINT32_C(0x91053fc5), UINT32_C(0x90a23f17), UINT32_C(0x903f3e68), UINT32_C(0x8fde3db8), UINT32_C(0x8f7d3d07),
  UINT32_C(0x8f1e3c56), UINT32_C(0x8ec03ba5), UINT32_C(0x8e633af2), UINT32_C(0x8e073a40), UINT32_C(0x8dac398c), UINT32_C(0x8d5238d9),
  UINT32_C(0x8cf93824), UINT32_C(0x8ca2376f), UINT32_C(0x8c4b36ba), UINT32_C(0x8bf63604), UINT32_C(0x8ba1354d), UINT32_C(0x8b4e3496),
  UINT32_C(0x8afc33df), UINT32_C(0x8aab3326), UINT32_C(0x8a5b326e), UINT32_C(0x8a0d31b5), UINT32_C(0x89bf30fb), UINT32_C(0x89733041),
  UINT32_C(0x89282f87), UINT32_C(0x88de2ecc), UINT32_C(0x88952e11), UINT32_C(0x884d2d55), UINT32_C(0x88062c99), UINT32_C(0x87c12bdc),
  UINT32_C(0x877c2b1f), UINT32_C(0x87392a61), UINT32_C(0x86f729a3), UINT32_C(0x86b628e5), UINT32_C(0x86772826), UINT32_C(0x86382767),
  UINT32_C(0x85fb26a8), UINT32_C(0x85bf25e8), UINT32_C(0x85842528), UINT32_C(0x854a2467), UINT32_C(0x851223a6), UINT32_C(0x84da22e5),
  UINT32_C(0x84a42223), UINT32_C(0x846f2161), UINT32_C(0x843b209f), UINT32_C(0x84081fdd), UINT32_C(0x83d71f1a), UINT32_C(0x83a71e57),
  UINT32_C(0x83781d93), UINT32_C(0x834a1ccf), UINT32_C(0x831d1c0b), UINT32_C(0x82f21b47), UINT32_C(0x82c71a82), UINT32_C(0x829e19be),
  UINT32_C(0x827718f9), UINT32_C(0x82501833), UINT32_C(0x822b176e), UINT32_C(0x820616a8), UINT32_C(0x81e315e2), UINT32_C(0x81c2151c),
  UINT32_C(0x81a11455), UINT32_C(0x8182138f), UINT32_C(0x816412c8), UINT32_C(0x81471201), UINT32_C(0x812b113a), UINT32_C(0x81111072),
  UINT32_C(0x80f70fab), UINT32_C(0x80df0ee3), UINT32_C(0x80c90e1c), UINT32_C(0x80b30d54), UINT32_C(0x809f0c8c), UINT32_C(0x808c0bc4),
  UINT32_C(0x807a0afb), UINT32_C(0x80690a33), UINT32_C(0x805a096a), UINT32_C(0x804c08a2), UINT32_C(0x803f07d9), UINT32_C(0x80330711),
  UINT32_C(0x80280648), UINT32_C(0x801f057f), UINT32_C(0x801704b6), UINT32_C(0x801003ed), UINT32_C(0x800b0324), UINT32_C(0x8007025b),
  UINT32_C(0x80030192), UINT32_C(0x800200c9), UINT32_C(0x80010000), UINT32_C(0x8002ff37), UINT32_C(0x8003fe6e), UINT32_C(0x8007fda5),
  UINT32_C(0x800bfcdc), UINT32_C(0x8010fc13), UINT32_C(0x8017fb4a), UINT32_C(0x801ffa81), UINT32_C(0x8028f9b8), UINT32_C(0x8033f8ef),
  UINT32_C(0x803ff827), UINT32_C(0x804cf75e), UINT32_C(0x805af696), UINT32_C(0x8069f5cd), UINT32_C(0x807af505), UINT32_C(0x808cf43c),
  UINT32_C(0x809ff374), UINT32_C(0x80b3f2ac), UINT32_C(0x80c9f1e4), UINT32_C(0x80dff11d), UINT32_C(0x80f7f055), UINT32_C(0x8111ef8e),
  UINT32_C(0x812beec6), UINT32_C(0x8147edff), UINT32_C(0x8164ed38), UINT32_C(0x8182ec71), UINT32_C(0x81a1ebab), UINT32_C(0x81c2eae4),
  UINT32_C(0x81e3ea1e), UINT32_C(0x8206e958), UINT32_C(0x822be892), UINT32_C(0x8250e7cd), UINT32_C(0x8277e707), UINT32_C(0x829ee642),
  UINT32_C(0x82c7e57e), UINT32_C(0x82f2e4b9), UINT32_C(0x831de3f5), UINT32_C(0x834ae331), UINT32_C(0x8378e26d), UINT32_C(0x83a7e1a9),
  UINT32_C(0x83d7e0e6), UINT32_C(0x8408e023), UINT32_C(0x843bdf61), UINT32_C(0x846fde9f), UINT32_C(0x84a4dddd), UINT32_C(0x84dadd1b),
  UINT32_C(0x8512dc5a), UINT32_C(0x854adb99), UINT32_C(0x8584dad8), UINT32_C(0x85bfda18), UINT32_C(0x85fbd958), UINT32_C(0x8638d899),
  UINT32_C(0x8677d7da), UINT32_C(0x86b6d71b), UINT32_C(0x86f7d65d), UINT32_C(0x8739d59f), UINT32_C(0x877cd4e1), UINT32_C(0x87c1d424),
  UINT32_C(0x8806d367), UINT32_C(0x884dd2ab), UINT32_C(0x8895d1ef), UINT32_C(0x88ded134), UINT32_C(0x8928d079), UINT32_C(0x8973cfbf),
  UINT32_C(0x89bfcf05), UINT32_C(0x8a0dce4b), UINT32_C(0x8a5bcd92), UINT32_C(0x8aabccda), UINT32_C(0x8afccc21), UINT32_C(0x8b4ecb6a),
  UINT32_C(0x8ba1cab3), UINT32_C(0x8bf6c9fc), UINT32_C(0x8c4bc946), UINT32_C(0x8ca2c891), UINT32_C(0x8cf9c7dc), UINT32_C(0x8d52c727),
  UINT32_C(0x8dacc674), UINT32_C(0x8e07c5c0), UINT32_C(0x8e63c50e), UINT32_C(0x8ec0c45b), UINT32_C(0x8f1ec3aa), UINT32_C(0x8f7dc2f9),
  UINT32_C(0x8fdec248), UINT32_C(0x903fc198), UINT32_C(0x90a2c0e9), UINT32_C(0x9105c03b), UINT32_C(0x916abf8d), UINT32_C(0x91d0bedf),
  UINT32_C(0x9237be32), UINT32_C(0x929fbd86), UINT32_C(0x9308bcdb), UINT32_C(0x9372bc30), UINT32_C(0x93ddbb86), UINT32_C(0x9449badc),
  UINT32_C(0x94b6ba33), UINT32_C(0x9524b98b), UINT32_C(0x9593b8e4), UINT32_C(0x9603b83d), UINT32_C(0x9675b797), UINT32_C(0x96e7b6f1),
  UINT32_C(0x975ab64c), UINT32_C(0x97ceb5a8), UINT32_C(0x9844b505), UINT32_C(0x98bab463), UINT32_C(0x9931b3c1), UINT32_C(0x99aab320),
  UINT32_C(0x9a23b27f), UINT32_C(0x9a9db1e0), UINT32_C(0x9b18b141), UINT32_C(0x9b94b0a3), UINT32_C(0x9c12b005), UINT32_C(0x9c90af69),
  UINT32_C(0x9d0faecd), UINT32_C(0x9d8fae32), UINT32_C(0x9e10ad98), UINT32_C(0x9e92acfe), UINT32_C(0x9f15ac65), UINT32_C(0x9f98abce),
  UINT32_C(0xa01dab37), UINT32_C(0xa0a3aaa0), UINT32_C(0xa129aa0b), UINT32_C(0xa1b1a976), UINT32_C(0xa239a8e3), UINT32_C(0xa2c2a850),
  UINT32_C(0xa34da7be), UINT32_C(0xa3d8a72d), UINT32_C(0xa464a69c), UINT32_C(0xa4f1a60d), UINT32_C(0xa57ea57e), UINT32_C(0xa60da4f1),
  UINT32_C(0xa69ca464), UINT32_C(0xa72da3d8), UINT32_C(0xa7bea34d), UINT32_C(0xa850a2c2), UINT32_C(0xa8e3a239), UINT32_C(0xa976a1b1),
  UINT32_C(0xaa0ba129), UINT32_C(0xaaa0a0a3), UINT32_C(0xab37a01d), UINT32_C(0xabce9f98), UINT32_C(0xac659f15), UINT32_C(0xacfe9e92),
  UINT32_C(0xad989e10), UINT32_C(0xae329d8f), UINT32_C(0xaecd9d0f), UINT32_C(0xaf699c90), UINT32_C(0xb0059c12), UINT32_C(0xb0a39b94),
  UINT32_C(0xb1419b18), UINT32_C(0xb1e09a9d), UINT32_C(0xb27f9a23), UINT32_C(0xb32099aa), UINT32_C(0xb3c19931), UINT32_C(0xb46398ba),
  UINT32_C(0xb5059844), UINT32_C(0xb5a897ce), UINT32_C(0xb64c975a), UINT32_C(0xb6f196e7), UINT32_C(0xb7979675), UINT32_C(0xb83d9603),
  UINT32_C(0xb8e49593), UINT32_C(0xb98b9524), UINT32_C(0xba3394b6), UINT32_C(0xbadc9449), UINT32_C(0xbb8693dd), UINT32_C(0xbc309372),
  UINT32_C(0xbcdb9308), UINT32_C(0xbd86929f), UINT32_C(0xbe329237), UINT32_C(0xbedf91d0), UINT32_C(0xbf8d916a), UINT32_C(0xc03b9105),
  UINT32_C(0xc0e990a2), UINT32_C(0xc198903f), UINT32_C(0xc2488fde), UINT32_C(0xc2f98f7d), UINT32_C(0xc3aa8f1e), UINT32_C(0xc45b8ec0),
  UINT32_C(0xc50e8e63), UINT32_C(0xc5c08e07), UINT32_C(0xc6748dac), UINT32_C(0xc7278d52), UINT32_C(0xc7dc8cf9), UINT32_C(0xc8918ca2),
  UINT32_C(0xc9468c4b), UINT32_C(0xc9fc8bf6), UINT32_C(0xcab38ba1), UINT32_C(0xcb6a8b4e), UINT32_C(0xcc218afc), UINT32_C(0xccda8aab),
  UINT32_C(0xcd928a5b), UINT32_C(0xce4b8a0d), UINT32_C(0xcf0589bf), UINT32_C(0xcfbf8973), UINT32_C(0xd0798928), UINT32_C(0xd13488de),
  UINT32_C(0xd1ef8895), UINT32_C(0xd2ab884d), UINT32_C(0xd3678806), UINT32_C(0xd42487c1), UINT32_C(0xd4e1877c), UINT32_C(0xd59f8739),
  UINT32_C(0xd65d86f7), UINT32_C(0xd71b86b6), UINT32_C(0xd7da8677), UINT32_C(0xd8998638), UINT32_C(0xd95885fb), UINT32_C(0xda1885bf),
  UINT32_C(0xdad88584), UINT32_C(0xdb99854a), UINT32_C(0xdc5a8512), UINT32_C(0xdd1b84da), UINT32_C(0xdddd84a4), UINT32_C(0xde9f846f),
  UINT32_C(0xdf61843b), UINT32_C(0xe0238408), UINT32_C(0xe0e683d7), UINT32_C(0xe1a983a7), UINT32_C(0xe26d8378), UINT32_C(0xe331834a),
  UINT32_C(0xe3f5831d), UINT32_C(0xe4b982f2), UINT32_C(0xe57e82c7), UINT32_C(0xe642829e), UINT32_C(0xe7078277), UINT32_C(0xe7cd8250),
  UINT32_C(0xe892822b), UINT32_C(0xe9588206), UINT32_C(0xea1e81e3), UINT32_C(0xeae481c2), UINT32_C(0xebab81a1), UINT32_C(0xec718182),
  UINT32_C(0xed388164), UINT32_C(0xedff8147), UINT32_C(0xeec6812b), UINT32_C(0xef8e8111), UINT32_C(0xf05580f7), UINT32_C(0xf11d80df),
  UINT32_C(0xf1e480c9), UINT32_C(0xf2ac80b3), UINT32_C(0xf374809f), UINT32_C(0xf43c808c), UINT32_C(0xf505807a), UINT32_C(0xf5cd8069),
  UINT32_C(0xf696805a), UINT32_C(0xf75e804c), UINT32_C(0xf827803f), UINT32_C(0xf8ef8033), UINT32_C(0xf9b88028), UINT32_C(0xfa81801f),
  UINT32_C(0xfb4a8017), UINT32_C(0xfc138010), UINT32_C(0xfcdc800b), UINT32_C(0xfda58007), UINT32_C(0xfe6e8003), UINT32_C(0xff378002),
  UINT32_C(0x00008001), UINT32_C(0x00c98002), UINT32_C(0x01928003), UINT32_C(0x025b8007), UINT32_C(0x0324800b), UINT32_C(0x03ed8010),
  UINT32_C(0x04b68017), UINT32_C(0x057f801f), UINT32_C(0x06488028), UINT32_C(0x07118033), UINT32_C(0x07d9803f), UINT32_C(0x08a2804c),
  UINT32_C(0x096a805a), UINT32_C(0x0a338069), UINT32_C(0x0afb807a), UINT32_C(0x0bc4808c), UINT32_C(0x0c8c809f), UINT32_C(0x0d5480b3),
  UINT32_C(0x0e1c80c9), UINT32_C(0x0ee380df), UINT32_C(0x0fab80f7), UINT32_C(0x10728111), UINT32_C(0x113a812b), UINT32_C(0x12018147),
  UINT32_C(0x12c88164), UINT32_C(0x138f8182), UINT32_C(0x145581a1), UINT32_C(0x151c81c2), UINT32_C(0x15e281e3), UINT32_C(0x16a88206),
  UINT32_C(0x176e822b), UINT32_C(0x18338250), UINT32_C(0x18f98277), UINT32_C(0x19be829e), UINT32_C(0x1a8282c7), UINT32_C(0x1b4782f2),
  UINT32_C(0x1c0b831d), UINT32_C(0x1ccf834a), UINT32_C(0x1d938378), UINT32_C(0x1e5783a7), UINT32_C(0x1f1a83d7), UINT32_C(0x1fdd8408),
  UINT32_C(0x209f843b), UINT32_C(0x2161846f), UINT32_C(0x222384a4), UINT32_C(0x22e584da), UINT32_C(0x23a68512), UINT32_C(0x2467854a),
  UINT32_C(0x25288584), UINT32_C(0x25e885bf), UINT32_C(0x26a885fb), UINT32_C(0x27678638), UINT32_C(0x28268677), UINT32_C(0x28e586b6),
  UINT32_C(0x29a386f7), UINT32_C(0x2a618739), UINT32_C(0x2b1f877c), UINT32_C(0x2bdc87c1), UINT32_C(0x2c998806), UINT32_C(0x2d55884d),
  UINT32_C(0x2e118895), UINT32_C(0x2ecc88de), UINT32_C(0x2f878928), UINT32_C(0x30418973), UINT32_C(0x30fb89bf), UINT32_C(0x31b58a0d),
  UINT32_C(0x326e8a5b), UINT32_C(0x33268aab), UINT32_C(0x33df8afc), UINT32_C(0x34968b4e), UINT32_C(0x354d8ba1), UINT32_C(0x36048bf6),
  UINT32_C(0x36ba8c4b), UINT32_C(0x376f8ca2), UINT32_C(0x38248cf9), UINT32_C(0x38d98d52), UINT32_C(0x398c8dac), UINT32_C(0x3a408e07),
  UINT32_C(0x3af28e63), UINT32_C(0x3ba58ec0), UINT32_C(0x3c568f1e), UINT32_C(0x3d078f7d), UINT32_C(0x3db88fde), UINT32_C(0x3e68903f),
  UINT32_C(0x3f1790a2), UINT32_C(0x3fc59105), UINT32_C(0x4073916a), UINT32_C(0x412191d0), UINT32_C(0x41ce9237), UINT32_C(0x427a929f),
  UINT32_C(0x43259308), UINT32_C(0x43d09372), UINT32_C(0x447a93dd), UINT32_C(0x45249449), UINT32_C(0x45cd94b6), UINT32_C(0x46759524),
  UINT32_C(0x471c9593), UINT32_C(0x47c39603), UINT32_C(0x48699675), UINT32_C(0x490f96e7), UINT32_C(0x49b4975a), UINT32_C(0x4a5897ce),
  UINT32_C(0x4afb9844), UINT32_C(0x4b9d98ba), UINT32_C(0x4c3f9931), UINT32_C(0x4ce099aa), UINT32_C(0x4d819a23), UINT32_C(0x4e209a9d),
  UINT32_C(0x4ebf9b18), UINT32_C(0x4f5d9b94), UINT32_C(0x4ffb9c12), UINT32_C(0x50979c90), UINT32_C(0x51339d0f), UINT32_C(0x51ce9d8f),
  UINT32_C(0x52689e10), UINT32_C(0x53029e92), UINT32_C(0x539b9f15), UINT32_C(0x54329f98), UINT32_C(0x54c9a01d), UINT32_C(0x5560a0a3),
  UINT32_C(0x55f5a129), UINT32_C(0x568aa1b1), UINT32_C(0x571da239), UINT32_C(0x57b0a2c2), UINT32_C(0x5842a34d), UINT32_C(0x58d3a3d8),
  UINT32_C(0x5964a464), UINT32_C(0x59f3a4f1), UINT32_C(0x5a82a57e), UINT32_C(0x5b0fa60d), UINT32_C(0x5b9ca69c), UINT32_C(0x5c28a72d),
  UINT32_C(0x5cb3a7be), UINT32_C(0x5d3ea850), UINT32_C(0x5dc7a8e3), UINT32_C(0x5e4fa976), UINT32_C(0x5ed7aa0b), UINT32_C(0x5f5daaa0),
  UINT32_C(0x5fe3ab37), UINT32_C(0x6068abce), UINT32_C(0x60ebac65), UINT32_C(0x616eacfe), UINT32_C(0x61f0ad98), UINT32_C(0x6271ae32),
  UINT32_C(0x62f1aecd), UINT32_C(0x6370af69), UINT32_C(0x63eeb005), UINT32_C(0x646cb0a3), UINT32_C(0x64e8b141), UINT32_C(0x6563b1e0),
  UINT32_C(0x65ddb27f), UINT32_C(0x6656b320), UINT32_C(0x66cfb3c1), UINT32_C(0x6746b463), UINT32_C(0x67bcb505), UINT32_C(0x6832b5a8),
  UINT32_C(0x68a6b64c), UINT32_C(0x6919b6f1), UINT32_C(0x698bb797), UINT32_C(0x69fdb83d), UINT32_C(0x6a6db8e4), UINT32_C(0x6adcb98b),
  UINT32_C(0x6b4aba33), UINT32_C(0x6bb7badc), UINT32_C(0x6c23bb86), UINT32_C(0x6c8ebc30), UINT32_C(0x6cf8bcdb), UINT32_C(0x6d61bd86),
  UINT32_C(0x6dc9be32), UINT32_C(0x6e30bedf), UINT32_C(0x6e96bf8d), UINT32_C(0x6efbc03b), UINT32_C(0x6f5ec0e9), UINT32_C(0x6fc1c198),
  UINT32_C(0x7022c248), UINT32_C(0x7083c2f9), UINT32_C(0x70e2c3aa), UINT32_C(0x7140c45b), UINT32_C(0x719dc50e), UINT32_C(0x71f9c5c0),
  UINT32_C(0x7254c674), UINT32_C(0x72aec727), UINT32_C(0x7307c7dc), UINT32_C(0x735ec891), UINT32_C(0x73b5c946), UINT32_C(0x740ac9fc),
  UINT32_C(0x745fcab3), UINT32_C(0x74b2cb6a), UINT32_C(0x7504cc21), UINT32_C(0x7555ccda), UINT32_C(0x75a5cd92), UINT32_C(0x75f3ce4b),
  UINT32_C(0x7641cf05), UINT32_C(0x768dcfbf), UINT32_C(0x76d8d079), UINT32_C(0x7722d134), UINT32_C(0x776bd1ef), UINT32_C(0x77b3d2ab),
  UINT32_C(0x77fad367), UINT32_C(0x783fd424), UINT32_C(0x7884d4e1), UINT32_C(0x78c7d59f), UINT32_C(0x7909d65d), UINT32_C(0x794ad71b),
  UINT32_C(0x7989d7da), UINT32_C(0x79c8d899), UINT32_C(0x7a05d958), UINT32_C(0x7a41da18), UINT32_C(0x7a7cdad8), UINT32_C(0x7ab6db99),
  UINT32_C(0x7aeedc5a), UINT32_C(0x7b26dd1b), UINT32_C(0x7b5cdddd), UINT32_C(0x7b91de9f), UINT32_C(0x7bc5df61), UINT32_C(0x7bf8e023),
  UINT32_C(0x7c29e0e6), UINT32_C(0x7c59e1a9), UINT32_C(0x7c88e26d), UINT32_C(0x7cb6e331), UINT32_C(0x7ce3e3f5), UINT32_C(0x7d0ee4b9),
  UINT32_C(0x7d39e57e), UINT32_C(0x7d62e642), UINT32_C(0x7d89e707), UINT32_C(0x7db0e7cd), UINT32_C(0x7dd5e892), UINT32_C(0x7dfae958),
  UINT32_C(0x7e1dea1e), UINT32_C(0x7e3eeae4), UINT32_C(0x7e5febab), UINT32_C(0x7e7eec71), UINT32_C(0x7e9ced38), UINT32_C(0x7eb9edff),
  UINT32_C(0x7ed5eec6), UINT32_C(0x7eefef8e), UINT32_C(0x7f09f055), UINT32_C(0x7f21f11d), UINT32_C(0x7f37f1e4), UINT32_C(0x7f4df2ac),
  UINT32_C(0x7f61f374), UINT32_C(0x7f74f43c), UINT32_C(0x7f86f505), UINT32_C(0x7f97f5cd), UINT32_C(0x7fa6f696), UINT32_C(0x7fb4f75e),
  UINT32_C(0x7fc1f827), UINT32_C(0x7fcdf8ef), UINT32_C(0x7fd8f9b8), UINT32_C(0x7fe1fa81), UINT32_C(0x7fe9fb4a), UINT32_C(0x7ff0fc13),
  UINT32_C(0x7ff5fcdc), UINT32_C(0x7ff9fda5), UINT32_C(0x7ffdfe6e), UINT32_C(0x7ffeff37)
};

#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
/* 27-tap Q15 Blackman-windowed sinc at 19 kHz. The padded ends
   match the existing trimmed and full-width table layouts. */
const int16_t kResampler[kFirPhases][kFirStoredTaps] = {
  {0, 0, 0, 0, 0, 0, 0, 3, -21, 28, 59, -237, 260, 225, -1086, 1299, 455, -4335, 8529, 22410, 8529, -4335, 455, 1299, -1086, 225, 260, -237, 59, 28, -21, 3, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, -21, 24, 67, -237, 231, 275, -1097, 1190, 664, -4392, 7772, 22390, 9289, -4248, 237, 1403, -1068, 172, 287, -236, 50, 32, -22, 3, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, -21, 19, 75, -236, 202, 323, -1100, 1075, 865, -4420, 7020, 22323, 10049, -4131, 12, 1500, -1044, 118, 312, -233, 41, 36, -22, 2, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -20, 15, 82, -233, 171, 368, -1097, 955, 1055, -4419, 6276, 22208, 10807, -3983, -219, 1589, -1012, 63, 336, -229, 31, 39, -21, 2, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -20, 10, 89, -228, 140, 411, -1087, 831, 1235, -4392, 5541, 22048, 11560, -3803, -454, 1669, -973, 6, 358, -223, 22, 43, -21, 2, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -19, 6, 95, -222, 109, 450, -1070, 705, 1402, -4338, 4819, 21844, 12306, -3592, -693, 1741, -928, -51, 378, -216, 12, 46, -21, 1, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -18, 1, 100, -215, 76, 487, -1047, 576, 1558, -4259, 4110, 21597, 13042, -3349, -934, 1803, -876, -109, 396, -207, 2, 49, -20, 1, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -17, -3, 105, -206, 44, 520, -1018, 446, 1700, -4157, 3418, 21307, 13767, -3073, -1176, 1855, -818, -167, 411, -197, -9, 52, -20, 0, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -16, -8, 109, -197, 12, 549, -983, 315, 1829, -4033, 2744, 20978, 14477, -2766, -1417, 1896, -754, -225, 424, -186, -19, 54, -19, 0, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -15, -12, 113, -186, -20, 574, -942, 184, 1943, -3887, 2090, 20601, 15170, -2426, -1656, 1927, -683, -282, 435, -173, -29, 56, -18, 0, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 5, -13, -16, 115, -174, -52, 596, -896, 54, 2044, -3722, 1458, 20187, 15844, -2056, -1891, 1945, -607, -338, 443, -159, -39, 58, -17, -1, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 5, -12, -20, 117, -161, -83, 614, -845, -74, 2129, -3539, 850, 19737, 16496, -1654, -2122, 1952, -526, -393, 448, -144, -49, 59, -16, -1, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 5, -11, -24, 118, -147, -113, 628, -789, -200, 2200, -3339, 267, 19250, 17124, -1222, -2346, 1946, -441, -446, 450, -128, -59, 60, -14, -1, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -9, -28, 119, -132, -142, 637, -729, -322, 2256, -3124, -289, 18728, 17726, -760, -2562, 1928, -351, -498, 450, -111, -69, 61, -13, -2, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -8, -32, 119, -117, -171, 643, -665, -441, 2296, -2896, -818, 18173, 18300, -269, -2768, 1897, -257, -546, 447, -92, -78, 61, -12, -2, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -6, -35, 118, -101, -198, 645, -597, -555, 2322, -2657, -1317, 17585, 18843, 249, -2963, 1854, -159, -592, 441, -74, -87, 61, -10, -3, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -5, -38, 116, -84, -223, 642, -527, -665, 2333, -2408, -1786, 16969, 19355, 794, -3146, 1798, -59, -635, 432, -54, -95, 61, -8, -3, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -3, -41, 113, -67, -247, 636, -454, -768, 2329, -2150, -2224, 16329, 19832, 1365, -3315, 1728, 43, -675, 420, -34, -103, 60, -7, -3, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, -1, -44, 110, -50, -269, 625, -380, -866, 2311, -1886, -2629, 15663, 20273, 1960, -3468, 1646, 148, -711, 406, -13, -110, 58, -5, -4, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 4, 0, -46, 106, -32, -289, 611, -303, -957, 2278, -1616, -3002, 14972, 20677, 2578, -3604, 1552, 253, -743, 388, 8, -117, 57, -3, -4, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, 2, -48, 102, -15, -308, 593, -226, -1040, 2233, -1344, -3342, 14264, 21043, 3216, -3722, 1445, 359, -771, 368, 29, -123, 55, -1, -4, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, 4, -50, 97, 3, -324, 572, -148, -1116, 2174, -1069, -3648, 13535, 21368, 3875, -3821, 1327, 464, -795, 346, 50, -128, 52, 1, -4, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, 5, -51, 91, 20, -338, 547, -70, -1185, 2103, -795, -3920, 12798, 21651, 4550, -3898, 1197, 569, -814, 320, 71, -133, 50, 2, -5, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 3, 7, -53, 85, 37, -350, 519, 8, -1245, 2020, -522, -4158, 12043, 21892, 5242, -3953, 1055, 672, -828, 293, 92, -136, 46, 4, -5, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 2, 8, -53, 78, 54, -360, 488, 85, -1296, 1926, -252, -4362, 11278, 22089, 5947, -3985, 903, 774, -837, 263, 113, -139, 43, 6, -5, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 2, 10, -54, 71, 71, -367, 455, 161, -1339, 1821, 14, -4533, 10504, 22242, 6665, -3993, 742, 872, -841, 231, 134, -142, 39, 8, -5, 0, 0, 0, 0, 0, 0, 0},
  {0, 0, 0, 0, 0, 0, 0, 2, 11, -54, 63, 87, -372, 418, 235, -1373, 1707, 274, -4669, 9726, 22350, 7392, -3975, 571, 968, -840, 197, 153, -143, 35, 10, -5, 0, 0, 0, 0, 0, 0, 0},
};
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u && DREAM_CH32_RF_CIC_DECIMATION == 16u
/* Q15 Blackman-windowed sinc at 22 kHz on a 50 kHz grid. Each full row
   sums to 32768, with the quantization remainder at the center tap. */
const int16_t kResampler[kFirPhases][kFirStoredTaps] = {
  {0, -1, 1, 4, -18, 47, -90, 141, -182, 184, -110, -77, 407, -886, 1492, -2171, 2842, -3413, 3797, 28834, 3797, -3413, 2842, -2171, 1492, -886, 407, -77, -110, 184, -182, 141, -90, 47, -18, 4, 1, -1, 0},
  {0, -1, 0, 6, -21, 50, -91, 136, -167, 153, -60, -146, 486, -958, 1525, -2119, 2633, -2912, 2563, 28773, 5086, -3889, 3019, -2195, 1438, -801, 321, -6, -160, 213, -194, 144, -88, 43, -15, 2, 1, -1, 0},
  {0, 0, -1, 7, -24, 52, -91, 130, -149, 120, -9, -212, 558, -1016, 1538, -2040, 2395, -2393, 1391, 28584, 6422, -4334, 3161, -2191, 1365, -705, 230, 65, -207, 239, -205, 144, -84, 39, -12, 0, 2, -1, 0},
  {0, 0, -1, 9, -26, 54, -90, 122, -130, 86, 41, -275, 622, -1060, 1530, -1936, 2133, -1864, 288, 28269, 7797, -4740, 3264, -2157, 1272, -598, 135, 137, -253, 262, -212, 143, -80, 34, -9, -1, 3, -1, 0},
  {0, 0, -2, 10, -27, 55, -87, 113, -110, 51, 90, -334, 677, -1089, 1502, -1809, 1849, -1331, -740, 27834, 9201, -5100, 3326, -2093, 1160, -481, 36, 207, -295, 282, -217, 140, -74, 29, -5, -3, 4, -1, 0},
  {0, 0, -3, 11, -29, 55, -84, 102, -88, 16, 138, -388, 723, -1104, 1455, -1661, 1549, -800, -1688, 27282, 10625, -5408, 3346, -2000, 1031, -356, -64, 275, -334, 298, -219, 135, -67, 24, -2, -5, 4, -1, 0},
  {0, 0, -3, 12, -30, 54, -79, 90, -65, -19, 184, -436, 759, -1104, 1390, -1493, 1235, -278, -2552, 26613, 12059, -5657, 3321, -1878, 885, -225, -164, 341, -369, 311, -219, 128, -60, 18, 2, -7, 5, -1, 0},
  {0, 0, -4, 13, -30, 53, -73, 76, -41, -54, 226, -478, 784, -1090, 1308, -1310, 914, 228, -3327, 25835, 13494, -5842, 3252, -1729, 726, -89, -264, 403, -399, 319, -215, 120, -51, 11, 6, -8, 5, -1, 0},
  {0, 1, -4, 14, -31, 51, -67, 62, -17, -88, 266, -513, 798, -1062, 1209, -1113, 589, 714, -4012, 24955, 14920, -5958, 3136, -1553, 553, 51, -361, 460, -425, 324, -208, 110, -42, 5, 9, -10, 6, -1, 0},
  {0, 1, -5, 15, -30, 48, -59, 47, 7, -120, 301, -541, 802, -1020, 1096, -904, 263, 1173, -4605, 23979, 16325, -5998, 2974, -1351, 371, 192, -455, 511, -445, 324, -199, 98, -32, -2, 13, -11, 6, -1, 0},
  {0, 1, -5, 15, -30, 45, -51, 32, 30, -150, 333, -562, 796, -965, 971, -688, -58, 1602, -5104, 22913, 17700, -5959, 2767, -1127, 179, 333, -544, 557, -459, 320, -187, 85, -22, -8, 16, -13, 6, -1, 0},
  {0, 1, -6, 15, -29, 41, -42, 16, 54, -179, 359, -575, 779, -898, 834, -467, -371, 1996, -5509, 21770, 19035, -5837, 2516, -883, -18, 471, -627, 595, -467, 311, -172, 71, -11, -15, 19, -14, 6, -1, 0},
  {0, 1, -6, 15, -28, 37, -33, 0, 76, -204, 381, -580, 752, -820, 689, -243, -671, 2351, -5822, 20549, 20320, -5629, 2222, -620, -219, 606, -703, 627, -470, 299, -155, 55, 0, -21, 22, -15, 6, -1, 0},
  {0, 1, -6, 15, -26, 32, -23, -16, 97, -227, 397, -578, 715, -732, 537, -20, -957, 2664, -6043, 19269, 21544, -5332, 1888, -343, -421, 734, -770, 650, -466, 282, -135, 39, 11, -27, 25, -15, 6, -1, 0},
  {0, 1, -6, 15, -24, 27, -13, -31, 117, -247, 409, -568, 669, -636, 379, 199, -1223, 2933, -6175, 17933, 22700, -4944, 1517, -54, -621, 855, -828, 665, -455, 261, -114, 22, 22, -33, 27, -16, 6, -1, 0},
  {0, 1, -6, 14, -21, 21, -3, -46, 135, -263, 414, -551, 615, -532, 219, 412, -1468, 3156, -6221, 16554, 23778, -4464, 1112, 244, -818, 967, -876, 671, -439, 237, -91, 5, 33, -39, 29, -16, 6, -1, 0},
  {0, 1, -6, 13, -19, 15, 7, -61, 152, -276, 415, -527, 554, -423, 58, 616, -1688, 3330, -6185, 15149, 24769, -3894, 677, 545, -1007, 1067, -913, 668, -417, 209, -67, -13, 43, -44, 31, -16, 6, -1, 0},
  {0, 1, -6, 12, -16, 9, 17, -74, 166, -285, 409, -496, 485, -309, -101, 809, -1881, 3457, -6071, 13711, 25667, -3232, 216, 848, -1186, 1155, -938, 656, -388, 178, -41, -30, 53, -48, 32, -16, 6, -1, 0},
  {0, 1, -6, 11, -13, 3, 27, -87, 178, -290, 399, -458, 411, -193, -257, 988, -2046, 3534, -5884, 12268, 26464, -2481, -265, 1147, -1354, 1229, -952, 636, -355, 145, -15, -48, 62, -52, 33, -16, 5, -1, 0},
  {0, 1, -5, 10, -10, -3, 36, -98, 187, -292, 383, -415, 332, -75, -408, 1151, -2181, 3564, -5630, 10817, 27154, -1643, -761, 1439, -1507, 1288, -952, 607, -316, 109, 12, -64, 71, -55, 33, -15, 5, -1, 0},
  {0, 1, -5, 8, -6, -9, 45, -108, 194, -289, 362, -367, 250, 43, -551, 1296, -2284, 3546, -5314, 9375, 27731, -721, -1267, 1720, -1643, 1331, -940, 569, -272, 71, 39, -80, 79, -57, 33, -15, 4, -1, 0},
  {0, 1, -5, 7, -3, -15, 53, -116, 199, -283, 337, -315, 165, 158, -686, 1422, -2356, 3483, -4944, 7953, 28191, 281, -1776, 1986, -1760, 1357, -916, 523, -225, 33, 66, -96, 85, -59, 33, -14, 4, 0, 0},
  {0, 1, -4, 5, 1, -20, 61, -123, 200, -273, 307, -258, 79, 271, -809, 1528, -2395, 3376, -4525, 6555, 28530, 1357, -2283, 2233, -1856, 1365, -879, 470, -174, -7, 92, -110, 91, -60, 32, -13, 3, 0, 0},
  {0, 1, -3, 4, 4, -26, 67, -128, 199, -260, 274, -199, -8, 378, -921, 1612, -2402, 3228, -4064, 5196, 28746, 2503, -2780, 2456, -1930, 1355, -829, 410, -120, -47, 117, -122, 96, -60, 30, -11, 2, 0, 0},
};
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
/* 39-tap Blackman-windowed sinc at 22 kHz, with unity DC gain in Q15. */
const int16_t kResampler[kFirPhases][kFirStoredTaps] = {
  {0, 0, -5, -16, -25, -14, 39, 130, 208, 184, -28, -421, -837, -970, -485, 801, 2752, 4896, 6572, 7206, 6572, 4896, 2752, 801, -485, -970, -837, -421, -28, 184, 208, 130, 39, -14, -25, -16, -5, 0, 0},
  {0, 0, -4, -15, -27, -20, 29, 120, 210, 208, 23, -360, -801, -1007, -632, 540, 2426, 4590, 6381, 7193, 6741, 5190, 3080, 1073, -321, -919, -865, -480, -80, 156, 204, 138, 49, -8, -23, -16, -5, 0, 0},
  {0, 0, -3, -15, -28, -25, 19, 109, 209, 229, 71, -296, -756, -1030, -763, 294, 2103, 4274, 6167, 7155, 6886, 5471, 3407, 1356, -141, -853, -883, -536, -133, 125, 197, 144, 59, -1, -21, -16, -6, -1, 0},
  {0, 0, -3, -14, -29, -30, 8, 98, 205, 247, 117, -231, -704, -1038, -876, 61, 1785, 3950, 5933, 7086, 7005, 5737, 3733, 1648, 55, -771, -890, -587, -187, 92, 187, 149, 68, 5, -18, -16, -6, -1, 0},
  {0, 0, -2, -13, -30, -35, -2, 85, 199, 261, 161, -165, -645, -1034, -973, -157, 1474, 3619, 5680, 6989, 7099, 5985, 4054, 1949, 266, -673, -885, -633, -240, 56, 174, 153, 76, 12, -15, -15, -6, -1, 0},
  {0, 1, -1, -12, -30, -39, -12, 71, 191, 272, 201, -100, -581, -1017, -1053, -359, 1170, 3283, 5409, 6867, 7167, 6216, 4371, 2257, 491, -560, -869, -673, -293, 18, 159, 154, 84, 19, -12, -14, -7, -1, 0},
};
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
/* 39-tap Blackman-windowed sinc at 22 kHz. Quantized Q15 rows are
   normalized to 32768 with the rounding remainder in the center tap. */
const int16_t kResampler[kFirPhases][kFirStoredTaps] = {
  {0, -1, -6, -8, 3, 37, 89, 133, 114, -20, -280, -594, -791, -640, 49, 1322, 3005, 4721, 6008, 6486, 6008, 4721, 3005, 1322, 49, -640, -791, -594, -280, -20, 114, 133, 89, 37, 3, -8, -6, -1, 0},
  {0, -1, -6, -8, 2, 35, 89, 133, 118, -12, -271, -588, -793, -658, 13, 1270, 2946, 4670, 5979, 6487, 6037, 4771, 3063, 1374, 86, -622, -788, -601, -289, -27, 110, 132, 90, 38, 4, -8, -6, -1, 0},
  {0, -1, -6, -8, 2, 34, 88, 134, 122, -5, -262, -581, -795, -675, -23, 1219, 2888, 4619, 5948, 6481, 6066, 4821, 3121, 1427, 123, -603, -784, -607, -298, -34, 106, 131, 91, 39, 4, -7, -6, -1, 0},
  {0, -1, -6, -9, 1, 33, 87, 135, 125, 2, -253, -574, -797, -692, -58, 1167, 2830, 4567, 5916, 6485, 6093, 4870, 3179, 1479, 161, -583, -781, -613, -307, -42, 102, 130, 91, 40, 5, -7, -6, -1, 0},
  {0, -1, -6, -9, 0, 32, 86, 135, 129, 9, -244, -567, -798, -708, -92, 1117, 2772, 4515, 5884, 6480, 6120, 4919, 3236, 1532, 199, -564, -777, -618, -316, -49, 98, 129, 92, 41, 6, -7, -6, -1, 0},
  {0, -1, -6, -9, -1, 31, 85, 136, 132, 16, -234, -559, -799, -724, -127, 1066, 2713, 4462, 5851, 6475, 6145, 4968, 3294, 1586, 238, -543, -772, -624, -325, -56, 94, 127, 92, 42, 7, -6, -5, -1, 0},
  {0, -1, -6, -10, -1, 30, 84, 136, 135, 23, -225, -552, -799, -739, -160, 1016, 2655, 4409, 5817, 6471, 6170, 5015, 3352, 1639, 277, -522, -767, -629, -333, -64, 90, 126, 93, 43, 7, -6, -5, -1, 0},
  {0, -1, -6, -10, -2, 29, 83, 137, 139, 30, -215, -544, -799, -753, -193, 966, 2597, 4356, 5782, 6462, 6194, 5062, 3409, 1693, 317, -500, -762, -633, -342, -71, 85, 125, 93, 44, 8, -6, -5, -1, 0},
  {0, -1, -6, -10, -3, 28, 82, 137, 142, 37, -206, -536, -798, -767, -226, 916, 2538, 4302, 5747, 6454, 6217, 5109, 3467, 1747, 357, -478, -756, -638, -350, -79, 81, 124, 94, 45, 9, -5, -5, -1, 0},
  {0, -1, -6, -10, -3, 27, 81, 137, 145, 44, -197, -527, -798, -781, -258, 867, 2480, 4247, 5711, 6446, 6240, 5155, 3524, 1801, 398, -456, -749, -642, -359, -86, 77, 122, 94, 46, 10, -5, -5, -1, 0},
  {0, -1, -6, -11, -4, 25, 80, 138, 148, 50, -187, -519, -796, -793, -289, 818, 2422, 4193, 5674, 6437, 6261, 5201, 3581, 1856, 439, -432, -743, -646, -367, -94, 72, 121, 95, 46, 10, -5, -5, -1, 0},
  {0, -1, -6, -11, -5, 24, 79, 138, 151, 57, -178, -510, -795, -806, -320, 770, 2363, 4138, 5636, 6429, 6282, 5245, 3638, 1911, 481, -409, -735, -650, -375, -102, 67, 119, 95, 47, 11, -4, -5, -1, 0},
  {0, -1, -6, -11, -6, 23, 78, 138, 154, 64, -168, -501, -793, -818, -350, 722, 2305, 4082, 5598, 6417, 6301, 5290, 3694, 1965, 523, -384, -728, -653, -383, -109, 63, 117, 95, 48, 12, -4, -5, -1, 0},
  {0, -1, -6, -11, -6, 22, 76, 138, 156, 70, -158, -492, -791, -829, -380, 675, 2247, 4027, 5559, 6405, 6320, 5333, 3751, 2021, 565, -360, -719, -656, -391, -117, 58, 116, 95, 49, 12, -4, -5, -1, 0},
  {0, -1, -6, -11, -7, 21, 75, 138, 159, 77, -149, -483, -788, -840, -409, 627, 2189, 3970, 5519, 6393, 6338, 5376, 3807, 2076, 608, -334, -711, -659, -399, -124, 53, 114, 95, 50, 13, -3, -5, -1, 0},
  {0, -1, -6, -12, -8, 19, 74, 137, 162, 83, -139, -474, -785, -850, -438, 581, 2131, 3914, 5478, 6380, 6355, 5419, 3863, 2131, 652, -308, -702, -662, -406, -132, 48, 112, 96, 51, 14, -3, -5, -1, 0},
  {0, -1, -6, -12, -8, 18, 73, 137, 164, 89, -130, -464, -781, -860, -466, 534, 2074, 3857, 5437, 6365, 6371, 5461, 3918, 2187, 696, -282, -692, -664, -414, -140, 43, 110, 96, 52, 15, -3, -5, -1, 0},
  {0, -1, -6, -12, -9, 17, 71, 137, 166, 95, -120, -455, -778, -869, -493, 488, 2016, 3800, 5395, 6350, 6386, 5502, 3974, 2243, 740, -255, -682, -666, -421, -147, 38, 108, 96, 52, 15, -2, -4, -1, 0},
  {0, -1, -6, -12, -9, 16, 70, 136, 169, 102, -111, -445, -773, -878, -520, 443, 1958, 3743, 5352, 6331, 6400, 5542, 4029, 2298, 785, -227, -671, -667, -428, -155, 33, 106, 96, 53, 16, -2, -4, -1, 0},
  {0, -1, -6, -12, -10, 15, 69, 136, 171, 108, -101, -435, -769, -886, -546, 398, 1901, 3685, 5309, 6311, 6414, 5582, 4084, 2354, 830, -199, -660, -669, -436, -162, 28, 104, 96, 54, 17, -1, -4, -1, 0},
  {0, -1, -6, -13, -11, 13, 67, 136, 173, 113, -92, -425, -764, -894, -572, 354, 1844, 3627, 5265, 6301, 6426, 5621, 4139, 2410, 875, -171, -649, -670, -443, -170, 23, 101, 95, 55, 17, -1, -4, -1, 0},
  {0, -1, -6, -13, -11, 12, 66, 135, 175, 119, -82, -414, -759, -901, -597, 309, 1787, 3569, 5220, 6279, 6437, 5659, 4193, 2467, 921, -142, -637, -670, -449, -177, 18, 99, 95, 55, 18, -1, -4, -1, 0},
  {0, -1, -6, -13, -12, 11, 64, 134, 177, 125, -72, -404, -753, -907, -622, 266, 1730, 3511, 5175, 6255, 6448, 5697, 4247, 2523, 968, -112, -624, -670, -456, -185, 12, 97, 95, 56, 19, 0, -4, -1, 0},
  {0, -1, -6, -13, -13, 10, 63, 134, 178, 131, -63, -393, -748, -914, -646, 223, 1673, 3452, 5129, 6234, 6458, 5734, 4301, 2579, 1015, -82, -611, -670, -462, -192, 7, 94, 95, 57, 20, 0, -4, -1, 0},
  {0, -1, -6, -13, -13, 9, 61, 133, 180, 136, -54, -383, -741, -919, -669, 180, 1616, 3393, 5082, 6218, 6466, 5770, 4354, 2636, 1062, -51, -598, -670, -469, -200, 1, 92, 94, 57, 20, 0, -4, -1, 0},
  {0, -1, -6, -13, -14, 7, 60, 132, 182, 142, -44, -372, -735, -924, -692, 138, 1560, 3334, 5035, 6192, 6474, 5806, 4407, 2692, 1109, -20, -584, -669, -475, -207, -4, 89, 94, 58, 21, 1, -4, -1, 0},
  {0, -1, -6, -13, -14, 6, 58, 131, 183, 147, -35, -361, -728, -929, -714, 96, 1504, 3275, 4987, 6169, 6481, 5841, 4460, 2749, 1157, 12, -570, -668, -481, -215, -9, 87, 93, 58, 22, 1, -4, -1, 0},
};
#else
/* 39-tap, 24-phase Blackman-windowed low-pass. Each row sums to exactly
   32768. The passband is the 20 kHz DRM channel; aliases that could fold into
   it when converting 250 ksps to 48 ksps begin at 38 kHz. */
const int16_t kResampler[24][kFirStoredTaps] = {
  {0, -1, 0, 9, 28, 55, 72, 49, -43, -214, -428, -590, -562, -201, 578, 1744, 3130, 4457, 5417, 5768, 5417, 4457, 3130, 1744, 578, -201, -562, -590, -428, -214, -43, 49, 72, 55, 28, 9, 0, -1, 0},
  {0, -1, 0, 8, 28, 55, 73, 52, -38, -208, -423, -591, -573, -226, 539, 1696, 3080, 4416, 5394, 5768, 5441, 4498, 3179, 1792, 616, -176, -551, -589, -432, -220, -48, 46, 71, 55, 29, 9, 0, -1, 0},
  {0, -1, 0, 8, 28, 55, 74, 55, -33, -202, -418, -592, -584, -250, 501, 1648, 3030, 4374, 5369, 5769, 5463, 4539, 3229, 1840, 655, -151, -539, -588, -437, -226, -53, 43, 70, 55, 29, 9, 0, -1, 0},
  {0, -1, 0, 8, 27, 55, 75, 58, -28, -195, -413, -592, -594, -273, 464, 1600, 2979, 4331, 5344, 5764, 5485, 4579, 3278, 1889, 694, -125, -527, -586, -441, -232, -58, 40, 69, 55, 29, 10, 1, -1, 0},
  {0, -1, 0, 7, 27, 55, 76, 61, -23, -189, -408, -592, -604, -296, 427, 1553, 2929, 4288, 5318, 5759, 5506, 4619, 3328, 1937, 734, -99, -514, -584, -445, -238, -63, 37, 68, 55, 30, 10, 1, -1, 0},
  {0, -1, -1, 7, 26, 55, 77, 64, -18, -183, -403, -592, -613, -319, 390, 1505, 2879, 4245, 5291, 5759, 5526, 4658, 3377, 1986, 774, -72, -501, -582, -449, -244, -68, 34, 66, 55, 30, 10, 1, -1, 0},
  {0, -1, -1, 7, 26, 55, 78, 66, -13, -176, -397, -591, -622, -341, 354, 1458, 2828, 4201, 5264, 5754, 5545, 4697, 3425, 2035, 814, -45, -488, -579, -453, -250, -73, 31, 65, 55, 30, 10, 1, -1, 0},
  {0, -1, -1, 6, 25, 55, 79, 69, -8, -170, -391, -590, -631, -363, 318, 1411, 2778, 4157, 5236, 5746, 5564, 4735, 3474, 2084, 855, -18, -474, -576, -456, -256, -78, 28, 64, 55, 31, 11, 1, -1, 0},
  {0, -1, -1, 6, 25, 54, 79, 71, -4, -163, -386, -589, -639, -384, 282, 1364, 2727, 4112, 5207, 5745, 5582, 4772, 3522, 2133, 896, 10, -460, -573, -459, -261, -84, 25, 62, 55, 31, 11, 1, 0, 0},
  {0, -1, -1, 6, 24, 54, 80, 74, 1, -157, -380, -587, -647, -405, 247, 1317, 2676, 4067, 5178, 5737, 5600, 4809, 3571, 2182, 937, 39, -445, -569, -462, -267, -89, 21, 61, 54, 31, 11, 1, 0, 0},
  {0, -1, -1, 5, 24, 54, 81, 76, 6, -150, -374, -586, -654, -426, 212, 1271, 2625, 4022, 5148, 5727, 5616, 4846, 3619, 2231, 979, 67, -430, -565, -465, -272, -94, 18, 59, 54, 32, 12, 2, 0, 0},
  {0, -1, -1, 5, 23, 54, 81, 79, 11, -144, -367, -584, -661, -446, 178, 1225, 2574, 3976, 5117, 5719, 5632, 4882, 3666, 2280, 1021, 97, -415, -561, -468, -278, -99, 15, 58, 54, 32, 12, 2, 0, 0},
  {0, -1, -2, 5, 23, 53, 82, 81, 16, -137, -361, -581, -667, -465, 144, 1179, 2523, 3930, 5086, 5709, 5647, 4917, 3714, 2330, 1063, 126, -399, -556, -471, -283, -104, 11, 56, 54, 32, 12, 2, 0, 0},
  {0, -1, -2, 4, 22, 53, 83, 83, 20, -131, -355, -579, -674, -484, 110, 1133, 2472, 3883, 5054, 5703, 5661, 4952, 3761, 2379, 1105, 156, -382, -551, -473, -288, -109, 8, 55, 53, 32, 13, 2, 0, 0},
  {0, -1, -2, 4, 22, 53, 83, 86, 25, -124, -348, -576, -679, -503, 77, 1088, 2421, 3836, 5022, 5686, 5675, 4987, 3808, 2428, 1148, 187, -365, -546, -475, -293, -114, 4, 53, 53, 33, 13, 2, 0, 0},
  {0, -1, -2, 3, 21, 52, 83, 88, 29, -117, -341, -573, -685, -521, 44, 1043, 2370, 3789, 4988, 5679, 5688, 5020, 3854, 2478, 1191, 218, -348, -540, -477, -299, -119, 1, 51, 53, 33, 13, 2, 0, 0},
  {0, -1, -2, 3, 21, 52, 84, 90, 34, -111, -334, -570, -690, -539, 12, 998, 2319, 3741, 4955, 5664, 5700, 5053, 3901, 2527, 1234, 249, -331, -534, -478, -303, -124, -3, 50, 52, 33, 13, 3, 0, 0},
  {0, -1, -2, 3, 20, 51, 84, 92, 39, -104, -328, -566, -694, -556, -20, 953, 2268, 3693, 4920, 5650, 5711, 5086, 3947, 2577, 1278, 281, -313, -528, -480, -308, -129, -6, 48, 52, 33, 14, 3, 0, 0},
  {0, -1, -2, 2, 20, 51, 85, 94, 43, -97, -321, -562, -699, -573, -52, 908, 2216, 3645, 4885, 5641, 5721, 5118, 3992, 2626, 1322, 313, -294, -522, -481, -313, -134, -10, 46, 51, 33, 14, 3, 0, 0},
  {0, -1, -2, 2, 19, 50, 85, 96, 47, -91, -313, -558, -702, -589, -83, 864, 2165, 3596, 4849, 5627, 5731, 5149, 4038, 2675, 1366, 345, -275, -515, -482, -318, -139, -13, 44, 51, 33, 14, 3, 0, 0},
  {0, -1, -3, 2, 19, 50, 85, 98, 52, -84, -306, -554, -706, -605, -113, 820, 2114, 3547, 4813, 5611, 5740, 5180, 4083, 2725, 1410, 378, -256, -507, -483, -322, -144, -17, 42, 50, 33, 14, 3, 0, 0},
  {0, -1, -3, 1, 18, 49, 85, 100, 56, -77, -299, -549, -709, -620, -144, 777, 2063, 3498, 4776, 5593, 5748, 5210, 4128, 2774, 1455, 411, -236, -499, -483, -327, -149, -21, 41, 50, 34, 15, 3, 0, 0},
  {0, -1, -3, 1, 17, 49, 85, 102, 60, -71, -291, -545, -712, -635, -173, 734, 2012, 3449, 4739, 5574, 5756, 5240, 4172, 2824, 1500, 445, -216, -491, -484, -331, -154, -24, 39, 49, 34, 15, 3, 0, 0},
  {0, -1, -3, 1, 17, 48, 86, 104, 65, -64, -284, -540, -714, -650, -203, 691, 1961, 3399, 4701, 5556, 5762, 5269, 4216, 2873, 1545, 479, -195, -483, -484, -335, -159, -28, 37, 48, 34, 15, 4, 0, 0}
};
#endif

/* Default 79-tap symmetric 48 ksps channel-selection FIR. The 9 kHz DRM allocation
   is essentially flat through 9 kHz (-0.013 dB), remains within -0.32 dB at
   9.5 kHz, and reaches -59.7 dB by 12 kHz.  The Pune simulcast AM carrier at
   +14.06 kHz is rejected by about 80 dB.  Only the left half and center tap
   are stored; paired history samples halve coefficient fetches and MACs.

   Coefficients are Q15 Kaiser-windowed sinc values, normalized to an exact
   DC sum of 32768.  Their full L1 norm is 63184, which bounds the worst-case
   signed 16-bit accumulator below INT32_MAX. */
#ifdef DREAM_CH32_RF_SHORT_NARROW_FIR
/* 55-tap equiripple alternative: <=0.02 dB passband ripple to 9 kHz,
   >=66 dB stopband rejection from 12 kHz, and about 80 dB rejection at
   the Pune 792.06 kHz AM carrier.  The Q15 L1 norm is 61,760, so the
   paired 32-bit accumulator remains bounded below INT32_MAX. */
const int16_t kChannelFirNarrow9k[kNarrowChannelCenter + 1u] = {
    -11, 6, 44, 46, -26, -81, -4, 126, 79, -143, -195, 102,
    331, 31, -447, -275, 477, 627, -340, -1054, -64, 1501,
    902, -1895, -2691, 2166, 10155, 14122};
#else
const int16_t kChannelFirNarrow9k[kNarrowChannelCenter + 1u] = {
    0,     1,     1,     -2,    -3,    2,     8,     0,
    -15,   -8,    21,    23,    -23,   -48,   13,    80,
    19,    -108,  -78,   118,   165,   -89,   -269,  0,
    367,   167,   -421,  -416,  380,   736,   -182,  -1098,
    -255,  1459,  1084,  -1767, -2822, 1975,  10203, 14332};
#endif

/* Switchable 79-tap equiripple USB profile for the wider Pune transmission.
   Relative ripple is below 0.10 dB through 12 kHz, the response is -77.6 dB
   at the +14.06 kHz analogue carrier, and the entire 14--24 kHz stopband is
   below -70.5 dB. The -0.918 dB fixed gain is deliberate: its Q15 L1 norm is
   63,168, slightly below the narrow filter's 63,184, retaining the same
   signed-32-bit worst-case accumulator proof without a slow 64-bit MAC. */
const int16_t kChannelFirWide12kUsb[kChannelCenter + 1u] = {
    -1,   -30,  -57,   -20,   40,    12,    -51,   -5,
    69,   -7,   -89,   27,    110,   -57,   -128,  101,
    141,  -157, -142,  228,   126,   -313,  -85,   408,
    12,   -511, 104,   617,   -279,  -721,  534,   817,
    -921, -899, 1567,  962,   -2947, -1002, 9369,  15836};

/* Full 18 kHz allocation: flat through 18.5 kHz, stopband from 22 kHz.
   79-tap Q15 remez, fixed -1.14 dB headroom, L1=62999. */
const int16_t kChannelFirFull18kUsb[kChannelCenter + 1u] = {
    2, -2, 1, 0, -3, 7, -10, 10, -6, -4, 18, -33, 42, -40,
    21, 15, -62, 106, -131, 119, -62, -37, 160, -274, 336,
    -309, 172, 66, -364, 648, -823, 796, -499, -92, 939,
    -1948, 2978, -3869, 4473, 24045};

#ifdef DREAM_CH32_RF_FAST_TABLES
/* The FFmpeg image has less than 2 KiB of unclaimed DTCM. The full NCO
   waveform is exactly four signed/swapped copies of its first quadrant;
   retaining packed I/Q words keeps the RF-rate lookup to one DTCM load.
   The resampler can read its 24-phase FIR directly from flash when the
   larger live DMA banks leave insufficient shared SRAM for a copy. */
#if defined(__ELF__)
#ifdef DREAM_CH32_RF_V3_FAST_TABLES
#define DDC_DTCM_TABLE __attribute__((section(".v3_ddc_tables"), aligned(32)))
#define DDC_SHARED_TABLE __attribute__((section(".v3_ddc_tables"), aligned(32)))
#else
#ifdef DREAM_CH32_RF_SPLIT_TABLES
#define DDC_DTCM_TABLE __attribute__((section(".rf_ddc_split_tables"), aligned(32)))
#else
#define DDC_DTCM_TABLE __attribute__((section(".rf_ddc_dtcm_tables"), aligned(32)))
#endif
#define DDC_SHARED_TABLE __attribute__((section(".rf_ddc_shared_tables"), aligned(32)))
#endif
#else
#define DDC_DTCM_TABLE alignas(32)
#define DDC_SHARED_TABLE alignas(32)
#endif
#ifdef DREAM_CH32_RF_FULL_SINE_DTCM
/* The 4 KiB packed oscillator does not fit in the remaining V5F DTCM.
   Sine alone fits in 2 KiB; cosine is the same table 256 entries later. */
DDC_DTCM_TABLE
uint16_t kSinFullFast[1024];
#elif !defined(DREAM_CH32_RF_FULL_NCO_FLASH)
DDC_DTCM_TABLE
uint32_t kSinCosQuarterFast[256];
#endif
#if defined(DREAM_CH32_RF_PREFILTER_8X)
DDC_DTCM_TABLE
int16_t kPrefilter8xFast[9];
#endif
DDC_DTCM_TABLE
int16_t kChannelFirNarrowFast[kNarrowChannelCenter + 1u];
DDC_DTCM_TABLE
int16_t kChannelFirWideFast[kChannelCenter + 1u];
#ifndef DREAM_CH32_RF_RESAMPLER_FLASH
#ifdef DREAM_CH32_RF_RESAMPLER_ITCM
alignas(32)
#else
DDC_SHARED_TABLE
#endif
int16_t kResamplerFast[kFirPhases][kFirTaps];
#endif
#if (DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u) && DREAM_CH32_RF_INPUT_STRIDE == 1u && \
    !defined(DREAM_CH32_RF_V3_FAST_TABLES)
DDC_DTCM_TABLE
uint32_t kOneMhzOscillatorFast[kOneMhzTableSize];
#endif
bool kFastTablesReady;

void prepare_fast_tables() {
  if (kFastTablesReady)
    return;
#if (DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u) && DREAM_CH32_RF_INPUT_STRIDE == 1u && \
    !defined(DREAM_CH32_RF_V3_FAST_TABLES)
  memcpy(kOneMhzOscillatorFast, kOneMhzOscillator, sizeof(kOneMhzOscillator));
#endif
#ifdef DREAM_CH32_RF_FULL_SINE_DTCM
  for (uint32_t index = 0; index < 1024u; ++index)
    kSinFullFast[index] = static_cast<uint16_t>(kSinCosFull[index]);
#elif !defined(DREAM_CH32_RF_FULL_NCO_FLASH)
  memcpy(kSinCosQuarterFast, kSinCosFull, sizeof(kSinCosQuarterFast));
#endif
#if defined(DREAM_CH32_RF_PREFILTER_8X)
  memcpy(kPrefilter8xFast, kPrefilter8x, sizeof(kPrefilter8xFast));
#endif
  memcpy(kChannelFirNarrowFast, kChannelFirNarrow9k,
         sizeof(kChannelFirNarrowFast));
  memcpy(kChannelFirWideFast, kChannelFirWide12kUsb,
         sizeof(kChannelFirWideFast));
#ifndef DREAM_CH32_RF_RESAMPLER_FLASH
  for (uint32_t phase = 0; phase < kFirPhases; ++phase)
    memcpy(kResamplerFast[phase], kResampler[phase] + kFirTrim,
           sizeof(kResamplerFast[phase]));
#endif
  kFastTablesReady = true;
}
#endif

__attribute__((always_inline)) inline uint32_t sin_cos_q15(uint32_t phase) {
#if defined(DREAM_CH32_RF_FAST_TABLES) && defined(DREAM_CH32_RF_FULL_SINE_DTCM)
  const uint32_t index = (phase >> kNcoIndexShift) & kNcoIndexMask;
  const uint32_t sine = kSinFullFast[index];
  const uint32_t cosine = kSinFullFast[(index + 256u) & kNcoIndexMask];
  return (cosine << 16) | sine;
#elif defined(DREAM_CH32_RF_FAST_TABLES) && !defined(DREAM_CH32_RF_FULL_NCO_FLASH)
  const uint32_t index = (phase >> kNcoIndexShift) & kNcoIndexMask;
  const uint32_t packed = kSinCosQuarterFast[index & 255u];
  const uint16_t sine = static_cast<uint16_t>(packed);
  const uint16_t cosine = static_cast<uint16_t>(packed >> 16);
  switch (index >> 8) {
    case 0: return packed;
    case 1: return (static_cast<uint32_t>(static_cast<uint16_t>(-sine)) << 16) |
                   cosine;
    case 2: return (static_cast<uint32_t>(static_cast<uint16_t>(-cosine)) << 16) |
                   static_cast<uint16_t>(-sine);
    default: return (static_cast<uint32_t>(sine) << 16) |
                    static_cast<uint16_t>(-cosine);
  }
#else
  return kSinCosFull[(phase >> kNcoIndexShift) & kNcoIndexMask];
#endif
}

__attribute__((always_inline)) inline int32_t scale_cic(int32_t value) {
#if DREAM_CH32_RF_CIC_DECIMATION == 20u
  /* A three-stage R=20 CIC has 8,000x DC gain. Shifting ten leaves enough
     headroom for the FIR's 1.27 L1 coefficient norm even for a bounded
     full-scale mixer sequence, so blockers cannot wrap or clip internally. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT < 10u,
                "CIC gain leaves no rounding shift");
  constexpr uint32_t shift = 10u - DREAM_CH32_RF_CIC_GAIN_SHIFT;
  constexpr int32_t rounding = INT32_C(1) << (shift - 1u);
  return value >= 0 ? (value + rounding) >> shift
                    : -(((-value) + rounding) >> shift);
#elif DREAM_CH32_RF_CIC_DECIMATION == 16u
  /* R=16 has 4,096x gain.  A nine-bit shift gives almost the same mixer-to-
     FIR gain and headroom as the R=20 path. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT < 9u,
                "CIC gain leaves no rounding shift");
  constexpr uint32_t shift = 9u - DREAM_CH32_RF_CIC_GAIN_SHIFT;
  constexpr int32_t rounding = INT32_C(1) << (shift - 1u);
  return value >= 0 ? (value + rounding) >> shift
                    : -(((-value) + rounding) >> shift);
#elif DREAM_CH32_RF_CIC_DECIMATION == 8u
  /* R=8 has 512x gain.  A six-bit baseline shift again normalizes the CIC
     output by about eight; retaining four additional bits matches the
     effective gain of the existing R=16 and R=20 profiles. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT < 6u,
                "CIC gain leaves no rounding shift");
  constexpr uint32_t shift = 6u - DREAM_CH32_RF_CIC_GAIN_SHIFT;
  constexpr int32_t rounding = INT32_C(1) << (shift - 1u);
  return value >= 0 ? (value + rounding) >> shift
                    : -(((-value) + rounding) >> shift);
#elif DREAM_CH32_RF_CIC_DECIMATION == 4u && DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
  /* Normalize the 64x DC gain to the same 8x scale as centered CIC-5. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT == 0u, "centered CIC-4 uses fixed gain");
  return value >= 0 ? (value + 4) >> 3 : -(((-value) + 4) >> 3);
#elif DREAM_CH32_RF_CIC_DECIMATION == 4u
  /* R=4 has 64x DC gain. A four-bit gain setting retains the same 128x
     mixer-to-FIR scale as R=8 with its two-bit normalization shift. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT == 4u,
                "CIC-4 gain must match the qualified CIC-8 output scale");
  return value * 2;
#elif DREAM_CH32_RF_CIC_DECIMATION == 10u
  /* R=10 has 1,000x gain.  Dividing by eight after retaining the configured
     four extra bits closely matches the 125x effective gain of every other
     supported front-end profile. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT < 7u,
                "CIC gain leaves no rounding shift");
  constexpr uint32_t shift = 7u - DREAM_CH32_RF_CIC_GAIN_SHIFT;
  constexpr int32_t rounding = INT32_C(1) << (shift - 1u);
  return value >= 0 ? (value + rounding) >> shift
                    : -(((-value) + rounding) >> shift);
#elif DREAM_CH32_RF_CIC_DECIMATION == 5u
  /* The 125x CIC gain needs four bits of normalization, like R=10
     with seven bits. Both profiles then have the same signal scale. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT == 0u, "R=5 uses fixed gain");
  return value >= 0 ? (value + 8) >> 4 : -(((-value) + 8) >> 4);
#elif DREAM_CH32_RF_CIC_DECIMATION == 2u
  /* 2^3 CIC gain is already the same effective eightfold gain as the other
     profiles after their normalization shifts. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT == 0u,
                "R=2 CIC has no additional signed headroom");
  return value;
#elif DREAM_CH32_RF_CIC_DECIMATION == 1u
  /* An analog-preselected eightfold input stride already produces 250 ksps.
     There is no CIC; apply the same selectable mixer-to-FIR gain as the
     decimating profiles after the anti-alias prefilter. */
  static_assert(DREAM_CH32_RF_CIC_GAIN_SHIFT <= 4u,
                "CIC bypass gain exceeds qualified signed headroom");
#ifdef DREAM_CH32_RF_PREFILTER_8X
  return value * ((INT32_C(8) << DREAM_CH32_RF_CIC_GAIN_SHIFT) >>
                  DREAM_CH32_RF_PREFILTER_FRACTION_BITS);
#else
  return value * (INT32_C(8) << DREAM_CH32_RF_CIC_GAIN_SHIFT);
#endif
#else
#error "Add a bounded CIC scale for this decimation ratio"
#endif
}

__attribute__((always_inline)) inline int32_t fir_round_q15(int32_t value) {
  return value >= 0 ? (value + 16384) >> 15
                    : -(((-value) + 16384) >> 15);
}

__attribute__((always_inline)) inline int16_t saturate_s16(int32_t value) {
  if (value > 32767)
    return 32767;
  if (value < -32768)
    return -32768;
  return static_cast<int16_t>(value);
}

__attribute__((always_inline)) inline void count_clip(
    uint32_t *counter, int32_t value) {
  /* A wrapped diagnostic counter could falsely look healthy during a long
     soak test. Saturate it instead; the extra branch is taken only after an
     overload has already occurred. */
  if ((value > 32767 || value < -32768) && *counter != UINT32_MAX)
    ++*counter;
}

#if DREAM_CH32_RF_CIC_DECIMATION != 1u
__attribute__((always_inline)) inline uint32_t cic_comb(
    uint32_t value, uint32_t delay[3]) {
  uint32_t difference = value - delay[0];
  delay[0] = value;
  value = difference;
  difference = value - delay[1];
  delay[1] = value;
  value = difference;
  difference = value - delay[2];
  delay[2] = value;
  return difference;
}
#endif

__attribute__((always_inline)) inline void fir_pair(
    const uint32_t *history_iq, uint32_t base, uint8_t phase,
    int16_t *output_i, int16_t *output_q, uint32_t *clip_samples) {
#if defined(DREAM_CH32_RF_FAST_TABLES) && !defined(DREAM_CH32_RF_RESAMPLER_FLASH)
  const int16_t *coefficients = kResamplerFast[phase];
#else
  const int16_t *coefficients = kResampler[phase] + kFirTrim;
#endif
  int32_t accumulator_i = 0;
  int32_t accumulator_q = 0;
  /* The tap window is shorter than the history, so modular wrap occurs at
     most once.  Split the MAC into at most two contiguous history runs in
     original tap order: identical arithmetic (and rounding) to the masked
     index loop, but with plain pointer increments instead of a per-tap
     mask/AND on the index, so the compiler can keep both MAC chains pipelined. */
  static_assert(kFirTaps <= DREAM_CH32_RF_HISTORY_SIZE,
                "FIR window must wrap at most once");
  const uint32_t first = (base - kFirCenter) & kHistoryMask;
  const uint32_t before_wrap = DREAM_CH32_RF_HISTORY_SIZE - first;
  const uint32_t run = before_wrap < kFirTaps ? before_wrap : kFirTaps;
  const uint32_t *history = history_iq + first;
  uint32_t tap = 0;
#if defined(DREAM_CH32_RF_FIR_UNROLL2) && defined(__GNUC__)
#pragma GCC unroll 2
#endif
  for (; tap < run; ++tap) {
    const int32_t coefficient = coefficients[tap];
#if defined(DREAM_CH32_RF_FIR_HALFWORD_LOADS) && defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* may_alias permits viewing the packed word as two signed lanes without
       violating C++ aliasing. This replaces explicit sign-extraction shifts
       with native halfword loads; tap order and accumulator width are exact. */
    typedef int16_t IqLane __attribute__((may_alias));
    const IqLane *lanes = reinterpret_cast<const IqLane*>(history + tap);
    accumulator_i += lanes[0] * coefficient;
    accumulator_q += lanes[1] * coefficient;
#else
    const uint32_t sample = history[tap];
    accumulator_i += static_cast<int16_t>(sample) * coefficient;
    accumulator_q += static_cast<int16_t>(sample >> 16) * coefficient;
#endif
  }
  history = history_iq;
  for (; tap < kFirTaps; ++tap) {
    const int32_t coefficient = coefficients[tap];
#if defined(DREAM_CH32_RF_FIR_HALFWORD_LOADS) && defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    typedef int16_t IqLane __attribute__((may_alias));
    const IqLane *lanes = reinterpret_cast<const IqLane*>(history + tap - run);
    accumulator_i += lanes[0] * coefficient;
    accumulator_q += lanes[1] * coefficient;
#else
    const uint32_t sample = history[tap - run];
    accumulator_i += static_cast<int16_t>(sample) * coefficient;
    accumulator_q += static_cast<int16_t>(sample >> 16) * coefficient;
#endif
  }
  const int32_t rounded_i = fir_round_q15(accumulator_i);
  const int32_t rounded_q = fir_round_q15(accumulator_q);
  count_clip(clip_samples, rounded_i);
  count_clip(clip_samples, rounded_q);
  *output_i = saturate_s16(rounded_i);
  *output_q = saturate_s16(rounded_q);
}

__attribute__((always_inline)) inline void channel_filter_pair(
    dream_ch32_rf_ddc *state, int16_t input_i, int16_t input_q,
    int16_t *output_i, int16_t *output_q) {
  const uint32_t newest = state->channel_index++;
  state->channel_history_iq[newest & kChannelHistoryMask] =
      static_cast<uint16_t>(input_i) |
      (static_cast<uint32_t>(static_cast<uint16_t>(input_q)) << 16);

  int32_t accumulator_i = 0;
  int32_t accumulator_q = 0;
  const int16_t *const coefficients =
      state->channel_profile == DREAM_CH32_RF_CHANNEL_FULL_18K_USB
          ? kChannelFirFull18kUsb :
      state->channel_profile == DREAM_CH32_RF_CHANNEL_WIDE_12K_USB
#ifdef DREAM_CH32_RF_FAST_TABLES
          ? kChannelFirWideFast
          : kChannelFirNarrowFast;
#else
          ? kChannelFirWide12kUsb
          : kChannelFirNarrow9k;
#endif
  const uint32_t taps =
      state->channel_profile != DREAM_CH32_RF_CHANNEL_NARROW_9K
          ? kChannelTaps : kNarrowChannelTaps;
  const uint32_t center_tap = taps / 2u;
  const uint32_t* const history = state->channel_history_iq;
  uint32_t recent_index = newest & kChannelHistoryMask;
  uint32_t old_index = (newest - (taps - 1u)) & kChannelHistoryMask;
  uint32_t tap = 0;
  while (tap < center_tap) {
    /* Each end of the symmetric filter can wrap once. In between, walk
       contiguous lanes instead of masking two history indices per tap. */
    const uint32_t until_recent_wrap = recent_index + 1u;
    const uint32_t until_old_wrap = DREAM_CH32_RF_CHANNEL_HISTORY_SIZE - old_index;
    uint32_t run = center_tap - tap;
    if (run > until_recent_wrap)
      run = until_recent_wrap;
    if (run > until_old_wrap)
      run = until_old_wrap;

    const uint32_t* recent_ptr = history + recent_index;
    const uint32_t* old_ptr = history + old_index;
#if defined(DREAM_CH32_RF_FIR_HALFWORD_LOADS) && defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#pragma GCC unroll 2
#endif
    for (uint32_t i = 0; i < run; ++i) {
#if defined(DREAM_CH32_RF_FIR_HALFWORD_LOADS) && defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      // Both ends of the symmetric filter have signed I and Q lanes.
      typedef int16_t IqLane __attribute__((may_alias));
      const auto* recent = reinterpret_cast<const IqLane*>(recent_ptr - i);
      const auto* old = reinterpret_cast<const IqLane*>(old_ptr + i);
      const int32_t coefficient = coefficients[tap + i];
      accumulator_i += (recent[0] + old[0]) * coefficient;
      accumulator_q += (recent[1] + old[1]) * coefficient;
#else
      const uint32_t recent = recent_ptr[-static_cast<int32_t>(i)];
      const uint32_t old = old_ptr[i];
      const int32_t coefficient = coefficients[tap + i];
      accumulator_i +=
          (static_cast<int16_t>(recent) + static_cast<int16_t>(old)) * coefficient;
      accumulator_q +=
          (static_cast<int16_t>(recent >> 16) + static_cast<int16_t>(old >> 16)) *
          coefficient;
#endif
    }
    recent_index = (recent_index - run) & kChannelHistoryMask;
    old_index = (old_index + run) & kChannelHistoryMask;
    tap += run;
  }
  const uint32_t center = state->channel_history_iq[
      (newest - center_tap) & kChannelHistoryMask];
  accumulator_i += static_cast<int16_t>(center) *
                   static_cast<int32_t>(coefficients[center_tap]);
  accumulator_q += static_cast<int16_t>(center >> 16) *
                   static_cast<int32_t>(coefficients[center_tap]);
  constexpr int32_t post_gain = INT32_C(1) << DREAM_CH32_RF_POST_GAIN_SHIFT;
  const int32_t rounded_i = fir_round_q15(accumulator_i) * post_gain;
  const int32_t rounded_q = fir_round_q15(accumulator_q) * post_gain;
  count_clip(&state->output_clip_samples, rounded_i);
  count_clip(&state->output_clip_samples, rounded_q);
  *output_i = saturate_s16(rounded_i);
  *output_q = saturate_s16(rounded_q);
}

}  // namespace

extern "C" int dream_ch32_rf_ddc_set_frequency(
    dream_ch32_rf_ddc *state, uint32_t tune_hz) {
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
  if (tune_hz != 1000000u)
    return -1;
  constexpr uint32_t max_tune = 1000001u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
  constexpr uint32_t max_tune = 2u * DREAM_CH32_RF_ADC_SAMPLE_RATE;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u
  constexpr uint32_t max_tune = DREAM_CH32_RF_ADC_SAMPLE_RATE;
#else
  constexpr uint32_t max_tune = DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u;
#endif
  if (state == nullptr || tune_hz >= max_tune)
    return -1;
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  /* After 2:1 decimation, RF above 500 kHz aliases with reversed spectral
     orientation. Tune the resulting negative-frequency image with a negative
     NCO increment so a positive RF offset stays positive at complex output. */
  if (tune_hz <= DREAM_CH32_RF_ADC_SAMPLE_RATE / 4u)
    return -1;
  tune_hz = DREAM_CH32_RF_ADC_SAMPLE_RATE / 2u - tune_hz;
#endif
  /* Avoid a 64-bit division in this cold retune path.  Both supported RF
     rates reduce 2^32/rate to a small exact rational, and all products stay
     within 32 bits over their legal first-Nyquist tuning range. */
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 5000000u
  /* 2^32 / 5,000,000 = 67,108,864 / 78,125
                           = 858 + 77,614 / 78,125.
     Rewrite the remainder as 1 - 511/78,125. Every intermediate stays in
     32 bits and this is bit-exact to the rounded 64-bit division for every
     legal integer tuning frequency. */
  constexpr uint32_t kDenominator = 78125u;
  const uint32_t quotient = tune_hz / kDenominator;
  const uint32_t remainder = tune_hz - quotient * kDenominator;
  uint32_t increment = tune_hz * 858u + quotient * 77614u + remainder -
                       (remainder * 511u + kDenominator / 2u) /
                           kDenominator;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 4000000u
  /* 2^32 / 4,000,000 = 16,777,216 / 15,625
                           = 1,073 + 11,591 / 15,625. */
  constexpr uint32_t kDenominator = 15625u;
  const uint32_t quotient = tune_hz / kDenominator;
  const uint32_t remainder = tune_hz - quotient * kDenominator;
  uint32_t increment = tune_hz * 1073u + quotient * 11591u +
                       (remainder * 11591u + kDenominator / 2u) /
                           kDenominator;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2000000u
  /* 2^32 / 2,000,000 = 33,554,432 / 15,625
                           = 2,147 + 7,557 / 15,625. */
  constexpr uint32_t kDenominator = 15625u;
  const uint32_t quotient = tune_hz / kDenominator;
  const uint32_t remainder = tune_hz - quotient * kDenominator;
  uint32_t increment = tune_hz * 2147u + quotient * 7557u +
                       (remainder * 7557u + kDenominator / 2u) /
                           kDenominator;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
  uint32_t increment = UINT32_C(0x40000000);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u
  /* 2^32 / 800000 = 5368 + 2216/3125. Unsigned wrap retains the
     aliased phase increment when tuning above the Nyquist frequency. */
  uint32_t increment = tune_hz * 5368u + (tune_hz * 2216u + 1562u) / 3125u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
  /* Use the exact timer ratio, not the rounded sample-rate label. */
  uint32_t increment = static_cast<uint32_t>(
      ((static_cast<uint64_t>(tune_hz) * 45u << 32) + 50000000u) / 100000000u);
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u
  /* Modulo-2^32 phase also represents tunes in the second Nyquist zone.
     2^32 / 1,250,000 = 3,436 - 2,044 / 78,125. */
  uint32_t increment = tune_hz * 3436u -
      (tune_hz * 2044u + 39062u) / 78125u;
#elif DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u
  /* 2^32 / 2,500,000 = 134,217,728 / 78,125
                           = 1,718 - 1,022 / 78,125. */
  constexpr uint32_t kDenominator = 78125u;
  uint32_t increment = tune_hz * 1718u -
      (tune_hz * 1022u + kDenominator / 2u) / kDenominator;
#else
#error "Add an overflow-safe NCO ratio for this RF ADC sample rate"
#endif
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  if (!state->invert_q)
#else
  if (state->invert_q)
#endif
    increment = 0u - increment;
  state->phase_increment = increment;
  return 0;
}

extern "C" int dream_ch32_rf_ddc_set_channel_profile(
    dream_ch32_rf_ddc *state, uint32_t profile) {
  if (state == nullptr || profile > DREAM_CH32_RF_CHANNEL_FULL_18K_USB)
    return -1;
  if (state->channel_profile == profile)
    return 0;
  memset(state->channel_history_iq, 0, sizeof(state->channel_history_iq));
  state->channel_index = 0;
  state->channel_profile = static_cast<uint8_t>(profile);
  return 0;
}

extern "C" int dream_ch32_rf_ddc_init(dream_ch32_rf_ddc *state,
                                      uint32_t tune_hz, int invert_q) {
  if (state == nullptr)
    return -1;
#ifdef DREAM_CH32_RF_FAST_TABLES
  prepare_fast_tables();
#ifndef NDEBUG
  /* Guard the quadrant transform against future coefficient edits. This
     checks every oscillator phase in host tests without RF-rate overhead. */
  for (uint32_t index = 0; index < 1024u; ++index) {
    if (sin_cos_q15(index << kNcoIndexShift) != kSinCosFull[index])
      return -1;
  }
#endif
#endif
  memset(state, 0, sizeof(*state));
  state->output_base = kFirCenter;
  state->channel_profile = DREAM_CH32_RF_CHANNEL_NARROW_9K;
  state->invert_q = invert_q != 0;
  state->previous_adc_sample = 2048u;
#if defined(DREAM_CH32_RF_PREFILTER_8X)
  for (uint32_t i = 0; i < 16u; ++i)
    state->prefilter_history[i] = 2048u;
#endif
  return dream_ch32_rf_ddc_set_frequency(state, tune_hz);
}

#if defined(DREAM_CH32_RF_PREFILTER_8X)
__attribute__((always_inline)) inline int32_t prefilter8x_sample(
    const uint16_t *sample, const uint16_t *bank_begin,
    const uint16_t *history) {
#ifdef DREAM_CH32_RF_FAST_TABLES
  const int16_t *const coeff = kPrefilter8xFast;
#else
  const int16_t *const coeff = kPrefilter8x;
#endif
  int32_t sum;
  if (sample - bank_begin >= 16) {
    sum = coeff[8] * static_cast<int32_t>(sample[-8] & 0x0fffu);
    for (uint32_t tap = 0; tap < 8u; ++tap)
      sum += coeff[tap] *
             static_cast<int32_t>((sample[-static_cast<int32_t>(tap)] & 0x0fffu) +
                                  (sample[static_cast<int32_t>(tap) - 16] & 0x0fffu));
  } else {
    const int32_t offset = static_cast<int32_t>(sample - bank_begin);
    const auto value_at = [&](int32_t index) -> int32_t {
      return static_cast<int32_t>(
          (index >= 0 ? bank_begin[index] : history[16 + index]) & 0x0fffu);
    };
    sum = coeff[8] * value_at(offset - 8);
    for (int32_t tap = 0; tap < 8; ++tap)
      sum += coeff[tap] *
             (value_at(offset - tap) + value_at(offset + tap - 16));
  }
  /* The notch polynomial has nonzero DC gain. Remove the ADC midpoint
     before downmixing, or its residual DC would consume CIC headroom. */
  /* Keep quarter-code precision through the mixer. Rounding back to an ADC
     integer here, then truncating both NCO products, adds noise before the
     gain stage when the wanted RF is only a few ADC codes. scale_cic()
     compensates the binary point, preserving the overall gain/headroom. */
  constexpr unsigned shift = 15u - DREAM_CH32_RF_PREFILTER_FRACTION_BITS;
  return (sum - kPrefilter8xMidpoint + (INT32_C(1) << (shift - 1u))) >> shift;
}
#endif

template <bool FrontendOnly>
static size_t ddc_process_impl(dream_ch32_rf_ddc *__restrict state,
                               const uint16_t *__restrict adc_samples,
                               size_t sample_count,
                               int16_t *__restrict iq_output,
                               size_t output_capacity_pairs) {
  size_t produced = 0;
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
  uint32_t fir_cycles = 0;
  uint32_t channel_cycles = 0;
#endif
  uint32_t phase = state->phase;
  const uint32_t phase_increment = state->phase_increment;
  const uint32_t stepped_phase_increment = phase_increment * kInputStride;
#if DREAM_CH32_RF_CIC_DECIMATION != 1u
  uint32_t integrator_i0 = state->integrator_i[0];
  uint32_t integrator_i1 = state->integrator_i[1];
  uint32_t integrator_i2 = state->integrator_i[2];
  uint32_t integrator_q0 = state->integrator_q[0];
  uint32_t integrator_q1 = state->integrator_q[1];
  uint32_t integrator_q2 = state->integrator_q[2];
#endif
#if (DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u) && DREAM_CH32_RF_INPUT_STRIDE == 1u
  const bool use_periodic_nco =
      phase_increment == kOneMhzPhaseIncrement &&
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
      (phase == 0u || phase == UINT32_C(0x80000000));
#else
      phase == 0u;
#endif
#endif
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u || DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
  const bool use_quarter_rate = phase_increment == UINT32_C(0x40000000) &&
                                phase == 0u;
  const auto integrate = [&](int32_t i, int32_t q) __attribute__((always_inline)) {
    integrator_i0 += static_cast<uint32_t>(i);
    integrator_i1 += integrator_i0;
    integrator_i2 += integrator_i1;
    integrator_q0 += static_cast<uint32_t>(q);
    integrator_q1 += integrator_q0;
    integrator_q2 += integrator_q1;
  };
#endif
  const auto mix_sample = [&](int32_t sample, uint32_t oscillator
#if DREAM_CH32_RF_CIC_DECIMATION == 1u
                              , int32_t &decimated_i, int32_t &decimated_q
#endif
                              ) __attribute__((always_inline)) {
    const int16_t sine = static_cast<int16_t>(oscillator);
    const int16_t cosine = static_cast<int16_t>(oscillator >> 16);
    const int32_t mixed_i = (sample * static_cast<int32_t>(cosine)) >> 15;
    const int32_t mixed_q = -((sample * static_cast<int32_t>(sine)) >> 15);
#if DREAM_CH32_RF_CIC_DECIMATION == 1u
    decimated_i = mixed_i;
    decimated_q = mixed_q;
#else
    integrator_i0 += static_cast<uint32_t>(mixed_i);
    integrator_i1 += integrator_i0;
    integrator_i2 += integrator_i1;
    integrator_q0 += static_cast<uint32_t>(mixed_q);
    integrator_q1 += integrator_q0;
    integrator_q2 += integrator_q1;
#endif
  };
#if defined(DREAM_CH32_RF_PREFILTER_8X)
  const uint16_t *const adc_begin = adc_samples;
#endif
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  uint32_t previous_adc_sample = state->previous_adc_sample;
#endif
  const uint16_t *const adc_end = adc_samples + sample_count;
  while (adc_samples != adc_end) {
#if DREAM_CH32_RF_CIC_DECIMATION == 1u
    int32_t decimated_i = 0;
    int32_t decimated_q = 0;
#endif
    const uint16_t *const cic_end =
        adc_samples + kInputStride * DREAM_CH32_RF_CIC_DECIMATION;
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u || DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u
    if (use_quarter_rate) {
      /* The 1 MHz channel aliases to +Fs/4, so a four-sample NCO
         needs only I, -Q, -I, +Q without RF-rate multiplications. */
#pragma GCC unroll 4
      do {
        integrate(static_cast<int32_t>(adc_samples[0] & 0x0fffu) - 2048, 0);
        integrate(0, 2048 - static_cast<int32_t>(adc_samples[1] & 0x0fffu));
        integrate(2048 - static_cast<int32_t>(adc_samples[2] & 0x0fffu), 0);
        integrate(0, static_cast<int32_t>(adc_samples[3] & 0x0fffu) - 2048);
        adc_samples += 4;
      } while (adc_samples != cic_end);
    } else
#endif
#if (DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u) && DREAM_CH32_RF_INPUT_STRIDE == 1u
    if (use_periodic_nco) {
#if defined(DREAM_CH32_RF_V3_FAST_TABLES) || defined(DREAM_CH32_RF_V5_FAST_CIC5)
      /* Expose the five Q15 coefficient pairs to the compiler as constants
         and avoid loading a lookup value at the ADC sample rate. */
      for (unsigned period = 0; period < DREAM_CH32_RF_CIC_DECIMATION / 5u; ++period) {
#pragma GCC unroll 5
        for (unsigned index = 0; index < 5u; ++index) {
          const int32_t sample =
              static_cast<int32_t>(*adc_samples++ & 0x0fffu) - 2048;
          mix_sample(sample, kOneMhzOscillator[index]);
        }
      }
#else
#ifdef DREAM_CH32_RF_FAST_TABLES
      const auto &oscillators = kOneMhzOscillatorFast;
#else
      const auto &oscillators = kOneMhzOscillator;
#endif
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
      const uint32_t *oscillator = oscillators + (phase >> 31) * 10u;
#else
      const uint32_t *oscillator = oscillators;
#endif
#if defined(__GNUC__) && defined(__riscv)
#pragma GCC unroll 1
#endif
      do {
        const int32_t sample =
            static_cast<int32_t>(*adc_samples++ & 0x0fffu) - 2048;
        mix_sample(sample, *oscillator++);
      } while (adc_samples != cic_end);
#if DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u
      phase ^= UINT32_C(0x80000000);
#endif
#endif
    } else
#endif
    {
#if defined(__GNUC__) && defined(__riscv) && \
      (DREAM_CH32_RF_CIC_DECIMATION == 8u || DREAM_CH32_RF_CIC_DECIMATION == 10u)
      /* Keep the RF-rate mixer and CIC accumulators in registers. Expanding
         the whole loop increases register spills and instruction-cache traffic. */
#pragma GCC unroll 1
#endif
      do {
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
        const uint32_t center = adc_samples[0] & 0x0fffu;
        const uint32_t next = adc_samples[1] & 0x0fffu;
        const int32_t sample =
            (static_cast<int32_t>(2u * center) -
             static_cast<int32_t>(previous_adc_sample + next)) >> 2;
        previous_adc_sample = next;
#elif defined(DREAM_CH32_RF_PREFILTER_8X)
        const int32_t sample = prefilter8x_sample(
            adc_samples, adc_begin, state->prefilter_history);
#else
        const int32_t sample =
            static_cast<int32_t>(*adc_samples & 0x0fffu) - 2048;
#endif
        adc_samples += kInputStride;
        const uint32_t oscillator = sin_cos_q15(phase);
        phase += stepped_phase_increment;
#if DREAM_CH32_RF_CIC_DECIMATION == 1u
        mix_sample(sample, oscillator, decimated_i, decimated_q);
#else
        mix_sample(sample, oscillator);
#endif
      } while (adc_samples != cic_end);
    }

#if DREAM_CH32_RF_CIC_DECIMATION == 1u
    const int32_t cic_i = decimated_i;
    const int32_t cic_q = decimated_q;
#else
    const int32_t cic_i = static_cast<int32_t>(
        cic_comb(integrator_i2, state->comb_i));
    const int32_t cic_q = static_cast<int32_t>(
        cic_comb(integrator_q2, state->comb_q));
#endif
    const uint32_t intermediate = state->intermediate_index++;
    const int32_t scaled_i = scale_cic(cic_i);
    const int32_t scaled_q = scale_cic(cic_q);
    count_clip(&state->cic_clip_samples, scaled_i);
    count_clip(&state->cic_clip_samples, scaled_q);
    const uint16_t history_i =
        static_cast<uint16_t>(saturate_s16(scaled_i));
    const uint16_t history_q =
        static_cast<uint16_t>(saturate_s16(scaled_q));
    state->history_iq[intermediate & kHistoryMask] =
        static_cast<uint32_t>(history_i) |
        (static_cast<uint32_t>(history_q) << 16);

    if (intermediate != state->output_base + kFirCenter)
      continue;

    int16_t resampled_i;
    int16_t resampled_q;
    int16_t filtered_i;
    int16_t filtered_q;
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
    const uint32_t fir_started = rf_cycle_now();
#endif
    const uint32_t coefficient_phase = state->output_phase /
        (kFirClockPhases / kFirPhases);
    fir_pair(state->history_iq, state->output_base, coefficient_phase,
             &resampled_i, &resampled_q, &state->resampler_clip_samples);
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
    const uint32_t channel_started = rf_cycle_now();
    fir_cycles += channel_started - fir_started;
#endif
    if (FrontendOnly) {
      filtered_i = resampled_i;
      filtered_q = resampled_q;
    } else {
      channel_filter_pair(state, resampled_i, resampled_q,
                          &filtered_i, &filtered_q);
    }
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
    channel_cycles += rf_cycle_now() - channel_started;
#endif
    if (produced < output_capacity_pairs) {
      iq_output[2u * produced] = filtered_i;
      iq_output[2u * produced + 1u] = filtered_q;
    }
    ++produced;
    state->output_base += kFirAdvance;
    state->output_phase += kFirPhaseAdvance;
    if (state->output_phase >= kFirClockPhases) {
      state->output_phase -= kFirClockPhases;
      ++state->output_base;
    }
  }
#if DREAM_CH32_RF_INPUT_STRIDE == 2u
  state->previous_adc_sample = static_cast<uint16_t>(previous_adc_sample);
#endif
#if defined(DREAM_CH32_RF_PREFILTER_8X)
  if (sample_count >= 16u) {
    for (uint32_t i = 0; i < 16u; ++i)
      state->prefilter_history[i] = adc_end[static_cast<int32_t>(i) - 16] & 0x0fffu;
  } else {
    memmove(state->prefilter_history, state->prefilter_history + sample_count,
            (16u - sample_count) * sizeof(uint16_t));
    for (size_t i = 0; i < sample_count; ++i)
      state->prefilter_history[16u - sample_count + i] =
          adc_begin[i] & 0x0fffu;
  }
#endif
#if defined(DREAM_CH32_RF_PROFILE_STAGES) && defined(__riscv)
  if (fir_cycles > dream_ch32_rf_fir_max_cycles)
    dream_ch32_rf_fir_max_cycles = fir_cycles;
  if (channel_cycles > dream_ch32_rf_channel_max_cycles)
    dream_ch32_rf_channel_max_cycles = channel_cycles;
  const uint32_t previous_fir_total = dream_ch32_rf_fir_total_cycles_lo;
  dream_ch32_rf_fir_total_cycles_lo = previous_fir_total + fir_cycles;
  if (dream_ch32_rf_fir_total_cycles_lo < previous_fir_total)
    ++dream_ch32_rf_fir_total_cycles_hi;
  const uint32_t previous_channel_total = dream_ch32_rf_channel_total_cycles_lo;
  dream_ch32_rf_channel_total_cycles_lo = previous_channel_total + channel_cycles;
  if (dream_ch32_rf_channel_total_cycles_lo < previous_channel_total)
    ++dream_ch32_rf_channel_total_cycles_hi;
#endif
  state->phase = phase;
#if DREAM_CH32_RF_CIC_DECIMATION != 1u
  state->integrator_i[0] = integrator_i0;
  state->integrator_i[1] = integrator_i1;
  state->integrator_i[2] = integrator_i2;
  state->integrator_q[0] = integrator_q0;
  state->integrator_q[1] = integrator_q1;
  state->integrator_q[2] = integrator_q2;
#endif
  return produced;
}

/* The 2.5 Msps DMA path has one 400 us ownership window per bank.
   Keep its hot code in ITCM so receiver activity cannot evict it from flash cache. */
#if defined(__riscv) && defined(DREAM_CH32_RF_FAST_TABLES) && \
    (DREAM_CH32_RF_ADC_SAMPLE_RATE == 444444u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 800000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2500000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 1250000u || \
     DREAM_CH32_RF_ADC_SAMPLE_RATE == 2222222u)
extern "C" __attribute__((section(".load.rf_ddc")))
#else
extern "C"
#endif
size_t dream_ch32_rf_ddc_process(
    dream_ch32_rf_ddc *state, const uint16_t *__restrict adc_samples,
    size_t sample_count, int16_t *__restrict iq_output,
    size_t output_capacity_pairs) {
  if (state == nullptr || adc_samples == nullptr ||
      (output_capacity_pairs != 0 && iq_output == nullptr) ||
      sample_count % (kInputStride * DREAM_CH32_RF_CIC_DECIMATION) != 0)
    return 0;
  return ddc_process_impl<false>(state, adc_samples, sample_count, iq_output,
                                 output_capacity_pairs);
}

extern "C" size_t dream_ch32_rf_ddc_process_frontend(
    dream_ch32_rf_ddc *state, const uint16_t *__restrict adc_samples,
    size_t sample_count, int16_t *__restrict iq_output,
    size_t output_capacity_pairs) {
  if (state == nullptr || adc_samples == nullptr ||
      (output_capacity_pairs != 0 && iq_output == nullptr) ||
      sample_count % (kInputStride * DREAM_CH32_RF_CIC_DECIMATION) != 0)
    return 0;
  return ddc_process_impl<true>(state, adc_samples, sample_count, iq_output,
                                output_capacity_pairs);
}

extern "C" void dream_ch32_rf_ddc_channel_filter(
    dream_ch32_rf_ddc *state, const int16_t *__restrict iq_input,
    size_t pair_count, int16_t *__restrict iq_output) {
  if (state == nullptr || iq_input == nullptr || iq_output == nullptr)
    return;
  for (size_t pair = 0; pair < pair_count; ++pair) {
    channel_filter_pair(state, iq_input[2u * pair], iq_input[2u * pair + 1u],
                        &iq_output[2u * pair], &iq_output[2u * pair + 1u]);
  }
}
