#include "aacdecoder_lib.h"
#include "fdk_ch32_allocator.h"
#include "fdk_ch32_decoder.h"
#include "sourcedecoders/fdk_pcm_limiter_float.h"

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

constexpr size_t kMaximumPcmSamples = 2U * 2U * 2048U;
constexpr size_t kFastBytes = 9U * 1024U;
constexpr size_t kBulkBytes = 190U * 1024U;
constexpr size_t kComparisonSamples = 256U * 1024U;

alignas(16) uint8_t fast_memory[kFastBytes];
alignas(16) uint8_t bulk_memory[kBulkBytes];
volatile uint64_t output_guard;

struct Fixture {
  std::vector<uint8_t> config;
  std::vector<uint8_t> fdk_config;
  std::vector<size_t> sizes;
  std::vector<uint8_t> access_units;
  size_t stride = 0;
  uint64_t compressed_bytes = 0;
  bool fdk_drm = false;
};

struct Mutation {
  size_t access_unit = std::numeric_limits<size_t>::max();
  size_t truncate_bytes = 0;
  size_t xor_offset = std::numeric_limits<size_t>::max();
  size_t xor_length = 1;
  uint8_t xor_mask = 0;
  uint64_t xor_seed = 0;
  bool recovery = false;
  bool quiet = false;

  bool enabled() const {
    return access_unit != std::numeric_limits<size_t>::max();
  }
};

struct Result {
  double seconds = 0.0;
  uint64_t frames = 0;
  uint64_t samples = 0;
  uint64_t hash = UINT64_C(1469598103934665603);
  uint64_t clipped = 0;
  uint64_t full_scale = 0;
  uint64_t nonfinite = 0;
  uint64_t raw_overrange = 0;
  uint64_t raw_nonfinite = 0;
  uint64_t decode_failures = 0;
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  uint32_t frame_samples = 0;
  int32_t peak = 0;
  long double square_sum = 0.0;
  size_t memory_peak = 0;
  size_t allocation_count = 0;
  size_t failed_allocations = 0;
  uint64_t accounted_samples = 0;
  std::vector<int16_t> comparison_pcm;
  FILE *pcm_dump = nullptr;
};

int fail(const char *message) {
  std::fprintf(stderr, "xHE decoder benchmark: FAIL: %s\n", message);
  return 1;
}

const char *ff_error(int error, char (&buffer)[AV_ERROR_MAX_STRING_SIZE]) {
  av_strerror(error, buffer, sizeof(buffer));
  return buffer;
}

uint64_t hash_sample(uint64_t hash, int16_t sample) {
  const uint16_t bits = static_cast<uint16_t>(sample);
  hash = (hash ^ (bits & 0xffU)) * UINT64_C(1099511628211);
  return (hash ^ (bits >> 8)) * UINT64_C(1099511628211);
}

void account_sample(Result &result, int16_t sample) {
  if (result.pcm_dump != nullptr)
    std::fwrite(&sample, sizeof(sample), 1, result.pcm_dump);
  result.hash = hash_sample(result.hash, sample);
  const int32_t magnitude = sample == INT16_MIN ? 32768 : std::abs(int(sample));
  result.peak = std::max(result.peak, magnitude);
  result.full_scale += magnitude >= 32767;
  result.square_sum += static_cast<long double>(sample) * sample;
  if (result.comparison_pcm.size() < kComparisonSamples)
    result.comparison_pcm.push_back(sample);
  ++result.accounted_samples;
}

void account_silence(Result &result, uint32_t channels, uint32_t frame_samples,
                     bool verify_pcm) {
  const size_t samples = size_t(channels) * frame_samples;
  if (verify_pcm) {
    for (size_t i = 0; i < samples; ++i)
      account_sample(result, 0);
  } else {
    output_guard ^= samples;
  }
  ++result.frames;
  result.samples += samples;
  result.channels = channels;
  result.frame_samples = frame_samples;
}

void access_unit_for_decode(const Fixture &fixture, const Mutation &mutation,
                            size_t index, std::vector<uint8_t> &scratch,
                            const uint8_t *&data, size_t &bytes) {
  data = fixture.access_units.data() + index * fixture.stride;
  bytes = fixture.sizes[index];
  if (index != mutation.access_unit)
    return;
  if (mutation.truncate_bytes != 0)
    bytes = std::min(bytes, mutation.truncate_bytes);
  if (mutation.xor_offset < bytes && mutation.xor_mask != 0) {
    scratch.assign(data, data + bytes);
    uint64_t state = mutation.xor_seed != 0 ? mutation.xor_seed
                                            : UINT64_C(0x9e3779b97f4a7c15);
    const size_t end = std::min(bytes, mutation.xor_offset +
                                      mutation.xor_length);
    for (size_t offset = mutation.xor_offset; offset < end; ++offset) {
      uint8_t mask = mutation.xor_mask;
      if (mutation.xor_length > 1) {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        mask = uint8_t((state * UINT64_C(2685821657736338717)) >> 56);
        if (mask == 0)
          mask = 1;
      }
      scratch[offset] ^= mask;
    }
    data = scratch.data();
  }
}

bool load_fixture(const char *raw_path, const char *sizes_path,
                  size_t config_bytes,
                  Fixture &fixture) {
  FILE *sizes = std::fopen(sizes_path, "r");
  FILE *raw = std::fopen(raw_path, "rb");
  if (sizes == nullptr || raw == nullptr)
    return false;

  size_t size = 0;
  size_t largest = 0;
  while (std::fscanf(sizes, "%zu", &size) == 1) {
    if (size == 0 || size > 65536) {
      std::fclose(sizes);
      std::fclose(raw);
      return false;
    }
    fixture.sizes.push_back(size);
    fixture.compressed_bytes += size;
    largest = std::max(largest, size);
  }
  std::fclose(sizes);
  if (fixture.sizes.empty()) {
    std::fclose(raw);
    return false;
  }

  fixture.config.resize(config_bytes);
  if (std::fread(fixture.config.data(), 1, fixture.config.size(), raw) !=
      fixture.config.size()) {
    std::fclose(raw);
    return false;
  }
  fixture.fdk_config = fixture.config;
  /* Every AVPacket must have zero padding even though the decoder is given
     its exact bit count. A fixed stride also removes allocation and copying
     from the timed loops for both implementations. */
  fixture.stride = (largest + AV_INPUT_BUFFER_PADDING_SIZE + 63U) & ~size_t(63U);
  fixture.access_units.assign(fixture.stride * fixture.sizes.size(), 0);
  for (size_t i = 0; i < fixture.sizes.size(); ++i) {
    if (std::fread(fixture.access_units.data() + i * fixture.stride, 1,
                   fixture.sizes[i], raw) != fixture.sizes[i]) {
      std::fclose(raw);
      return false;
    }
  }
  const bool exact = std::fgetc(raw) == EOF;
  std::fclose(raw);
  return exact;
}

