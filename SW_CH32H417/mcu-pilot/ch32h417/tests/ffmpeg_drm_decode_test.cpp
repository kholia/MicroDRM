// Exercise the actual MCU mono codec profile with the recorded Pune AUs.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
#include "libavutil/mem.h"
}

int main(int argc, char **argv) {
  if (argc != 3) return 2;
  FILE *raw = std::fopen(argv[1], "rb");
  FILE *sizes = std::fopen(argv[2], "r");
  if (!raw || !sizes) return 2;
  const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
  AVCodecContext *context = codec ? avcodec_alloc_context3(codec) : nullptr;
  AVFrame *frame = av_frame_alloc();
  AVPacket *packet = av_packet_alloc();
  if (!context || !frame || !packet) return 2;
  context->sample_rate = 32000;
  av_channel_layout_default(&context->ch_layout, 1);
  context->thread_count = 1;
  context->extradata = static_cast<uint8_t *>(av_mallocz(9 + AV_INPUT_BUFFER_PADDING_SIZE));
  if (!context->extradata || std::fread(context->extradata, 1, 9, raw) != 9) return 2;
  context->extradata_size = 9;
  int status = avcodec_open2(context, codec, nullptr);
  if (status < 0) {
    char error[128];
    av_strerror(status, error, sizeof(error));
    std::fprintf(stderr, "DRM codec open failed: %s (%d)\n", error, status);
    return 1;
  }
  size_t bytes, access_units = 0, frames = 0, samples = 0;
  double peak = 0;
  uint64_t hash = UINT64_C(1469598103934665603);
  while (std::fscanf(sizes, "%zu", &bytes) == 1) {
    if (bytes == 0 || bytes > 4096 || av_new_packet(packet, int(bytes)) < 0) return 2;
    if (std::fread(packet->data, 1, bytes, raw) != bytes) return 2;
    status = avcodec_send_packet(context, packet);
    av_packet_unref(packet);
    if (status < 0) return 1;
    ++access_units;
    while ((status = avcodec_receive_frame(context, frame)) == 0) {
      if (frame->format != AV_SAMPLE_FMT_FLTP || frame->sample_rate != 32000 ||
          frame->ch_layout.nb_channels != 1 || frame->nb_samples != 4096)
        return 1;
      const float *pcm = reinterpret_cast<const float *>(frame->extended_data[0]);
      for (int i = 0; i < frame->nb_samples; ++i) {
        if (!std::isfinite(pcm[i])) return 1;
        peak = std::fmax(peak, std::fabs(pcm[i]));
        uint32_t bits;
        std::memcpy(&bits, &pcm[i], sizeof(bits));
        for (unsigned byte = 0; byte < 4; ++byte) {
          hash = (hash ^ uint8_t(bits >> (8 * byte))) * UINT64_C(1099511628211);
        }
      }
      ++frames;
      samples += frame->nb_samples;
      av_frame_unref(frame);
    }
    if (status != AVERROR(EAGAIN)) return 1;
  }
  const bool complete = std::feof(sizes) && std::fgetc(raw) == EOF;
  std::fclose(sizes);
  std::fclose(raw);
  av_packet_free(&packet);
  av_frame_free(&frame);
  avcodec_free_context(&context);
  std::printf("MCU DRM decode: AUs=%zu frames=%zu samples=%zu peak=%.6f hash=%016llx\n",
              access_units, frames, samples, peak, (unsigned long long)hash);
  return complete && access_units == 49 && frames == 49 && samples == 200704 &&
                 peak > 0.001 && peak < 1.0 ? 0 : 1;
}
