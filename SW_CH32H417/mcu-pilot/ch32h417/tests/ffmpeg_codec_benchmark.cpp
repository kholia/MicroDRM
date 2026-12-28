// Decode timing excludes fixture I/O, PCM hashing and codec initialization.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/mem.h"
}

int main(int argc, char** argv) {
    if (argc < 3 || argc > 4) return 2;
    const int repeats = argc == 4 ? std::atoi(argv[3]) : 21;
    if (repeats < 1 || repeats > 10000) return 2;
    FILE* input = std::fopen(argv[1], "rb");
    FILE* sizes = std::fopen(argv[2], "r");
    if (!input || !sizes) return 2;
    std::vector<uint8_t> config(9);
    if (std::fread(config.data(), 1, config.size(), input) != config.size()) return 2;
    std::vector<std::vector<uint8_t>> aus;
    size_t bytes;
    while (std::fscanf(sizes, "%zu", &bytes) == 1) {
        if (!bytes || bytes > 4096) return 2;
        aus.emplace_back(bytes + AV_INPUT_BUFFER_PADDING_SIZE, 0);
        if (std::fread(aus.back().data(), 1, bytes, input) != bytes) return 2;
    }
    if (aus.empty() || !std::feof(sizes) || std::fgetc(input) != EOF) return 2;
    std::fclose(input); std::fclose(sizes);
    av_log_set_level(AV_LOG_ERROR);
    std::vector<double> runs, au_times;
    uint64_t expected_hash = 0;
    size_t expected_samples = 0;
    FILE* dump = nullptr;
    if (const char* path = std::getenv("CODEC_PCM_DUMP")) {
        dump = std::fopen(path, "wb");
        if (!dump) return 2;
    }
    for (int run = -1; run < repeats; ++run) { // one unmeasured warmup
        auto* context = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_AAC));
        auto* frame = av_frame_alloc();
        auto* packet = av_packet_alloc();
        if (!context || !frame || !packet) return 2;
        context->thread_count = 1;
        context->extradata = static_cast<uint8_t*>(av_mallocz(config.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!context->extradata) return 2;
        std::memcpy(context->extradata, config.data(), config.size());
        context->extradata_size = int(config.size());
        if (avcodec_open2(context, context->codec, nullptr) < 0) return 1;
        uint64_t hash = UINT64_C(1469598103934665603);
        size_t samples = 0;
        double total = 0;
        for (auto& au : aus) {
            packet->data = au.data();
            packet->size = int(au.size() - AV_INPUT_BUFFER_PADDING_SIZE);
            const auto start = std::chrono::steady_clock::now();
            int result = avcodec_send_packet(context, packet);
            if (result >= 0) result = avcodec_receive_frame(context, frame);
            const double ns = std::chrono::duration<double, std::nano>(
                std::chrono::steady_clock::now() - start).count();
            if (result < 0 || frame->format != AV_SAMPLE_FMT_FLTP ||
                frame->ch_layout.nb_channels != 1 || frame->nb_samples != 4096 ||
                frame->sample_rate != 32000) return 1;
            total += ns;
            if (run >= 0) au_times.push_back(ns);
            const auto* pcm = reinterpret_cast<const float*>(frame->extended_data[0]);
            if (run == -1 && dump && std::fwrite(pcm, sizeof(float), frame->nb_samples, dump) !=
                                      size_t(frame->nb_samples)) return 2;
            for (int i = 0; i < frame->nb_samples; ++i) {
                if (!std::isfinite(pcm[i])) return 1;
                uint32_t bits;
                std::memcpy(&bits, pcm + i, 4);
                for (unsigned b = 0; b < 4; ++b)
                    hash = (hash ^ uint8_t(bits >> (8 * b))) * UINT64_C(1099511628211);
            }
            samples += frame->nb_samples;
            av_frame_unref(frame);
        }
        packet->data = nullptr; packet->size = 0;
        av_packet_free(&packet); av_frame_free(&frame); avcodec_free_context(&context);
        if (run == -1) { expected_hash = hash; expected_samples = samples; }
        else {
            if (hash != expected_hash || samples != expected_samples) return 1;
            runs.push_back(total);
        }
    }
    std::sort(runs.begin(), runs.end()); std::sort(au_times.begin(), au_times.end());
    if (dump) std::fclose(dump);
    std::printf("{\"repeats\":%d,\"aus_per_run\":%zu,\"samples_per_run\":%zu,"
        "\"float_pcm_hash\":\"%016llx\",\"decode_median_ms\":%.6f,"
        "\"au_median_us\":%.6f,\"au_p95_us\":%.6f,\"au_max_us\":%.6f}\n",
        repeats, aus.size(), expected_samples, (unsigned long long)expected_hash,
        runs[runs.size()/2] / 1e6, au_times[au_times.size()/2] / 1e3,
        au_times[(au_times.size()-1)*95/100] / 1e3, au_times.back()/1e3);
}