int hex_nibble(char value) {
  if (value >= '0' && value <= '9')
    return value - '0';
  if (value >= 'a' && value <= 'f')
    return value - 'a' + 10;
  if (value >= 'A' && value <= 'F')
    return value - 'A' + 10;
  return -1;
}

bool set_fdk_drm_config(Fixture &fixture, const char *hex) {
  const size_t length = std::strlen(hex);
  if (length == 0 || (length & 1U))
    return false;
  fixture.fdk_config.resize(length / 2);
  for (size_t i = 0; i < fixture.fdk_config.size(); ++i) {
    const int high = hex_nibble(hex[2 * i]);
    const int low = hex_nibble(hex[2 * i + 1]);
    if (high < 0 || low < 0)
      return false;
    fixture.fdk_config[i] = uint8_t((high << 4) | low);
  }
  fixture.fdk_drm = true;
  return true;
}

bool run_fdk(const Fixture &fixture, const Mutation &mutation, bool verify_pcm,
             Result &result) {
  fdk_ch32_allocator_init(fast_memory, sizeof(fast_memory), bulk_memory,
                          sizeof(bulk_memory));
  fdk_ch32_decoder decoder{};
  const int transport = fixture.fdk_drm ? TT_DRM : TT_MP4_RAW;
  const unsigned layers = fixture.fdk_drm ? 3U : 1U;
  if (fdk_ch32_decoder_open(&decoder, transport, layers) != FDK_CH32_OK)
    return false;
  auto *pcm = static_cast<int16_t *>(FDK_port_calloc(
      kMaximumPcmSamples, sizeof(int16_t), 0));
  if (pcm == nullptr ||
      fdk_ch32_decoder_set_pcm_workspace(&decoder, pcm,
                                         kMaximumPcmSamples) != FDK_CH32_OK ||
      fdk_ch32_decoder_configure(&decoder, fixture.fdk_config.data(),
                                 fixture.fdk_config.size()) != FDK_CH32_OK) {
    fdk_ch32_decoder_close(&decoder);
    if (pcm != nullptr)
      FDK_port_free(pcm);
    return false;
  }

  const auto started = std::chrono::steady_clock::now();
  bool decoded = true;
  std::vector<uint8_t> scratch;
  for (size_t i = 0; i < fixture.sizes.size(); ++i) {
    const uint8_t *access_unit = nullptr;
    size_t access_unit_bytes = 0;
    access_unit_for_decode(fixture, mutation, i, scratch, access_unit,
                           access_unit_bytes);
    fdk_ch32_frame_info frame{};
    const int decode_status = fdk_ch32_decoder_decode(
        &decoder, access_unit, access_unit_bytes, pcm, kMaximumPcmSamples,
        &frame);
    if (decode_status != FDK_CH32_OK) {
      ++result.decode_failures;
      if (!mutation.quiet)
        std::fprintf(stderr, "FDK decode failed at AU %zu: status=%d\n", i,
                     decode_status);
      if (!mutation.recovery) {
        decoded = false;
        break;
      }
      account_silence(result, result.channels != 0 ? result.channels : 1,
                      result.frame_samples != 0 ? result.frame_samples : 4096,
                      verify_pcm);
      continue;
    }
    const size_t samples = size_t(frame.channels) * frame.samples_per_channel;
    if (samples == 0 || samples > kMaximumPcmSamples) {
      decoded = false;
      break;
    }
    if (verify_pcm) {
      for (size_t j = 0; j < samples; ++j)
        account_sample(result, pcm[j]);
    } else {
      output_guard ^= static_cast<uint16_t>(pcm[samples / 2]);
    }
    ++result.frames;
    result.samples += samples;
    result.sample_rate = frame.sample_rate;
    result.channels = frame.channels;
    result.frame_samples = frame.samples_per_channel;
  }
  result.seconds = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - started).count();

  fdk_ch32_allocator_stats stats{};
  fdk_ch32_allocator_get_stats(&stats);
  result.memory_peak = stats.peak_bytes;
  result.allocation_count = stats.allocation_count;
  result.failed_allocations = stats.failed_allocations;
  fdk_ch32_decoder_close(&decoder);
  FDK_port_free(pcm);
  return decoded && fdk_ch32_allocator_validate() == 0;
}

