#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr int kPhaseCount = 192;

int16_t saturate(int32_t value, uint64_t &saturations) {
  if (value > INT16_MAX) {
    ++saturations;
    return INT16_MAX;
  }
  if (value < INT16_MIN) {
    ++saturations;
    return INT16_MIN;
  }
  return static_cast<int16_t>(value);
}

long parse_long(const char *text, const char *name) {
  char *end = nullptr;
  errno = 0;
  const long value = std::strtol(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0') {
    std::fprintf(stderr, "iq-shift: invalid %s: %s\n", name, text);
    std::exit(2);
  }
  return value;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 4) {
    std::fprintf(stderr,
                 "usage: %s <sample-rate> <offset-hz> <gain-shift>\n",
                 argv[0]);
    return 2;
  }
  const long sample_rate = parse_long(argv[1], "sample rate");
  const long offset_hz = parse_long(argv[2], "offset");
  const long gain_shift = parse_long(argv[3], "gain shift");
  if (sample_rate <= 0 || std::labs(offset_hz) > sample_rate / 2 ||
      gain_shift < 0 || gain_shift > 8) {
    std::fprintf(stderr,
                 "iq-shift: require rate>0, |offset|<=rate/2, shift=0..8\n");
    return 2;
  }

  int16_t sine[kPhaseCount];
  int16_t cosine[kPhaseCount];
  constexpr double kPi = 3.14159265358979323846;
  for (int phase = 0; phase < kPhaseCount; ++phase) {
    const double angle = 2.0 * kPi * phase / kPhaseCount;
    sine[phase] = static_cast<int16_t>(std::lround(32767.0 * std::sin(angle)));
    cosine[phase] =
        static_cast<int16_t>(std::lround(32767.0 * std::cos(angle)));
  }
  const int phase_step = static_cast<int>(std::lround(
      static_cast<double>(offset_hz) * kPhaseCount / sample_rate));
  const double actual_offset =
      static_cast<double>(phase_step) * sample_rate / kPhaseCount;
  std::fprintf(stderr,
               "iq-shift: S16 IQ %ld sps, mix %+.1f Hz, gain x%ld\n",
               sample_rate, actual_offset, 1L << gain_shift);

  std::vector<int16_t> samples(32768 * 2);
  int phase = 0;
  uint64_t complex_samples = 0;
  uint64_t saturations = 0;
  int peak_in = 0;
  int peak_out = 0;
  for (;;) {
    const size_t count =
        std::fread(samples.data(), sizeof(samples[0]), samples.size(), stdin);
    if (count == 0)
      break;
    if ((count & 1u) != 0) {
      std::fprintf(stderr, "iq-shift: truncated complex sample\n");
      return 3;
    }
    for (size_t index = 0; index < count; index += 2) {
      const int32_t i = samples[index];
      const int32_t q = samples[index + 1];
      peak_in = std::max(peak_in,
                         std::max(std::abs(i), std::abs(q)));
      // Match dream_q15_mixer: positive offset multiplies IQ by exp(-j*w*t).
      int32_t mixed_i = i * cosine[phase] + q * sine[phase];
      int32_t mixed_q = q * cosine[phase] - i * sine[phase];
      mixed_i += mixed_i >= 0 ? 1 << 14 : -(1 << 14);
      mixed_q += mixed_q >= 0 ? 1 << 14 : -(1 << 14);
      mixed_i = (mixed_i >> 15) * (1 << gain_shift);
      mixed_q = (mixed_q >> 15) * (1 << gain_shift);
      samples[index] = saturate(mixed_i, saturations);
      samples[index + 1] = saturate(mixed_q, saturations);
      peak_out = std::max(peak_out,
                          std::max(std::abs(static_cast<int>(samples[index])),
                                   std::abs(static_cast<int>(samples[index + 1]))));
      phase += phase_step;
      phase %= kPhaseCount;
      if (phase < 0)
        phase += kPhaseCount;
      ++complex_samples;
    }
    if (std::fwrite(samples.data(), sizeof(samples[0]), count, stdout) != count) {
      if (errno != EPIPE)
        std::fprintf(stderr, "iq-shift: output failed: %s\n",
                     std::strerror(errno));
      return errno == EPIPE ? 0 : 4;
    }
    if (complex_samples != 0 &&
        (complex_samples % (static_cast<uint64_t>(sample_rate) * 10)) <
            count / 2) {
      std::fprintf(stderr,
                   "iq-shift: samples=%llu input-peak=%d output-peak=%d "
                   "saturated=%llu\n",
                   static_cast<unsigned long long>(complex_samples), peak_in,
                   peak_out, static_cast<unsigned long long>(saturations));
      peak_in = 0;
      peak_out = 0;
    }
  }
  return std::ferror(stdin) ? 5 : 0;
}
