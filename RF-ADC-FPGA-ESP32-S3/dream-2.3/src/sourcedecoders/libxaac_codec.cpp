/******************************************************************************\
 * libxaac xHE-AAC adapter for Dream.
 *
 * Copyright (c) 2026
 * Distributed under Dream's GNU GPL v2-or-later license.
\******************************************************************************/

#include "libxaac_codec.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iomanip>
#include <sstream>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif

using namespace std;

namespace {

#ifndef DREAM_XHE_STATIC_ARENA_BYTES
#define DREAM_XHE_STATIC_ARENA_BYTES 0
#endif

#if defined(ESP_PLATFORM) && DREAM_XHE_STATIC_ARENA_BYTES > 0
/* Only persistent and scratch blocks live here. Input and output stay in
   internal SRAM because libxaac touches them in its hottest loops. Keeping
   the arena in external BSS makes its address and lifetime deterministic and
   removes a multi-megabyte contiguous-heap requirement from every retune. */
EXT_RAM_BSS_ATTR alignas(64) static uint8_t
    xheArenaStorage[DREAM_XHE_STATIC_ARENA_BYTES];

struct XheStaticArena {
    uint8_t* base;
    size_t capacity;
    size_t used;
    size_t highWater;
    uint32_t allocations;
};

XheStaticArena xheArena = {
    xheArenaStorage, sizeof(xheArenaStorage), 0, 0, 0
};

bool isArenaAddress(const void* memory)
{
    const uintptr_t address = reinterpret_cast<uintptr_t>(memory);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(xheArena.base);
    return address >= begin && address < begin + xheArena.capacity;
}

void resetArena()
{
    xheArena.used = 0;
    xheArena.allocations = 0;
}
#endif

void* alignedAllocate(size_t bytes, size_t alignment, uint32_t memoryType,
                      void* opaque)
{
#ifdef ESP_PLATFORM
#if DREAM_XHE_STATIC_ARENA_BYTES > 0
    XheStaticArena* arena = static_cast<XheStaticArena*>(opaque);
    if (arena != nullptr &&
        (memoryType == XHE_MEM_PERSISTENT || memoryType == XHE_MEM_SCRATCH)) {
        if (alignment < sizeof(void*))
            alignment = sizeof(void*);
        const uintptr_t cursor = reinterpret_cast<uintptr_t>(arena->base) +
                                 arena->used;
        const uintptr_t aligned = (cursor + alignment - 1) & ~(alignment - 1);
        const size_t offset = size_t(aligned -
                                     reinterpret_cast<uintptr_t>(arena->base));
        if (offset > arena->capacity || bytes > arena->capacity - offset)
            return nullptr;
        arena->used = offset + bytes;
        arena->highWater = std::max(arena->highWater, arena->used);
        ++arena->allocations;
        return reinterpret_cast<void*>(aligned);
    }
#else
    (void)opaque;
#endif
    uint32_t caps = MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM;
    if (memoryType == XHE_MEM_INPUT || memoryType == XHE_MEM_OUTPUT)
        caps = MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL;
    void* memory = heap_caps_aligned_alloc(alignment, bytes, caps);
    if (memory == nullptr && (caps & MALLOC_CAP_INTERNAL) != 0)
        memory = heap_caps_aligned_alloc(alignment, bytes,
                                         MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    return memory;
#else
    (void)memoryType;
    void* memory = nullptr;
    if (alignment < sizeof(void*))
        alignment = sizeof(void*);
    if (posix_memalign(&memory, alignment, bytes) != 0)
        return nullptr;
    memset(memory, 0, bytes);
    return memory;
#endif
}

void alignedRelease(void* memory, void* opaque)
{
#ifdef ESP_PLATFORM
#if DREAM_XHE_STATIC_ARENA_BYTES > 0
    (void)opaque;
    if (memory != nullptr && isArenaAddress(memory))
        return;
#else
    (void)opaque;
#endif
    heap_caps_free(memory);
#else
    free(memory);
#endif
}

xhe_allocator prepareAllocator()
{
#if defined(ESP_PLATFORM) && DREAM_XHE_STATIC_ARENA_BYTES > 0
    resetArena();
    return {alignedAllocate, alignedRelease, &xheArena};
#else
    return {alignedAllocate, alignedRelease, nullptr};
#endif
}

void reportArenaUse()
{
#if defined(ESP_PLATFORM) && DREAM_XHE_STATIC_ARENA_BYTES > 0
    ESP_LOGI("dream-xhe",
             "static arena used=%u/%u high-water=%u allocations=%u; "
             "PSRAM-free=%u largest=%u",
             unsigned(xheArena.used), unsigned(xheArena.capacity),
             unsigned(xheArena.highWater), unsigned(xheArena.allocations),
             unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
#endif
}

int declaredSampleRate(CAudioParam::EAudSamRat rate)
{
    switch (rate) {
    case CAudioParam::AS_9_6KHZ: return 9600;
    case CAudioParam::AS_12KHZ: return 12000;
    case CAudioParam::AS_16KHZ: return 16000;
    case CAudioParam::AS_19_2KHZ: return 19200;
    case CAudioParam::AS_24KHZ: return 24000;
    case CAudioParam::AS_32KHZ: return 32000;
    case CAudioParam::AS_38_4KHZ: return 38400;
    case CAudioParam::AS_48KHZ: return 48000;
    }
    return 48000;
}

} // namespace

extern "C" int dream_esp32_reserve_xhe_arena(void)
{
#if defined(ESP_PLATFORM) && DREAM_XHE_STATIC_ARENA_BYTES > 0
    ESP_LOGI("dream-xhe",
             "linker-reserved static PSRAM arena=%u bytes address=%p "
             "alignment=%u",
             unsigned(xheArena.capacity), xheArena.base, 64u);
#endif
    return 0;
}

LibxaacCodec::LibxaacCodec()
    : decoder(), opened(false), configuredSampleRate(0),
      declaredSampleRateHz(0), configuredChannels(0),
      consecutiveDecodeErrors(0), drmConfig()
{
    memset(&decoder, 0, sizeof(decoder));
}

LibxaacCodec::~LibxaacCodec()
{
    DecClose();
}

string LibxaacCodec::DecGetVersion()
{
    return "Google libxaac (shared ESP32-P4 low-memory adapter)";
}

bool LibxaacCodec::CanDecode(CAudioParam::EAudCod coding)
{
    return coding == CAudioParam::AC_xHE_AAC;
}

bool LibxaacCodec::DecOpen(const CAudioParam& audioParam, int& audioSampleRate)
{
    DecClose();
    audioSampleRate = declaredSampleRate(audioParam.eAudioSamplRate);

    if (audioParam.xHE_AAC_config.empty()) {
        cerr << "libxaac: SDC type 9 contains no USAC AudioSpecificConfig" << endl;
        return false;
    }

    xhe_allocator allocator = prepareAllocator();
    xhe_memory_report memory = {};
    xhe_status status = xhe_decoder_create(&decoder, &allocator, &memory);
    if (status != XHE_OK) {
        cerr << "libxaac: allocation failed, status " << int(status);
#if defined(ESP_PLATFORM) && DREAM_XHE_STATIC_ARENA_BYTES > 0
        cerr << ", arena-used=" << xheArena.used << "/"
             << xheArena.capacity;
#endif
        cerr << endl;
        return false;
    }

    const uint32_t channels =
        audioParam.eAudioMode == CAudioParam::AM_MONO ? 1u : 2u;
    declaredSampleRateHz = uint32_t(audioSampleRate);
    configuredChannels = channels;
    drmConfig.assign(audioParam.xHE_AAC_config.begin(),
                     audioParam.xHE_AAC_config.end());
    consecutiveDecodeErrors = 0;
    status = xhe_decoder_configure_drm(
        &decoder, uint32_t(audioSampleRate), channels,
        audioParam.xHE_AAC_config.data(), audioParam.xHE_AAC_config.size());
    if (status != XHE_OK) {
        cerr << "libxaac: AudioSpecificConfig rejected, status "
             << int(status) << ", bytes "
             << audioParam.xHE_AAC_config.size() << ", DRM config=";
        for (uint8_t byte : audioParam.xHE_AAC_config)
            cerr << hex << setw(2) << setfill('0') << unsigned(byte);
        cerr << dec << setfill(' ') << ", rate=" << audioSampleRate
             << ", mode=" << int(audioParam.eAudioMode) << endl;
        DecClose();
        return false;
    }

    opened = true;
    configuredSampleRate = uint32_t(audioSampleRate);
    cerr << "libxaac: xHE-AAC opened; ASC="
         << audioParam.xHE_AAC_config.size() << " bytes, working-set="
         << memory.total_bytes << " bytes (persistent="
         << memory.persistent_bytes << ", scratch=" << memory.scratch_bytes
         << ", input=" << memory.input_bytes << ", output="
         << memory.output_bytes << "), declared-rate="
         << audioSampleRate << " Hz" << endl;
    reportArenaUse();
    return true;
}

bool LibxaacCodec::ReopenAfterFatalError()
{
    if (decoder.allocator.release != nullptr)
        xhe_decoder_destroy(&decoder);
    opened = false;
    xhe_allocator allocator = prepareAllocator();
    xhe_memory_report memory = {};
    xhe_status status = xhe_decoder_create(&decoder, &allocator, &memory);
    if (status == XHE_OK)
        status = xhe_decoder_configure_drm(
            &decoder, declaredSampleRateHz, configuredChannels,
            drmConfig.data(), drmConfig.size());
    if (status != XHE_OK) {
        if (decoder.allocator.release != nullptr)
            xhe_decoder_destroy(&decoder);
        return false;
    }
    opened = true;
    configuredSampleRate = declaredSampleRateHz;
    return true;
}

CAudioCodec::EDecError LibxaacCodec::Decode(const vector<uint8_t>& audioFrame,
                                            uint8_t,
                                            CVector<_REAL>& left,
                                            CVector<_REAL>& right)
{
    if (!opened || audioFrame.empty())
        return DECODER_ERROR_UNKNOWN;

    writeFile(audioFrame);
    const int16_t* pcm = nullptr;
    size_t pcmSamples = 0;
    uint32_t sampleRate = 0;
    uint32_t channels = 0;
    const xhe_status status = xhe_decoder_decode(
        &decoder, audioFrame.data(), audioFrame.size(), &pcm, &pcmSamples,
        &sampleRate, &channels);
    if (status != XHE_OK || pcm == nullptr || channels == 0 || channels > 2 ||
        (pcmSamples % channels) != 0) {
        const uint32_t apiError = uint32_t(xhe_decoder_last_error(&decoder));
        ++consecutiveDecodeErrors;
        const bool reset = status == XHE_API_ERROR && ReopenAfterFatalError();
        if (consecutiveDecodeErrors <= 3 ||
            (consecutiveDecodeErrors & (consecutiveDecodeErrors - 1)) == 0) {
            cerr << "libxaac: access unit decode failed, status " << int(status)
                 << ", api=0x" << hex << setw(8) << setfill('0') << apiError
                 << dec << setfill(' ') << ", bytes " << audioFrame.size()
                 << ", decoder-reset=" << (reset ? "yes" : "no")
                 << ", consecutive=" << consecutiveDecodeErrors << endl;
        }
        return DECODER_ERROR_CORRUPTED;
    }

    if (consecutiveDecodeErrors != 0) {
        cerr << "libxaac: recovered after " << consecutiveDecodeErrors
             << " failed access unit(s)" << endl;
        consecutiveDecodeErrors = 0;
    }

    configuredSampleRate = sampleRate;
    const int frames = int(pcmSamples / channels);
    static const bool xheTiming = std::getenv("DREAM_XHE_TIMING") != nullptr;
    static uint64_t decodedFrames = 0;
    static std::chrono::steady_clock::time_point timingStart;
    static bool timingStarted = false;
    if (xheTiming) {
        const std::chrono::steady_clock::time_point now =
            std::chrono::steady_clock::now();
        if (!timingStarted) {
            timingStart = now;
            timingStarted = true;
        }
        decodedFrames += uint64_t(frames);
        const double elapsedMs =
            std::chrono::duration<double, std::milli>(now - timingStart).count();
        const double audioMs = sampleRate > 0
            ? 1000.0 * double(decodedFrames) / double(sampleRate)
            : 0.0;
        cerr << "xHE timing: au=" << audioFrame.size()
             << " bytes pcm=" << frames << " frames rate=" << sampleRate
             << " Hz decoded=" << audioMs << " ms elapsed=" << elapsedMs
             << " ms" << endl;
    }
    left.Init(frames, 0.0);
    right.Init(frames, 0.0);
    if (channels == 1) {
        for (int i = 0; i < frames; ++i)
            left[i] = right[i] = _REAL(pcm[i]);
    } else {
        for (int i = 0; i < frames; ++i) {
            left[i] = _REAL(pcm[2 * i]);
            right[i] = _REAL(pcm[2 * i + 1]);
        }
    }
    return DECODER_ERROR_OK;
}

void LibxaacCodec::DecClose()
{
    if (decoder.allocator.release != nullptr)
        xhe_decoder_destroy(&decoder);
    opened = false;
    configuredSampleRate = 0;
    declaredSampleRateHz = 0;
    configuredChannels = 0;
    consecutiveDecodeErrors = 0;
    drmConfig.clear();
}

void LibxaacCodec::DecUpdate(CAudioParam&)
{
}

string LibxaacCodec::EncGetVersion() { return "not available"; }
bool LibxaacCodec::CanEncode(CAudioParam::EAudCod) { return false; }
bool LibxaacCodec::EncOpen(const CAudioParam&, unsigned long&, unsigned long&) { return false; }
int LibxaacCodec::Encode(CVector<_SAMPLE>&, unsigned long, CVector<uint8_t>&, unsigned long) { return 0; }
void LibxaacCodec::EncClose() {}
void LibxaacCodec::EncSetBitrate(int) {}
void LibxaacCodec::EncUpdate(CAudioParam&) {}

string LibxaacCodec::fileName(const CParameter&) const
{
    return "dream-libxaac.usac";
}