bool account_ffmpeg_frame(const AVFrame *frame, bool verify_pcm,
                          FdkPcmLimiterFloat<2> &limiter,
                          bool &limiter_configured,
                          std::vector<int16_t> &limited_pcm,
                          Result &result) {
  const int channels = frame->ch_layout.nb_channels;
  if (frame->format != AV_SAMPLE_FMT_FLTP || channels <= 0 || channels > 2 ||
      frame->nb_samples <= 0)
    return false;
  result.decode_failures += (frame->flags & AV_FRAME_FLAG_CORRUPT) != 0 ||
                            frame->decode_error_flags != 0;
  if (!limiter_configured) {
    if (!limiter.Configure(unsigned(frame->sample_rate), unsigned(channels)))
      return false;
    limiter_configured = true;
  } else if (result.sample_rate != 0 &&
             (result.sample_rate != unsigned(frame->sample_rate) ||
              result.channels != unsigned(channels))) {
    return false;
  }

  const float *planes[2] = {};
  for (int channel = 0; channel < channels; ++channel) {
    planes[channel] = reinterpret_cast<const float *>(
        frame->extended_data[channel]);
    for (int sample = 0; sample < frame->nb_samples; ++sample) {
      const float value = planes[channel][sample];
      if (!std::isfinite(value)) {
        ++result.raw_nonfinite;
        return false;
      }
      result.raw_overrange += value > 32767.0f / 32768.0f || value < -1.0f;
    }
  }

  limited_pcm.resize(size_t(channels) * frame->nb_samples);
  if (!limiter.ApplyPlanar(planes, unsigned(channels),
                           size_t(frame->nb_samples), limited_pcm.data()))
    return false;
  if (verify_pcm)
    for (int16_t sample : limited_pcm)
      account_sample(result, sample);
  else
    output_guard ^= uint16_t(limited_pcm[limited_pcm.size() / 2]);
  ++result.frames;
  result.samples += uint64_t(channels) * frame->nb_samples;
  result.sample_rate = frame->sample_rate;
  result.channels = channels;
  result.frame_samples = frame->nb_samples;
  return true;
}

bool receive_ffmpeg(AVCodecContext *context, AVFrame *frame, bool verify_pcm,
                    FdkPcmLimiterFloat<2> &limiter,
                    bool &limiter_configured,
                    std::vector<int16_t> &limited_pcm,
                    Result &result) {
  for (;;) {
    const int status = avcodec_receive_frame(context, frame);
    if (status == AVERROR(EAGAIN) || status == AVERROR_EOF)
      return true;
    if (status < 0) {
      char buffer[AV_ERROR_MAX_STRING_SIZE];
      std::fprintf(stderr, "FFmpeg receive failed: %s\n",
                   ff_error(status, buffer));
      return false;
    }
    const bool accounted = account_ffmpeg_frame(
        frame, verify_pcm, limiter, limiter_configured, limited_pcm, result);
    av_frame_unref(frame);
    if (!accounted)
      return false;
  }
}

bool run_ffmpeg(const Fixture &fixture, const Mutation &mutation,
                bool verify_pcm, Result &result) {
  const AVCodec *codec = avcodec_find_decoder_by_name("aac");
  AVCodecContext *context = codec != nullptr ? avcodec_alloc_context3(codec)
                                              : nullptr;
  AVPacket *packet = av_packet_alloc();
  AVFrame *frame = av_frame_alloc();
  if (context == nullptr || packet == nullptr || frame == nullptr) {
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    return false;
  }
  context->thread_count = 1;
  context->err_recognition = AV_EF_CRCCHECK | AV_EF_BITSTREAM |
                             AV_EF_BUFFER | AV_EF_EXPLODE | AV_EF_CAREFUL;
  context->extradata = static_cast<uint8_t *>(av_mallocz(
      fixture.config.size() + AV_INPUT_BUFFER_PADDING_SIZE));
  if (context->extradata == nullptr) {
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    return false;
  }
  std::memcpy(context->extradata, fixture.config.data(), fixture.config.size());
  context->extradata_size = int(fixture.config.size());
  int status = avcodec_open2(context, codec, nullptr);
  if (status < 0) {
    char buffer[AV_ERROR_MAX_STRING_SIZE];
    std::fprintf(stderr, "FFmpeg open failed: %s\n", ff_error(status, buffer));
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    return false;
  }

  bool decoded = true;
  bool limiter_configured = false;
  FdkPcmLimiterFloat<2> limiter;
  std::vector<int16_t> limited_pcm;
  std::vector<uint8_t> scratch;
  auto emit_silence = [&]() {
    const uint32_t channels = result.channels != 0 ? result.channels : 1;
    const uint32_t frames = result.frame_samples != 0
        ? result.frame_samples : 4096;
    if (!limiter_configured) {
      account_silence(result, channels, frames, verify_pcm);
      return;
    }
    limited_pcm.resize(size_t(channels) * frames);
    if (!limiter.ApplySilence(frames, limited_pcm.data())) {
      account_silence(result, channels, frames, verify_pcm);
      return;
    }
    if (verify_pcm)
      for (int16_t sample : limited_pcm)
        account_sample(result, sample);
    else
      output_guard ^= uint16_t(limited_pcm[limited_pcm.size() / 2]);
    ++result.frames;
    result.samples += uint64_t(channels) * frames;
  };
  const auto started = std::chrono::steady_clock::now();
  for (size_t i = 0; i < fixture.sizes.size(); ++i) {
    const uint8_t *access_unit = nullptr;
    size_t access_unit_bytes = 0;
    access_unit_for_decode(fixture, mutation, i, scratch, access_unit,
                           access_unit_bytes);
    packet->data = const_cast<uint8_t *>(access_unit);
    packet->size = int(access_unit_bytes);
    status = avcodec_send_packet(context, packet);
    const bool received = status >= 0 &&
        receive_ffmpeg(context, frame, verify_pcm, limiter,
                       limiter_configured, limited_pcm, result);
    if (status < 0 || !received) {
      ++result.decode_failures;
      char buffer[AV_ERROR_MAX_STRING_SIZE];
      if (status < 0 && !mutation.quiet)
        std::fprintf(stderr, "FFmpeg send failed at AU %zu: %s\n", i,
                     ff_error(status, buffer));
      else if (!mutation.quiet)
        std::fprintf(stderr, "FFmpeg receive failed after AU %zu\n", i);
      if (!mutation.recovery) {
        decoded = false;
        break;
      }
      emit_silence();
      continue;
    }
  }
  if (decoded) {
    status = avcodec_send_packet(context, nullptr);
    decoded = status >= 0 &&
        receive_ffmpeg(context, frame, verify_pcm, limiter,
                       limiter_configured, limited_pcm, result);
  }
  result.seconds = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - started).count();

  packet->data = nullptr;
  packet->size = 0;
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&context);
  return decoded;
}

double median(std::vector<double> values) {
  std::sort(values.begin(), values.end());
  const size_t middle = values.size() / 2;
  return values.size() & 1U ? values[middle]
                            : (values[middle - 1] + values[middle]) * 0.5;
}

void print_result(const char *name, const Result &result) {
  const double rms = result.samples != 0
      ? std::sqrt(static_cast<double>(result.square_sum / result.samples))
      : 0.0;
  std::printf("%s verification: frames=%llu samples=%llu rate=%u channels=%u "
              "frame=%u hash=%016llx peak=%d rms=%.2f clipped=%llu "
              "full_scale=%llu nonfinite=%llu raw_overrange=%llu "
              "raw_nonfinite=%llu decode_failures=%llu\n",
              name, static_cast<unsigned long long>(result.frames),
              static_cast<unsigned long long>(result.samples),
              result.sample_rate, result.channels, result.frame_samples,
              static_cast<unsigned long long>(result.hash), result.peak, rms,
              static_cast<unsigned long long>(result.clipped),
              static_cast<unsigned long long>(result.full_scale),
              static_cast<unsigned long long>(result.nonfinite),
              static_cast<unsigned long long>(result.raw_overrange),
              static_cast<unsigned long long>(result.raw_nonfinite),
              static_cast<unsigned long long>(result.decode_failures));
}

bool print_comparison(const Result &reference, const Result &test) {
  const size_t samples = std::min(reference.comparison_pcm.size(),
                                  test.comparison_pcm.size());
  long double reference_energy = 0.0;
  long double test_energy = 0.0;
  long double error_energy = 0.0;
  long double dot = 0.0;
  uint64_t exact = 0;

  for (size_t i = 0; i < samples; ++i) {
    const long double ref = reference.comparison_pcm[i];
    const long double value = test.comparison_pcm[i];
    const long double error = ref - value;
    reference_energy += ref * ref;
    test_energy += value * value;
    error_energy += error * error;
    dot += ref * value;
    exact += reference.comparison_pcm[i] == test.comparison_pcm[i];
  }

  const long double gain = test_energy > 0.0 ? dot / test_energy : 0.0;
  long double fitted_error_energy = 0.0;
  for (size_t i = 0; i < samples; ++i) {
    const long double error = reference.comparison_pcm[i] -
                              gain * test.comparison_pcm[i];
    fitted_error_energy += error * error;
  }

  const double snr = error_energy > 0.0
      ? 10.0 * std::log10(double(reference_energy / error_energy))
      : INFINITY;
  const double fitted_snr = fitted_error_energy > 0.0
      ? 10.0 * std::log10(double(reference_energy / fitted_error_energy))
      : INFINITY;
  const double correlation = reference_energy > 0.0 && test_energy > 0.0
      ? double(dot / std::sqrt(reference_energy * test_energy)) : 0.0;

  struct Alignment {
    int lag = 0;
    long double correlation = 0.0;
    long double gain = 0.0;
    long double snr = 0.0;
  } best;
  const int max_lag = std::min<int>(4096, int(samples / 4));
  auto alignment_correlation = [&](int lag, size_t sample_step,
                                   long double *aligned_dot_out,
                                   long double *aligned_test_energy_out,
                                   long double *aligned_reference_energy_out) {
    const size_t reference_start = lag < 0 ? size_t(-lag) : 0;
    const size_t test_start = lag > 0 ? size_t(lag) : 0;
    const size_t count = samples - std::max(reference_start, test_start);
    long double aligned_reference_energy = 0.0;
    long double aligned_test_energy = 0.0;
    long double aligned_dot = 0.0;

    for (size_t i = 0; i < count; i += sample_step) {
      const long double ref = reference.comparison_pcm[reference_start + i];
      const long double value = test.comparison_pcm[test_start + i];
      aligned_reference_energy += ref * ref;
      aligned_test_energy += value * value;
      aligned_dot += ref * value;
    }
    if (aligned_reference_energy == 0.0 || aligned_test_energy == 0.0)
      return 0.0L;
    *aligned_dot_out = aligned_dot;
    *aligned_test_energy_out = aligned_test_energy;
    *aligned_reference_energy_out = aligned_reference_energy;
    return aligned_dot / std::sqrt(aligned_reference_energy *
                                    aligned_test_energy);
  };

  int coarse_lag = 0;
  for (int lag = -max_lag; lag <= max_lag; lag += 8) {
    long double aligned_dot, aligned_test_energy, aligned_reference_energy;
    const long double aligned_correlation = alignment_correlation(
        lag, 8, &aligned_dot, &aligned_test_energy,
        &aligned_reference_energy);
    if (aligned_correlation > best.correlation) {
      best.correlation = aligned_correlation;
      coarse_lag = lag;
    }
  }
  best.correlation = 0.0;
  for (int lag = std::max(-max_lag, coarse_lag - 8);
       lag <= std::min(max_lag, coarse_lag + 8); ++lag) {
    long double aligned_dot, aligned_test_energy, aligned_reference_energy;
    const long double aligned_correlation = alignment_correlation(
        lag, 1, &aligned_dot, &aligned_test_energy,
        &aligned_reference_energy);
    if (aligned_correlation <= best.correlation)
      continue;

    best.lag = lag;
    best.correlation = aligned_correlation;
    best.gain = aligned_dot / aligned_test_energy;
    const size_t reference_start = lag < 0 ? size_t(-lag) : 0;
    const size_t test_start = lag > 0 ? size_t(lag) : 0;
    const size_t count = samples - std::max(reference_start, test_start);
    long double aligned_error_energy = 0.0;
    for (size_t i = 0; i < count; ++i) {
      const long double error = reference.comparison_pcm[reference_start + i] -
          best.gain * test.comparison_pcm[test_start + i];
      aligned_error_energy += error * error;
    }
    best.snr = aligned_error_energy > 0.0
        ? 10.0 * std::log10(aligned_reference_energy / aligned_error_energy)
        : INFINITY;
  }

  std::printf("PCM comparison (first %zu samples): exact=%.4f%% snr=%.2fdB "
              "correlation=%.6f fitted_gain=%.6Lf fitted_snr=%.2fdB "
              "best_lag=%d best_correlation=%.6Lf best_gain=%.6Lf "
              "best_snr=%.2LfdB\n",
              samples, samples ? 100.0 * exact / samples : 0.0, snr, correlation,
              gain, fitted_snr, best.lag, best.correlation, best.gain,
              best.snr);

  bool similar = best.correlation >= 0.90L && best.gain >= 0.80L &&
                 best.gain <= 1.20L;
  if (reference.channels == 2 && test.channels == 2 && !(best.lag & 1)) {
    const size_t reference_start = best.lag < 0 ? size_t(-best.lag) : 0;
    const size_t test_start = best.lag > 0 ? size_t(best.lag) : 0;
    const size_t count = samples - std::max(reference_start, test_start);
    long double mid_reference_energy = 0.0;
    long double mid_test_energy = 0.0;
    long double mid_dot = 0.0;
    long double side_reference_energy = 0.0;
    long double side_test_energy = 0.0;

    for (size_t i = 0; i + 1 < count; i += 2) {
      const long double ref_l = reference.comparison_pcm[reference_start + i];
      const long double ref_r = reference.comparison_pcm[reference_start + i + 1];
      const long double test_l = test.comparison_pcm[test_start + i];
      const long double test_r = test.comparison_pcm[test_start + i + 1];
      const long double ref_mid = ref_l + ref_r;
      const long double test_mid = test_l + test_r;
      const long double ref_side = ref_l - ref_r;
      const long double test_side = test_l - test_r;
      mid_reference_energy += ref_mid * ref_mid;
      mid_test_energy += test_mid * test_mid;
      mid_dot += ref_mid * test_mid;
      side_reference_energy += ref_side * ref_side;
      side_test_energy += test_side * test_side;
    }
    const long double mid_correlation = mid_reference_energy > 0.0L &&
            mid_test_energy > 0.0L
        ? mid_dot / std::sqrt(mid_reference_energy * mid_test_energy) : 0.0L;
    const long double mid_gain = mid_test_energy > 0.0L
        ? mid_dot / mid_test_energy : 0.0L;
    const long double side_energy_db = side_reference_energy > 0.0L &&
            side_test_energy > 0.0L
        ? 10.0L * std::log10(side_test_energy / side_reference_energy)
        : -INFINITY;
    std::printf("Stereo invariants: mid_correlation=%.6Lf mid_gain=%.6Lf "
                "side_energy_error=%+.2LfdB\n",
                mid_correlation, mid_gain, side_energy_db);
    similar = similar && mid_correlation >= 0.98L && mid_gain >= 0.85L &&
              mid_gain <= 1.15L && std::fabs(side_energy_db) <= 3.5L;
  }
  return similar;
}

long double normalized_pcm_error(const Result &clean, const Result &mutated,
                                 size_t first_frame) {
  const size_t frame_samples = size_t(clean.channels) * clean.frame_samples;
  const size_t begin = std::min(first_frame * frame_samples,
                                clean.comparison_pcm.size());
  const size_t end = std::min(clean.comparison_pcm.size(),
                              mutated.comparison_pcm.size());
  if (begin >= end)
    return 0.0L;

  long double clean_energy = 0.0L;
  long double error_energy = 0.0L;
  for (size_t i = begin; i < end; ++i) {
    const long double clean_sample = clean.comparison_pcm[i];
    const long double error = clean_sample - mutated.comparison_pcm[i];
    clean_energy += clean_sample * clean_sample;
    error_energy += error * error;
  }
  const long double samples = end - begin;
  const long double clean_rms = std::sqrt(clean_energy / samples);
  const long double error_rms = std::sqrt(error_energy / samples);
  return error_rms / std::max(16.0L, clean_rms);
}

size_t last_affected_frame(const Result &clean, const Result &mutated,
                           size_t first_frame) {
  const size_t frame_samples = size_t(clean.channels) * clean.frame_samples;
  const size_t samples = std::min(clean.comparison_pcm.size(),
                                  mutated.comparison_pcm.size());
  const size_t frames = frame_samples != 0 ? samples / frame_samples : 0;
  size_t last = first_frame;
  bool affected = false;
  for (size_t frame = first_frame; frame < frames; ++frame) {
    long double clean_energy = 0.0L;
    long double error_energy = 0.0L;
    const size_t begin = frame * frame_samples;
    const size_t end = begin + frame_samples;
    for (size_t i = begin; i < end; ++i) {
      const long double clean_sample = clean.comparison_pcm[i];
      const long double error = clean_sample - mutated.comparison_pcm[i];
      clean_energy += clean_sample * clean_sample;
      error_energy += error * error;
    }
    const long double clean_rms = std::sqrt(clean_energy / frame_samples);
    const long double error_rms = std::sqrt(error_energy / frame_samples);
    if (error_rms / std::max(16.0L, clean_rms) > 0.10L) {
      affected = true;
      last = frame;
    }
  }
  return affected ? last : first_frame;
}

uint64_t fuzz_random(uint64_t &state) {
  state ^= state >> 12;
  state ^= state << 25;
  state ^= state >> 27;
  return state * UINT64_C(2685821657736338717);
}

void print_mutation(const char *kind, size_t index, const Mutation &mutation,
                    const Result &fdk, const Result &ffmpeg,
                    long double fdk_tail, long double ffmpeg_tail,
                    size_t fdk_last, size_t ffmpeg_last) {
  std::fprintf(stderr,
      "fuzz %s case=%zu au=%zu truncate=%zu offset=%zu length=%zu "
      "mask=0x%02x seed=%llu fdk_peak=%d ff_peak=%d ff_clip=%llu "
      "ff_nonfinite=%llu ff_raw_over=%llu ff_raw_nonfinite=%llu "
      "ff_fail=%llu tail=%.3Lf/%.3Lf last=%zu/%zu\n",
      kind, index, mutation.access_unit, mutation.truncate_bytes,
      mutation.xor_offset, mutation.xor_length, mutation.xor_mask,
      static_cast<unsigned long long>(mutation.xor_seed), fdk.peak,
      ffmpeg.peak, static_cast<unsigned long long>(ffmpeg.clipped),
      static_cast<unsigned long long>(ffmpeg.nonfinite),
      static_cast<unsigned long long>(ffmpeg.raw_overrange),
      static_cast<unsigned long long>(ffmpeg.raw_nonfinite),
      static_cast<unsigned long long>(ffmpeg.decode_failures), fdk_tail,
      ffmpeg_tail,
      fdk_last, ffmpeg_last);
}

int run_differential_fuzz(const Fixture &fixture, size_t requested_cases,
                          const char *mode, uint64_t seed) {
  Mutation clean_mutation;
  clean_mutation.recovery = true;
  clean_mutation.quiet = true;
  Result clean_fdk;
  Result clean_ffmpeg;
  av_log_set_level(AV_LOG_QUIET);
  if (!run_fdk(fixture, clean_mutation, true, clean_fdk) ||
      !run_ffmpeg(fixture, clean_mutation, true, clean_ffmpeg))
    return fail("could not establish differential-fuzz clean baselines");

  const bool exhaustive = std::strcmp(mode, "exhaustive-bits") == 0;
  if (!exhaustive && std::strcmp(mode, "mixed") != 0)
    return fail("XHE_BENCH_FUZZ_MODE must be mixed or exhaustive-bits");
  size_t total_bytes = 0;
  for (size_t bytes : fixture.sizes)
    total_bytes += bytes;
  const size_t cases = exhaustive ? total_bytes * 8 : requested_cases;
  if (cases == 0 || cases > total_bytes * 64)
    return fail("differential-fuzz case count is invalid");

  size_t unsafe = 0;
  size_t sticky = 0;
  size_t structural = 0;
  size_t fdk_full_scale_cases = 0;
  size_t ffmpeg_full_scale_cases = 0;
  size_t reported = 0;
  int maximum_fdk_peak = 0;
  int maximum_ffmpeg_peak = 0;
  long double worst_tail_ratio = 0.0L;
  Mutation worst_tail_mutation;
  size_t worst_tail_index = 0;

  uint64_t random_state = seed != 0 ? seed : UINT64_C(0x44524d5848454141);
  for (size_t index = 0; index < cases; ++index) {
    Mutation mutation;
    mutation.recovery = true;
    mutation.quiet = true;
    if (exhaustive) {
      size_t global_byte = index / 8;
      mutation.xor_mask = uint8_t(1U << (index & 7U));
      for (size_t au = 0; au < fixture.sizes.size(); ++au) {
        if (global_byte < fixture.sizes[au]) {
          mutation.access_unit = au;
          mutation.xor_offset = global_byte;
          break;
        }
        global_byte -= fixture.sizes[au];
      }
    } else {
      mutation.access_unit = index % fixture.sizes.size();
      const size_t au_bytes = fixture.sizes[mutation.access_unit];
      mutation.xor_offset = fuzz_random(random_state) % au_bytes;
      const unsigned kind = index % 10;
      if (kind < 6) {
        mutation.xor_mask = uint8_t(1U << (fuzz_random(random_state) & 7U));
      } else if (kind < 8) {
        mutation.xor_mask = uint8_t(fuzz_random(random_state));
        if (mutation.xor_mask == 0)
          mutation.xor_mask = 1;
      } else if (kind == 8 && au_bytes > 1) {
        mutation.truncate_bytes = 1 + fuzz_random(random_state) %
                                      (au_bytes - 1);
        mutation.xor_offset = std::numeric_limits<size_t>::max();
      } else {
        mutation.xor_mask = 1;
        mutation.xor_length = 2 + fuzz_random(random_state) % 7;
        mutation.xor_seed = fuzz_random(random_state);
      }
    }

    Result fdk;
    Result ffmpeg;
    const bool fdk_ok = run_fdk(fixture, mutation, true, fdk);
    const bool ffmpeg_ok = run_ffmpeg(fixture, mutation, true, ffmpeg);
    const bool structure_ok = fdk_ok && ffmpeg_ok &&
        fdk.frames == fixture.sizes.size() &&
        ffmpeg.frames == fixture.sizes.size() &&
        fdk.samples == clean_fdk.samples &&
        ffmpeg.samples == clean_ffmpeg.samples;

    maximum_fdk_peak = std::max(maximum_fdk_peak, fdk.peak);
    maximum_ffmpeg_peak = std::max(maximum_ffmpeg_peak, ffmpeg.peak);
    fdk_full_scale_cases += fdk.full_scale != 0;
    ffmpeg_full_scale_cases += ffmpeg.full_scale != 0;

    size_t independent = fixture.sizes.size();
    for (size_t au = mutation.access_unit + 1; au < fixture.sizes.size(); ++au) {
      if (fixture.access_units[au * fixture.stride] & 0x80U) {
        independent = au;
        break;
      }
    }
    const size_t recovery_frame = independent < fixture.sizes.size()
        ? std::min(independent + 2, fixture.sizes.size())
        : fixture.sizes.size();
    const long double fdk_tail = recovery_frame < fixture.sizes.size()
        ? normalized_pcm_error(clean_fdk, fdk, recovery_frame) : 0.0L;
    const long double ffmpeg_tail = recovery_frame < fixture.sizes.size()
        ? normalized_pcm_error(clean_ffmpeg, ffmpeg, recovery_frame) : 0.0L;
    const size_t fdk_last = last_affected_frame(clean_fdk, fdk,
                                                mutation.access_unit);
    const size_t ffmpeg_last = last_affected_frame(clean_ffmpeg, ffmpeg,
                                                   mutation.access_unit);
    const long double tail_ratio = ffmpeg_tail /
                                   std::max(0.01L, fdk_tail);
    if (tail_ratio > worst_tail_ratio) {
      worst_tail_ratio = tail_ratio;
      worst_tail_mutation = mutation;
      worst_tail_index = index;
    }

    const bool case_unsafe = ffmpeg.clipped != 0 || ffmpeg.nonfinite != 0;
    const bool case_sticky = recovery_frame < fixture.sizes.size() &&
        ((ffmpeg_tail > 0.50L && ffmpeg_tail > fdk_tail * 4.0L + 0.25L) ||
         (ffmpeg_last > fdk_last + 2 && ffmpeg_tail > 0.25L));
    unsafe += case_unsafe;
    sticky += case_sticky;
    structural += !structure_ok;
    if ((case_unsafe || case_sticky || !structure_ok) && reported < 30) {
      print_mutation(!structure_ok ? "structure" :
                     case_unsafe ? "unsafe" : "sticky",
                     index, mutation, fdk, ffmpeg, fdk_tail, ffmpeg_tail,
                     fdk_last, ffmpeg_last);
      ++reported;
    }
  }

  std::printf("differential fuzz: mode=%s cases=%zu seed=%llu "
              "unsafe=%zu sticky=%zu structural=%zu\n",
              mode, cases, static_cast<unsigned long long>(seed), unsafe,
              sticky, structural);
  std::printf("differential fuzz peaks: FDK=%d FFmpeg=%d "
              "full_scale_cases=%zu/%zu worst_tail_ratio=%.3Lf "
              "worst_case=%zu au=%zu offset=%zu mask=0x%02x\n",
              maximum_fdk_peak, maximum_ffmpeg_peak, fdk_full_scale_cases,
              ffmpeg_full_scale_cases, worst_tail_ratio, worst_tail_index,
              worst_tail_mutation.access_unit, worst_tail_mutation.xor_offset,
              worst_tail_mutation.xor_mask);
  return unsafe == 0 && sticky == 0 && structural == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 3 || argc > 7) {
    std::fprintf(stderr,
                 "usage: %s stream.raw access-unit-sizes.txt [runs] "
                 "[config-bytes] [expected-fdk-hash] [fdk-only|ffmpeg-only]\n",
                 argv[0]);
    return 2;
  }
  const int runs = argc >= 4 ? std::atoi(argv[3]) : 5;
  const bool ffmpeg_only = argc >= 7 && std::strcmp(argv[6], "ffmpeg-only") == 0;
  if (runs < 1 || runs > (ffmpeg_only ? 5000 : 100))
    return fail(ffmpeg_only ? "ffmpeg-only runs must be between 1 and 5000"
                            : "runs must be between 1 and 100");
  const unsigned long config_bytes = argc >= 5 ? std::strtoul(argv[4], nullptr, 0)
                                                : 24;
  if (config_bytes == 0 || config_bytes > 1024)
    return fail("config-bytes must be between 1 and 1024");
  const uint64_t expected_fdk_hash = argc >= 6
      ? std::strtoull(argv[5], nullptr, 16)
      : 0;
  const bool fdk_only = argc >= 7 && std::strcmp(argv[6], "fdk-only") == 0;
  if (argc >= 7 && !fdk_only && !ffmpeg_only)
    return fail("mode must be fdk-only or ffmpeg-only");

  Fixture fixture;
  if (!load_fixture(argv[1], argv[2], config_bytes, fixture))
    return fail("could not load the raw USAC fixture");
  if (const char *fdk_drm_config = std::getenv("XHE_BENCH_FDK_CONFIG_HEX")) {
    if (!set_fdk_drm_config(fixture, fdk_drm_config))
      return fail("XHE_BENCH_FDK_CONFIG_HEX is not valid hexadecimal");
  }
  if (const char *max_aus_env = std::getenv("XHE_BENCH_MAX_AUS")) {
    const size_t max_aus = std::strtoull(max_aus_env, nullptr, 0);
    if (max_aus != 0 && max_aus < fixture.sizes.size())
      fixture.sizes.resize(max_aus);
  }
  if (const char *skip_aus_env = std::getenv("XHE_BENCH_SKIP_AUS")) {
    const size_t skip_aus = std::strtoull(skip_aus_env, nullptr, 0);
    if (skip_aus >= fixture.sizes.size())
      return fail("XHE_BENCH_SKIP_AUS must leave at least one access unit");
    if (skip_aus != 0) {
      fixture.sizes.erase(fixture.sizes.begin(),
                          fixture.sizes.begin() + skip_aus);
      fixture.access_units.erase(
          fixture.access_units.begin(),
          fixture.access_units.begin() + skip_aus * fixture.stride);
    }
  }
  Mutation mutation;
  if (const char *value = std::getenv("XHE_BENCH_CORRUPT_AU"))
    mutation.access_unit = std::strtoull(value, nullptr, 0);
  if (const char *value = std::getenv("XHE_BENCH_TRUNCATE_BYTES"))
    mutation.truncate_bytes = std::strtoull(value, nullptr, 0);
  if (const char *value = std::getenv("XHE_BENCH_XOR_OFFSET"))
    mutation.xor_offset = std::strtoull(value, nullptr, 0);
  if (const char *value = std::getenv("XHE_BENCH_XOR_MASK"))
    mutation.xor_mask = uint8_t(std::strtoul(value, nullptr, 0));
  if (const char *value = std::getenv("XHE_BENCH_XOR_LENGTH"))
    mutation.xor_length = std::strtoull(value, nullptr, 0);
  if (const char *value = std::getenv("XHE_BENCH_XOR_SEED"))
    mutation.xor_seed = std::strtoull(value, nullptr, 0);
  mutation.recovery = std::getenv("XHE_BENCH_RECOVERY") != nullptr;
  if (mutation.enabled() && mutation.access_unit >= fixture.sizes.size())
    return fail("XHE_BENCH_CORRUPT_AU is outside the fixture");
  if (mutation.enabled() && mutation.truncate_bytes == 0 &&
      (mutation.xor_offset == std::numeric_limits<size_t>::max() ||
       mutation.xor_mask == 0))
    return fail("a corruption requires truncation or a non-zero XOR mask");
  fixture.compressed_bytes = 0;
  for (size_t bytes : fixture.sizes)
    fixture.compressed_bytes += bytes;
  av_log_set_level(std::getenv("XHE_BENCH_FFMPEG_DEBUG") != nullptr
                       ? AV_LOG_DEBUG : AV_LOG_ERROR);

  if (const char *fuzz_cases = std::getenv("XHE_BENCH_FUZZ_CASES")) {
    const size_t cases = std::strtoull(fuzz_cases, nullptr, 0);
    const char *mode = std::getenv("XHE_BENCH_FUZZ_MODE");
    if (mode == nullptr)
      mode = "mixed";
    uint64_t seed = UINT64_C(0x44524d5848454141);
    if (const char *fuzz_seed = std::getenv("XHE_BENCH_FUZZ_SEED"))
      seed = std::strtoull(fuzz_seed, nullptr, 0);
    return run_differential_fuzz(fixture, cases, mode, seed);
  }

  Result fdk_verify;
  Result ffmpeg_verify;
  char dump_path[1024];
  const char *dump_prefix = std::getenv("XHE_BENCH_DUMP_PREFIX");
  if (dump_prefix != nullptr) {
    std::snprintf(dump_path, sizeof(dump_path), "%s-fdk.s16", dump_prefix);
    fdk_verify.pcm_dump = std::fopen(dump_path, "wb");
    std::snprintf(dump_path, sizeof(dump_path), "%s-ffmpeg.s16", dump_prefix);
    ffmpeg_verify.pcm_dump = std::fopen(dump_path, "wb");
    if (fdk_verify.pcm_dump == nullptr || ffmpeg_verify.pcm_dump == nullptr)
      return fail("could not open PCM dump files");
  }
  if (!run_fdk(fixture, mutation, true, fdk_verify))
    return fail("FDK verification decode failed");
  if (fdk_verify.pcm_dump != nullptr)
    std::fclose(fdk_verify.pcm_dump);
  print_result("FDK", fdk_verify);
  if (expected_fdk_hash != 0 && fdk_verify.hash != expected_fdk_hash)
    return fail("FDK PCM differs from its MCU-port golden hash");
  if (fdk_verify.frames != fixture.sizes.size())
    return fail("FDK output frame count differs from the fixture");
  if (!fdk_only) {
    if (!run_ffmpeg(fixture, mutation, true, ffmpeg_verify))
      return fail("FFmpeg cannot decode this fixture; speed is not comparable");
    if (ffmpeg_verify.pcm_dump != nullptr)
      std::fclose(ffmpeg_verify.pcm_dump);
    print_result("FFmpeg", ffmpeg_verify);
    if (std::getenv("XHE_BENCH_REQUIRE_NO_CLIPPING") != nullptr &&
        ffmpeg_verify.clipped != 0)
      return fail("FFmpeg clipped while recovering from a corrupt access unit");
    const bool similar = print_comparison(fdk_verify, ffmpeg_verify);
    if (!similar && !mutation.recovery)
      return fail("FFmpeg output failed the audio-similarity gate");
    if (!similar && mutation.recovery)
      std::printf("recovery mode: cross-decoder similarity gate is diagnostic "
                  "only; compare each output with its clean baseline\n");
  }
  if (!fdk_only &&
      (ffmpeg_verify.frames != fixture.sizes.size() ||
       fdk_verify.samples != ffmpeg_verify.samples ||
       fdk_verify.sample_rate != ffmpeg_verify.sample_rate ||
       fdk_verify.channels != ffmpeg_verify.channels))
    return fail("decoder output structures differ");

  std::vector<double> fdk_times;
  std::vector<double> ffmpeg_times;
  for (int run = 0; run < runs; ++run) {
    Result first;
    Result second;
    if (ffmpeg_only) {
      if (!run_ffmpeg(fixture, mutation, false, first))
        return fail("timed FFmpeg decode failed");
      ffmpeg_times.push_back(first.seconds);
    } else if (fdk_only) {
      if (!run_fdk(fixture, mutation, false, first))
        return fail("timed FDK decode failed");
      fdk_times.push_back(first.seconds);
    } else if ((run & 1) == 0) {
      if (!run_fdk(fixture, mutation, false, first) ||
          !run_ffmpeg(fixture, mutation, false, second))
        return fail("timed decode failed");
      fdk_times.push_back(first.seconds);
      ffmpeg_times.push_back(second.seconds);
    } else {
      if (!run_ffmpeg(fixture, mutation, false, first) ||
          !run_fdk(fixture, mutation, false, second))
        return fail("timed decode failed");
      ffmpeg_times.push_back(first.seconds);
      fdk_times.push_back(second.seconds);
    }
  }

  const double audio_seconds = double(fdk_verify.samples) /
      (double(fdk_verify.sample_rate) * fdk_verify.channels);
  std::printf("fixture: access_units=%zu compressed=%llu audio=%.3fs runs=%d\n",
              fixture.sizes.size(),
              static_cast<unsigned long long>(fixture.compressed_bytes),
              audio_seconds, runs);
  double fdk_median = 0.0;
  if (!ffmpeg_only) {
    fdk_median = median(fdk_times);
    std::printf("FDK median: %.6fs %.1fx realtime peak_heap=%zu allocs=%zu "
                "failures=%zu\n", fdk_median, audio_seconds / fdk_median,
                fdk_verify.memory_peak, fdk_verify.allocation_count,
                fdk_verify.failed_allocations);
  }
  if (fdk_only) {
    std::printf("guard=%llu\n", static_cast<unsigned long long>(output_guard));
    return 0;
  }
  const double ffmpeg_median = median(ffmpeg_times);
  std::printf("FFmpeg median: %.6fs %.1fx realtime\n", ffmpeg_median,
              audio_seconds / ffmpeg_median);
  if (!ffmpeg_only)
    std::printf("speed ratio: FFmpeg %.3fx %s than MCU-configured FDK\n",
                fdk_median > ffmpeg_median ? fdk_median / ffmpeg_median
                                           : ffmpeg_median / fdk_median,
                fdk_median > ffmpeg_median ? "faster" : "slower");
  std::printf("guard=%llu\n", static_cast<unsigned long long>(output_guard));
  return 0;
}
