/******************************************************************************\
 * FFmpeg xHE-AAC adapter for Dream host qualification.
\******************************************************************************/

#include "ffmpeg_aac_codec.h"
#include "../util/CRC.h"

extern "C" {
#include <libavcodec/avcodec.h>
#ifdef DREAM_FFMPEG_CH32H417
#include <libavcodec/codec_desc.h>
#endif
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>
#if (defined(DREAM_CH32_V3F_DDC_MEMORY) && !defined(DREAM_CH32_NATIVE_PROFILE)) || defined(DREAM_FFMPEG_TEST_RF_SPILL)
#define DREAM_FFMPEG_RF_SPILL 1
#endif
#ifdef DREAM_CH32_NATIVE_PROFILE
#include <cstdio>
#include <cstdlib>
#endif
#ifndef DREAM_FFMPEG_MCU
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#endif

using namespace std;

#if defined(DREAM_CH32H417) && !defined(DREAM_CH32_NATIVE_PROFILE)
extern "C" void dream_ch32_fixture_ffmpeg_au_probe(
    uint32_t, const uint8_t *, uint32_t, const int16_t *, uint32_t,
    uint32_t, int, int, uint32_t, uint32_t) __attribute__((weak));
#endif
#ifdef DREAM_CH32_NATIVE_PROFILE
/* Optional packet fault injection supplied by the host IQ qualification
   harness. Firmware has no packet mutation path. */
extern "C" void dream_ch32_fixture_ffmpeg_packet_mutate(
    uint32_t, uint8_t *, uint32_t) __attribute__((weak));
#endif

#ifdef DREAM_FFMPEG_MCU
#ifdef DREAM_FFMPEG_CH32H417
#include "dream_ch32_ffmpeg_storage.h"
#endif
extern "C" uint8_t __ffmpeg_bss_start[];
extern "C" uint8_t __ffmpeg_bss_end[];
#ifndef DREAM_CH32_NATIVE_PROFILE
extern "C" uint8_t __ffmpeg_itcm_tables_start[];
extern "C" uint8_t __ffmpeg_itcm_tables_end[];
#endif
extern "C" void* ffmpeg_stm32_mono_frame_buffer(void* channelElement);
#ifdef DREAM_FFMPEG_CH32H417
extern "C" {
int32_t dream_ch32_ffmpeg_decode_debug[18] = {};
}
#ifndef DREAM_CH32_NATIVE_PROFILE
/* Preserve the codec call site when libc's shared av_malloc implementation
   would otherwise hide it in the bounded-heap failure diagnostics. */
extern "C" {
uintptr_t dream_ch32_ffmpeg_alloc_failure[4] = {};
void *__real_av_malloc(size_t bytes);
void *__real_av_mallocz(size_t bytes);
void *dream_ch32_special_malloc(size_t bytes);
int dream_ch32_special_required(size_t bytes);
}
static void recordFfmpegAllocationFailure(void *result, size_t bytes,
                                          uintptr_t caller)
{
    if (result != nullptr) return;
    if (dream_ch32_ffmpeg_alloc_failure[0] == 0) {
        dream_ch32_ffmpeg_alloc_failure[0] = caller;
        dream_ch32_ffmpeg_alloc_failure[1] = bytes;
    }
    dream_ch32_ffmpeg_alloc_failure[2] = caller;
    dream_ch32_ffmpeg_alloc_failure[3] = bytes;
}
extern "C" void *__wrap_av_malloc(size_t bytes)
{
    void *result = dream_ch32_special_required(bytes)
        ? dream_ch32_special_malloc(bytes) : __real_av_malloc(bytes);
    recordFfmpegAllocationFailure(result, bytes,
        reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return result;
}
extern "C" void *__wrap_av_mallocz(size_t bytes)
{
    void *result;
    if (dream_ch32_special_required(bytes)) {
        result = dream_ch32_special_malloc(bytes);
        if (result) memset(result, 0, bytes);
    } else {
        result = __real_av_mallocz(bytes);
    }
    recordFfmpegAllocationFailure(result, bytes,
        reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    return result;
}
#endif
/* This image links only the AAC decoder. A generic descriptor lookup pulls
   FFmpeg's entire codec registry (about 15 KiB) into flash. Keep the AAC
   properties used by avcodec_open2/decode, without retaining other codecs. */
extern "C" const AVCodecDescriptor *__wrap_avcodec_descriptor_get(AVCodecID id) {
  static const AVCodecDescriptor aac = {
      AV_CODEC_ID_AAC, AVMEDIA_TYPE_AUDIO, "aac", nullptr,
      AV_CODEC_PROP_LOSSY, nullptr, nullptr};
  return id == AV_CODEC_ID_AAC ? &aac : nullptr;
}
/* This MCU profile rejects AAC Parametric Stereo in aacsbr_template.c.
   Its generic startup still initializes a 22 KiB PS VLC table that no mono
   DRM packet can use. Suppress only that dead initialization; the bitstream
   rejection path remains intact. */
extern "C" void __wrap_ff_ps_init_common(void) {}
#endif

#if defined(DREAM_FFMPEG_CH32H417) && !defined(DREAM_CH32_NATIVE_PROFILE)
extern "C" uint8_t __fdk_bulk_start[], __fdk_bulk_end[];
#endif

namespace {
#ifdef DREAM_CH32_NATIVE_PROFILE
#define DREAM_FFMPEG_SECTION(name) alignas(32)
#else
#define DREAM_FFMPEG_SECTION(name) __attribute__((section(name), aligned(32)))
#endif
/* ff_aac_sbr_ctx_alloc_init() requests this generated SBR state exactly. */
constexpr size_t kFfmpegSbrArenaBytes =
#ifdef DREAM_CH32_NATIVE_PROFILE
    256U * 1024U;
#elif defined(DREAM_FFMPEG_CH32H417)
    DREAM_CH32_FFMPEG_SBR_BYTES;
#else
    168336U;
#endif
#if defined(DREAM_FFMPEG_CH32H417) && !defined(DREAM_CH32_NATIVE_PROFILE)
/* The acquisition overlay (190 KiB normally, 168336 B in V3F split mode)
   is idle after lock. The SBR object has
   the opposite lifetime, so both can occupy that one physical DTCM bank. */
uint8_t* const ffmpegSbrArena = __fdk_bulk_start;
#else
DREAM_FFMPEG_SECTION(".ffmpeg_sbr")
uint8_t ffmpegSbrArena[kFfmpegSbrArenaBytes];
#endif
bool ffmpegSbrClaimed;

/* FFmpeg's AAC private context is one lifetime allocation. It
   does not belong in the fragmented general receiver heap and has no reason
   to consume allocator headers or search bandwidth.  The linker places this
   single-owner object in DTCM normally, or upper V3F RAM_CODE in split mode. */
constexpr size_t kFfmpegCodecContextArenaBytes =
#ifdef DREAM_FFMPEG_CH32H417
    DREAM_CH32_FFMPEG_CONTEXT_BYTES;
#else
    33280U;
#endif
#ifdef DREAM_CH32_V3F_DDC_MEMORY
DREAM_FFMPEG_SECTION(".ffmpeg_codec_context_v3_spare")
#else
DREAM_FFMPEG_SECTION(".ffmpeg_codec_context")
#endif
uint8_t ffmpegCodecContextArena[kFfmpegCodecContextArenaBytes];
bool ffmpegCodecContextClaimed;

/* The extended mono channel is separate from the large SBR working state.
   Its dedicated bank avoids another fragmented-heap allocation. */
constexpr size_t kFfmpegSbrContextArenaBytes =
#ifdef DREAM_FFMPEG_CH32H417
    DREAM_CH32_FFMPEG_CHANNEL_BYTES;
#else
    60320U;
#endif
#ifdef DREAM_CH32_V3F_DDC_MEMORY
DREAM_FFMPEG_SECTION(".ffmpeg_sbr_context_dtcm")
#else
DREAM_FFMPEG_SECTION(".ffmpeg_sbr_context")
#endif
uint8_t ffmpegSbrContextArena[kFfmpegSbrContextArenaBytes];
bool ffmpegSbrContextClaimed;
bool ffmpegFrameBufferClaimed;

/* FFmpeg's audio buffer pool normally reuses one 4096-float mono frame.  A
   corrupt/recovery path can retain that frame internally while requesting the
   next.  Keep a second deterministic frame in the upper half of the PCM/IQ
   bank instead of falling back to a fragmented 16 KiB heap allocation. */
constexpr size_t kFfmpegFrameBufferBytes = 4096U * sizeof(float);
DREAM_FFMPEG_SECTION(".cpu_buffers")
uint8_t ffmpegFrameBufferSpare[kFfmpegFrameBufferBytes];
#ifndef DREAM_FFMPEG_RF_SPILL
bool ffmpegFrameBufferSpareClaimed;
#endif

#if (defined(DREAM_CH32_V3F_DDC_MEMORY) && !defined(DREAM_CH32_NATIVE_PROFILE)) || defined(DREAM_FFMPEG_TEST_STATIC_PLANS)
#define DREAM_FFMPEG_STATIC_PLANS 1
/* One independent 4 KiB allocation in the packed V3F carve. This covers a
   codec plan/twiddle/scratch allocation without borrowing PCM or IQ storage. */
DREAM_FFMPEG_SECTION(".ffmpeg_codec_plan")
uint8_t ffmpegCodecPlan[4096];
bool ffmpegCodecPlanClaimed;
/* The split DTCM bank has a 1536-byte tail after its PCM buffer. Small FFT
   maps/scratch allocations can use it without reducing the receiver heap. */
DREAM_FFMPEG_SECTION(".ffmpeg_codec_plan_dtcm")
uint8_t ffmpegSmallPlan[3][512];
unsigned ffmpegSmallPlanClaims;
#endif

/* Keep converted PCM separate from ChannelElement::ret_buf.  libavcodec owns
   that float synthesis buffer and may retain references to it as part of its
   USAC/SBR history.  FDK likewise decodes into a distinct caller-owned PCM
   workspace.  This occupies the former 8 KiB PCM queue tail, so the firmware
   gains no SRAM and cannot accidentally depend on overlapping float/S16
   object lifetimes. */
constexpr size_t kFfmpegPcmSamples = 4096U;
DREAM_FFMPEG_SECTION(".ffmpeg_pcm_queue_dtcm_tail")
int16_t ffmpegPcmOutput[kFfmpegPcmSamples];

/* FDK keeps the limiter as decoder-owned persistent state, but embedding its
   15 ms lookahead in FfmpegAacCodec turns the codec-list allocation into a
   5,872-byte general-heap request.  The receiver heap is intentionally tight
   and fragmented by the time that list is built.  There is exactly one MCU
   FFmpeg decoder, so retain identical lifetime/state semantics in the unused
   final 16 KiB of D2 SRAM instead of weakening or removing the limiter. */
DREAM_FFMPEG_SECTION(".ffmpeg_pcm_limiter")
FdkPcmLimiterFloat<1> ffmpegPcmLimiter;
}

extern "C" void* dream_ch32_special_malloc(size_t bytes)
{
#ifdef DREAM_FFMPEG_STATIC_PLANS
    if (bytes == sizeof(ffmpegCodecPlan) && !ffmpegCodecPlanClaimed) {
        ffmpegCodecPlanClaimed = true;
        return ffmpegCodecPlan;
    }
    if (bytes == sizeof(ffmpegSmallPlan[0])) {
        for (unsigned i = 0; i < 3; ++i) {
            if (!(ffmpegSmallPlanClaims & (1U << i))) {
                ffmpegSmallPlanClaims |= 1U << i;
                return ffmpegSmallPlan[i];
            }
        }
    }
#endif
    if (bytes == sizeof(ffmpegCodecContextArena) &&
        !ffmpegCodecContextClaimed) {
        ffmpegCodecContextClaimed = true;
        return ffmpegCodecContextArena;
    }
    if (bytes == sizeof(ffmpegSbrContextArena) &&
        !ffmpegSbrContextClaimed) {
        ffmpegSbrContextClaimed = true;
        return ffmpegSbrContextArena;
    }
    /* avcodec's planar mono output is exactly 4096 floats.  ChannelElement
       already contains that synthesis return buffer, so lending it to the
       AVFrame eliminates a redundant 16 KiB allocation and copy. */
    if (bytes == kFfmpegFrameBufferBytes && ffmpegSbrContextClaimed) {
        if (!ffmpegFrameBufferClaimed) {
            uint8_t* storage = static_cast<uint8_t*>(
                ffmpeg_stm32_mono_frame_buffer(ffmpegSbrContextArena));
            if (storage >= ffmpegSbrContextArena &&
                storage + bytes <= ffmpegSbrContextArena +
                                   sizeof(ffmpegSbrContextArena)) {
                ffmpegFrameBufferClaimed = true;
                return storage;
            }
        }
#ifndef DREAM_FFMPEG_RF_SPILL
        if (!ffmpegFrameBufferSpareClaimed) {
            ffmpegFrameBufferSpareClaimed = true;
            return ffmpegFrameBufferSpare;
        }
#endif
    }
    return nullptr;
}

/* In the split image the second 16 KiB plane is exclusively the RF queue's
   spill bank. The normal mono AVFrame still uses ChannelElement::ret_buf.
   Refuse an extra codec plane rather than lending active IQ storage or
   exhausting the receiver heap; the adapter conceals that failed AU. */
extern "C" int dream_ch32_special_required(size_t bytes)
{
#ifdef DREAM_FFMPEG_RF_SPILL
    return bytes == kFfmpegFrameBufferBytes;
#else
    (void)bytes;
    return 0;
#endif
}
#ifdef DREAM_FFMPEG_RF_SPILL
extern "C" uint32_t* dream_ch32_ffmpeg_rf_iq_spill(void)
{
    return reinterpret_cast<uint32_t*>(ffmpegFrameBufferSpare);
}
#endif

extern "C" size_t dream_ch32_special_size(const void* pointer)
{
#ifdef DREAM_FFMPEG_STATIC_PLANS
    if (pointer == ffmpegCodecPlan && ffmpegCodecPlanClaimed)
        return sizeof(ffmpegCodecPlan);
    for (unsigned i = 0; i < 3; ++i)
        if (pointer == ffmpegSmallPlan[i] && (ffmpegSmallPlanClaims & (1U << i)))
            return sizeof(ffmpegSmallPlan[i]);
#endif
    if (pointer == ffmpegCodecContextArena && ffmpegCodecContextClaimed)
        return sizeof(ffmpegCodecContextArena);
    if (pointer == ffmpegSbrContextArena && ffmpegSbrContextClaimed)
        return sizeof(ffmpegSbrContextArena);
#ifndef DREAM_FFMPEG_RF_SPILL
    if (pointer == ffmpegFrameBufferSpare && ffmpegFrameBufferSpareClaimed)
        return sizeof(ffmpegFrameBufferSpare);
#endif
    if (ffmpegFrameBufferClaimed && pointer ==
        ffmpeg_stm32_mono_frame_buffer(ffmpegSbrContextArena))
        return kFfmpegFrameBufferBytes;
    return 0;
}

extern "C" int dream_ch32_special_free(void* pointer)
{
#ifdef DREAM_FFMPEG_STATIC_PLANS
    if (pointer == ffmpegCodecPlan) {
        ffmpegCodecPlanClaimed = false;
        return 1;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (pointer == ffmpegSmallPlan[i]) {
            ffmpegSmallPlanClaims &= ~(1U << i);
            return 1;
        }
    }
#endif
    /* ff_codec_close releases the channel before its AVFrame pool. The
       borrowed plane remains static storage even after the channel's claim
       is released; it must never reach the general allocator. */
    if (pointer == ffmpeg_stm32_mono_frame_buffer(ffmpegSbrContextArena)) {
        ffmpegFrameBufferClaimed = false;
        return 1;
    }
#ifndef DREAM_FFMPEG_RF_SPILL
    if (pointer == ffmpegFrameBufferSpare) {
        ffmpegFrameBufferSpareClaimed = false;
        return 1;
    }
#endif
    if (pointer != ffmpegCodecContextArena)
    {
        if (pointer != ffmpegSbrContextArena)
            return 0;
        ffmpegSbrContextClaimed = false;
        return 1;
    }
    ffmpegCodecContextClaimed = false;
    return 1;
}

extern "C" void* ffmpeg_stm32_sbr_alloc(size_t bytes)
{
#if defined(DREAM_FFMPEG_CH32H417) && !defined(DREAM_CH32_NATIVE_PROFILE)
    if (size_t(__fdk_bulk_end - __fdk_bulk_start) < kFfmpegSbrArenaBytes)
        return nullptr;
#endif
    if (ffmpegSbrClaimed || bytes > kFfmpegSbrArenaBytes)
        return nullptr;
    memset(ffmpegSbrArena, 0, bytes);
    ffmpegSbrClaimed = true;
    return ffmpegSbrArena;
}

extern "C" void ffmpeg_stm32_sbr_free(void* pointer)
{
    if (pointer == ffmpegSbrArena)
        ffmpegSbrClaimed = false;
}
#ifdef DREAM_FFMPEG_CH32H417
extern "C" int dream_ch32_ffmpeg_sbr_claimed(void)
{
    return ffmpegSbrClaimed;
}
#endif
#endif

namespace {

#ifdef DREAM_FFMPEG_MCU
void prepareFfmpegStaticStorage()
{
    /* Generated tables live in dedicated NOLOAD sections. Clear them once
       before their first FFmpeg entry point; unlike SBR working state they
       remain live across receiver acquisition and codec reconfiguration. */
    static bool prepared;
    if (!prepared) {
#ifndef DREAM_CH32_NATIVE_PROFILE
        memset(__ffmpeg_itcm_tables_start, 0,
               size_t(__ffmpeg_itcm_tables_end - __ffmpeg_itcm_tables_start));
        memset(__ffmpeg_bss_start, 0,
               size_t(__ffmpeg_bss_end - __ffmpeg_bss_start));
#endif
        prepared = true;
    }
}
#endif

struct BitReader {
    const uint8_t* data;
    size_t bits;
    size_t position;
};

struct BitWriter {
    uint8_t* data;
    size_t bits;
    size_t capacityBits;
};

bool readBits(BitReader& reader, unsigned count, uint32_t& value)
{
    if (count > 32 || reader.position + count > reader.bits)
        return false;
    value = 0;
    for (unsigned i = 0; i < count; ++i) {
        const size_t bit = reader.position++;
        value = (value << 1) |
            ((reader.data[bit >> 3] >> (7 - (bit & 7))) & 1U);
    }
    return true;
}

bool writeBits(BitWriter& writer, uint32_t value, unsigned count)
{
    if (count > 32 || writer.bits + count > writer.capacityBits)
        return false;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned shift = count - i - 1;
        const size_t bit = writer.bits++;
        if ((value >> shift) & 1U)
            writer.data[bit >> 3] |= uint8_t(1U << (7 - (bit & 7)));
    }
    return true;
}

bool copyBits(BitWriter& writer, const BitReader& source,
              size_t start, size_t end)
{
    if (start > end || end > source.bits)
        return false;
    for (size_t bit = start; bit < end; ++bit) {
        const uint32_t value =
            (source.data[bit >> 3] >> (7 - (bit & 7))) & 1U;
        if (!writeBits(writer, value, 1))
            return false;
    }
    return true;
}

bool readEscape(BitReader& reader, unsigned firstBits, unsigned secondBits,
                unsigned thirdBits, uint32_t& value)
{
    uint32_t first = 0;
    if (!readBits(reader, firstBits, first))
        return false;
    value = first;
    const uint32_t firstMax = (1U << firstBits) - 1U;
    if (first != firstMax)
        return true;
    uint32_t second = 0;
    if (!readBits(reader, secondBits, second))
        return false;
    value += second;
    if (thirdBits != 0 && second == ((1U << secondBits) - 1U)) {
        uint32_t third = 0;
        if (!readBits(reader, thirdBits, third))
            return false;
        value += third;
    }
    return true;
}

bool writeEscape(BitWriter& writer, uint32_t value, unsigned firstBits,
                 unsigned secondBits, unsigned thirdBits)
{
    const uint32_t firstMax = (1U << firstBits) - 1U;
    if (value < firstMax)
        return writeBits(writer, value, firstBits);
    if (!writeBits(writer, firstMax, firstBits))
        return false;
    value -= firstMax;
    const uint32_t secondMax = (1U << secondBits) - 1U;
    if (value < secondMax)
        return writeBits(writer, value, secondBits);
    if (thirdBits == 0 || !writeBits(writer, secondMax, secondBits))
        return false;
    value -= secondMax;
    return value < (1U << thirdBits) && writeBits(writer, value, thirdBits);
}

bool skipSbrConfig(BitReader& reader)
{
    uint32_t extra1 = 0, extra2 = 0, ignored = 0;
    return readBits(reader, 3, ignored) && readBits(reader, 4, ignored) &&
           readBits(reader, 4, ignored) && readBits(reader, 1, extra1) &&
           readBits(reader, 1, extra2) &&
           (!extra1 || readBits(reader, 5, ignored)) &&
           (!extra2 || readBits(reader, 6, ignored));
}

int samplingIndex(uint32_t sampleRate, const uint32_t* table, size_t entries)
{
    for (size_t i = 0; i < entries; ++i)
        if (table[i] == sampleRate)
            return int(i);
    return -1;
}

constexpr size_t kDrmAuCrcBytes = 2;

bool validDrmAccessUnit(const uint8_t* data, size_t size)
{
    if (size <= kDrmAuCrcBytes)
        return false;

    CCRC crc;
    crc.Reset(16);
    const size_t payloadSize = size - kDrmAuCrcBytes;
    for (size_t i = 0; i < payloadSize; ++i)
        crc.AddByte(data[i]);
    return crc.CheckCRC((uint32_t(data[payloadSize]) << 8) | data[payloadSize + 1]);
}

bool unusableAudioFrame(const AVFrame& frame)
{
    // FFmpeg can conceal the SBR high band while preserving the decoded core.
    return (frame.flags & AV_FRAME_FLAG_CORRUPT) != 0 ||
           (frame.decode_error_flags & ~FF_DECODE_ERROR_CONCEALMENT_ACTIVE) != 0;
}

/* DRM type-9 carries a compact xHE static config, not an MPEG-4
   AudioSpecificConfig. Expand it into the canonical AOT-42 UsacConfig that
   libavcodec accepts. This mirrors the low-memory libxaac adapter and retains
   DRM extension elements byte-for-byte. */
bool makeDrmAsc(uint32_t sampleRate, uint32_t channels,
                const vector<uint8_t>& config, vector<uint8_t>& asc)
{
    static const uint32_t mpegRates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000,
        22050, 16000, 12000, 11025, 8000, 7350};
    static const uint32_t usacRates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
        16000, 12000, 11025, 8000, 7350, 0, 0, 57600, 51200, 40000,
        38400, 34150, 28800, 25600, 20000, 19200, 17075, 14400,
        12800, 9600};
    if (config.empty() || (channels != 1 && channels != 2) || sampleRate == 0)
        return false;

    BitReader reader{config.data(), config.size() * 8, 0};
    uint32_t coreDrm = 0, noiseFilling = 0;
    if (!readBits(reader, 2, coreDrm) ||
        !readBits(reader, 1, noiseFilling))
        return false;
    const uint32_t coreIndex = coreDrm + 1;
    if (coreIndex > 4 || (coreIndex > 1 && !skipSbrConfig(reader)))
        return false;
#ifdef DREAM_FFMPEG_MCU
    /* The SRAM-specialized QMF stores the 16 low bands required by 4:1 eSBR.
       Reject other ratios at configuration time rather than retaining their
       otherwise unreachable 32-band analysis history. */
    if (coreIndex != 4)
        return false;
#endif

    if (channels == 2) {
        uint32_t stereoIndex = 0;
        if (coreIndex > 1 && !readBits(reader, 2, stereoIndex))
            return false;
        /* The compact DRM MPS212 config differs from ISO Mps212Config. A
           lossless translation is not yet defined here; stereoConfigIndex 0
           (ordinary CPE) is exact and covers the recorded Pune service. */
        if (stereoIndex != 0)
            return false;
    }
    const size_t primaryEnd = reader.position;

    uint32_t extElements = 0;
    if (!readEscape(reader, 2, 4, 8, extElements) || extElements > 14)
        return false;
    size_t extStart[15] = {}, extEnd[15] = {};
    for (uint32_t i = 0; i < extElements; ++i) {
        uint32_t type = 0, length = 0, hasDefaultLength = 0, ignored = 0;
        extStart[i] = reader.position;
        if (!readEscape(reader, 4, 8, 16, type) ||
            !readEscape(reader, 4, 8, 16, length) ||
            !readBits(reader, 1, hasDefaultLength) ||
            (hasDefaultLength && !readEscape(reader, 8, 16, 0, ignored)) ||
            !readBits(reader, 1, ignored) ||
            length > (reader.bits - reader.position) / 8)
            return false;
        reader.position += size_t(length) * 8;
        extEnd[i] = reader.position;
    }
    uint32_t drmConfigExtension = 0;
    if (!readBits(reader, 1, drmConfigExtension) || drmConfigExtension)
        return false;

    asc.assign(256, 0);
    BitWriter writer{asc.data(), 0, asc.size() * 8};
    const int mpegIndex = samplingIndex(sampleRate, mpegRates,
                                        sizeof(mpegRates) / sizeof(mpegRates[0]));
    const int usacIndex = samplingIndex(sampleRate, usacRates,
                                        sizeof(usacRates) / sizeof(usacRates[0]));
    if (!writeBits(writer, 31, 5) || !writeBits(writer, 10, 6) ||
        !writeBits(writer, mpegIndex >= 0 ? uint32_t(mpegIndex) : 15, 4) ||
        (mpegIndex < 0 && !writeBits(writer, sampleRate, 24)) ||
        !writeBits(writer, channels, 4) ||
        !writeBits(writer, usacIndex >= 0 ? uint32_t(usacIndex) : 31, 5) ||
        (usacIndex < 0 && !writeBits(writer, sampleRate, 24)) ||
        !writeBits(writer, coreIndex, 3) || !writeBits(writer, channels, 5) ||
        !writeEscape(writer, extElements, 4, 8, 16) ||
        !writeBits(writer, channels == 1 ? 0 : 1, 2) ||
        !writeBits(writer, 0, 1) ||
        !copyBits(writer, reader, 2, primaryEnd))
        return false;
    for (uint32_t i = 0; i < extElements; ++i) {
        if (!writeBits(writer, 3, 2) ||
            !copyBits(writer, reader, extStart[i], extEnd[i]))
            return false;
    }
    if (!writeBits(writer, 0, 1))
        return false;
    asc.resize((writer.bits + 7) / 8);
    return true;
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

#ifndef DREAM_FFMPEG_MCU
struct AccessUnitCapture {
    FILE* raw = nullptr;
    FILE* sizes = nullptr;
    bool configured = false;

    ~AccessUnitCapture()
    {
        if (raw != nullptr)
            fclose(raw);
        if (sizes != nullptr)
            fclose(sizes);
    }
};

AccessUnitCapture& accessUnitCapture()
{
    static AccessUnitCapture capture;
    return capture;
}

void configureAccessUnitCapture(const vector<uint8_t>& asc,
                                const vector<uint8_t>& drmConfig,
                                const vector<uint8_t>& fdkConfig)
{
    AccessUnitCapture& capture = accessUnitCapture();
    if (capture.configured)
        return;
    const char* prefix = getenv("DREAM_XHE_AU_DUMP_PREFIX");
    if (prefix == nullptr || *prefix == '\0')
        return;

    const string rawPath = string(prefix) + ".raw";
    const string sizesPath = string(prefix) + ".sizes";
    const string configBytesPath = string(prefix) + ".config-bytes";
    const string drmConfigPath = string(prefix) + ".drm-config";
    const string fdkConfigPath = string(prefix) + ".fdk-config";
    capture.raw = fopen(rawPath.c_str(), "wb");
    capture.sizes = fopen(sizesPath.c_str(), "w");
    FILE* configBytes = fopen(configBytesPath.c_str(), "w");
    FILE* drmConfigFile = fopen(drmConfigPath.c_str(), "wb");
    FILE* fdkConfigFile = fopen(fdkConfigPath.c_str(), "wb");
    if (capture.raw == nullptr || capture.sizes == nullptr ||
        configBytes == nullptr || drmConfigFile == nullptr ||
        fdkConfigFile == nullptr) {
        cerr << "FFmpeg: cannot open xHE access-unit capture at " << prefix
             << endl;
        if (configBytes != nullptr)
            fclose(configBytes);
        if (drmConfigFile != nullptr)
            fclose(drmConfigFile);
        if (fdkConfigFile != nullptr)
            fclose(fdkConfigFile);
        return;
    }
    fwrite(asc.data(), 1, asc.size(), capture.raw);
    fwrite(drmConfig.data(), 1, drmConfig.size(), drmConfigFile);
    fwrite(fdkConfig.data(), 1, fdkConfig.size(), fdkConfigFile);
    fprintf(configBytes, "%zu\n", asc.size());
    fclose(configBytes);
    fclose(drmConfigFile);
    fclose(fdkConfigFile);
    fflush(capture.raw);
    capture.configured = true;
    cerr << "FFmpeg: capturing canonical ASC and xHE access units at "
         << prefix << ".{raw,sizes}; config-bytes=" << asc.size() << endl;
}

void captureAccessUnit(const vector<uint8_t>& audioFrame)
{
    AccessUnitCapture& capture = accessUnitCapture();
    if (!capture.configured)
        return;
    fwrite(audioFrame.data(), 1, audioFrame.size(), capture.raw);
    fprintf(capture.sizes, "%zu\n", audioFrame.size());
    fflush(capture.raw);
    fflush(capture.sizes);
}

string errorText(int error)
{
    char text[AV_ERROR_MAX_STRING_SIZE];
    if (av_strerror(error, text, sizeof(text)) < 0)
        return "unknown FFmpeg error";
    return text;
}
#endif

#ifndef DREAM_FFMPEG_MCU
_REAL sampleAt(const AVFrame* decoded, int channel, int sample)
{
    const int format = decoded->format;
    double value = 0.0;
    if (format == AV_SAMPLE_FMT_FLTP) {
        const float* plane = reinterpret_cast<const float*>(
            decoded->extended_data[channel]);
        value = plane[sample];
    } else if (format == AV_SAMPLE_FMT_FLT) {
        const float* data = reinterpret_cast<const float*>(decoded->data[0]);
        value = data[sample * decoded->ch_layout.nb_channels + channel];
    } else if (format == AV_SAMPLE_FMT_S16P) {
        const int16_t* plane = reinterpret_cast<const int16_t*>(
            decoded->extended_data[channel]);
        return _REAL(plane[sample]);
    } else if (format == AV_SAMPLE_FMT_S16) {
        const int16_t* data = reinterpret_cast<const int16_t*>(decoded->data[0]);
        return _REAL(data[sample * decoded->ch_layout.nb_channels + channel]);
    }
    value = std::max(-1.0, std::min(value, 32767.0 / 32768.0));
    return _REAL(std::lrint(value * 32768.0));
}
bool supportedFormat(int format)
{
    return format == AV_SAMPLE_FMT_FLTP || format == AV_SAMPLE_FMT_FLT ||
           format == AV_SAMPLE_FMT_S16P || format == AV_SAMPLE_FMT_S16;
}
#endif

/* The first bit of every USAC access unit is usacIndependencyFlag.  FFmpeg's
   GetBitContext consumes it MSB first and reports it as AV_FRAME_FLAG_KEY.
   Inspecting it before decode lets us discard any silently corrupted history
   at the only boundary where USAC guarantees that doing so is safe. */
bool isIndependentUsacAccessUnit(const vector<uint8_t>& audioFrame)
{
    return !audioFrame.empty() && (audioFrame[0] & 0x80U) != 0;
}

} // namespace

#if defined(DREAM_FFMPEG_CH32H417) && !defined(DREAM_CH32_NATIVE_PROFILE)
extern "C" void ff_aacdec_common_init_once(void);
extern "C" void dream_ch32_ffmpeg_prepare_tables(void)
{
    /* These writable tables have dedicated linker storage. Generate them
       before live RF starts: their first-use initialization can exceed the
       bounded IQ queue's runway. No stream configuration is retained. */
    prepareFfmpegStaticStorage();
    ff_aacdec_common_init_once();
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    AVCodecContext* warm = codec ? avcodec_alloc_context3(codec) : nullptr;
    if (warm) {
        /* AAC's float initializer builds its process-wide windows before
           rejecting rates above 96 kHz. The deliberate rejection avoids
           allocating any stream-specific transforms or SBR working state. */
        warm->sample_rate = 192000;
        warm->thread_count = 1;
        av_channel_layout_default(&warm->ch_layout, 1);
        (void)avcodec_open2(warm, codec, nullptr);
        avcodec_free_context(&warm);
    }
}
#endif

FfmpegAacCodec::FfmpegAacCodec()
    : context(nullptr), packet(nullptr), frame(nullptr),
      decodedAccessUnits(0), decodeErrors(0),
      transportDiscontinuities(0), quarantinedAccessUnits(0)
#ifdef DREAM_FFMPEG_MCU
      , lastPcmFrames(0)
#endif
{
}

FfmpegAacCodec::~FfmpegAacCodec()
{
    DecClose();
}

string FfmpegAacCodec::DecGetVersion()
{
#ifdef DREAM_FFMPEG_MCU
#ifdef DREAM_FFMPEG_CH32H417
    return "FFmpeg xHE-AAC CH32H417 V5F";
#else
    return "FFmpeg xHE-AAC Cortex-M7";
#endif
#else
    const unsigned version = avcodec_version();
    return "FFmpeg libavcodec " + to_string(version >> 16) + "." +
           to_string((version >> 8) & 0xff) + "." +
           to_string(version & 0xff) + " (experimental DRM xHE-AAC)";
#endif
}

bool FfmpegAacCodec::CanDecode(CAudioParam::EAudCod coding)
{
    return coding == CAudioParam::AC_xHE_AAC;
}

bool FfmpegAacCodec::DecOpen(const CAudioParam& audioParam,
                             int& audioSampleRate)
{
    DecClose();
#ifdef DREAM_FFMPEG_MCU
    prepareFfmpegStaticStorage();
#endif
    audioSampleRate = declaredSampleRate(audioParam.eAudioSamplRate);
    if (audioParam.xHE_AAC_config.empty()) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 1;
#endif
#ifndef DREAM_FFMPEG_MCU
        cerr << "FFmpeg: SDC type 9 contains no USAC AudioSpecificConfig" << endl;
#endif
        return false;
    }

    const uint32_t channels =
        audioParam.eAudioMode == CAudioParam::AM_MONO ? 1U : 2U;
#ifdef DREAM_FFMPEG_MCU
    /* This internal-SRAM build physically omits CPE/PS/MPS state. */
    if (channels != 1) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 2;
#endif
        return false;
    }
#endif
    vector<uint8_t> asc;
    if (!makeDrmAsc(uint32_t(audioSampleRate), channels,
                    audioParam.xHE_AAC_config, asc)) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 3;
#endif
#ifndef DREAM_FFMPEG_MCU
        cerr << "FFmpeg: unsupported DRM xHE static config; rate="
             << audioSampleRate << " channels=" << channels << " config=";
        for (uint8_t byte : audioParam.xHE_AAC_config)
            cerr << hex << setw(2) << setfill('0') << unsigned(byte);
        cerr << dec << setfill(' ') << endl;
#endif
        return false;
    }
    decoderConfig = asc;
#ifndef DREAM_FFMPEG_MCU
    configureAccessUnitCapture(asc, audioParam.xHE_AAC_config,
                               audioParam.getType9Bytes());
#endif

    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    context = codec != nullptr ? avcodec_alloc_context3(codec) : nullptr;
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    if (context == nullptr || packet == nullptr || frame == nullptr) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 4;
#endif
#ifndef DREAM_FFMPEG_MCU
        cerr << "FFmpeg: decoder allocation failed" << endl;
#endif
        DecClose();
        return false;
    }
#ifdef DREAM_FFMPEG_MCU
    /* Keep one padded AVBuffer for the decoder lifetime. avcodec_send_packet()
       takes a cheap reference to it; no encoded-packet allocation occurs in
       the live audio path. */
    if (av_new_packet(packet, kPacketCapacity) < 0) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 5;
#endif
        DecClose();
        return false;
    }
#endif

    context->thread_count = 1;
    /* For a broadcast receiver, muting a damaged AU is preferable to
       FFmpeg's best-effort output: plausible but corrupt USAC may poison
       arithmetic, overlap, LPD, or SBR history for many later AUs. */
    context->err_recognition = AV_EF_CRCCHECK | AV_EF_BITSTREAM |
                               AV_EF_BUFFER | AV_EF_EXPLODE |
                               AV_EF_CAREFUL;
    context->extradata = static_cast<uint8_t*>(av_mallocz(
        asc.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (context->extradata == nullptr) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 6;
#endif
#ifndef DREAM_FFMPEG_MCU
        cerr << "FFmpeg: AudioSpecificConfig allocation failed" << endl;
#endif
        DecClose();
        return false;
    }
    memcpy(context->extradata, asc.data(), asc.size());
    context->extradata_size = int(asc.size());

    const int status = avcodec_open2(context, codec, nullptr);
    if (status < 0) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 7;
        dream_ch32_ffmpeg_decode_debug[15] = status;
#endif
#ifndef DREAM_FFMPEG_MCU
        cerr << "FFmpeg: AudioSpecificConfig rejected: "
             << errorText(status) << ", config=";
        for (uint8_t byte : audioParam.xHE_AAC_config)
            cerr << hex << setw(2) << setfill('0') << unsigned(byte);
        cerr << dec << setfill(' ') << endl;
#endif
        DecClose();
        return false;
    }

    decodedAccessUnits = 0;
    decodeErrors = 0;
    transportDiscontinuities = 0;
    quarantinedAccessUnits = 0;
    if (context->sample_rate > 0)
        audioSampleRate = context->sample_rate;
#ifdef DREAM_FFMPEG_MCU
    lastPcmFrames = 0;
    memset(ffmpegPcmOutput, 0, sizeof(ffmpegPcmOutput));
    if (!ffmpegPcmLimiter.Configure(unsigned(audioSampleRate), 1)) {
#ifdef DREAM_FFMPEG_CH32H417
        dream_ch32_ffmpeg_decode_debug[14] = 8;
#endif
        DecClose();
        return false;
    }
#endif
#ifdef DREAM_FFMPEG_CH32H417
    dream_ch32_ffmpeg_decode_debug[14] = 0;
#endif
#ifndef DREAM_FFMPEG_MCU
    cerr << "FFmpeg: DRM xHE-AAC opened; ASC="
         << audioParam.xHE_AAC_config.size() << " compact bytes / "
         << asc.size() << " ASC bytes, declared-rate=" << audioSampleRate
         << " Hz, channels=" << channels << ", decoder=" << codec->name
         << endl;
#endif
    return true;
}

void FfmpegAacCodec::DecNotifyDiscontinuity()
{
    ++transportDiscontinuities;
    /* AudioSourceDecoder has already rejected the untrusted directory and
       supplies the complete missing superframe duration.  No AU was parsed,
       so retain codec state and attempt the next received AU; do not invent a
       dependent-AU quarantine without a decoder parse result. */
}

#ifdef DREAM_FFMPEG_MCU
CAudioCodec::EDecError FfmpegAacCodec::EmitConcealment(
    const int16_t*& pcm, int& frames, int& channels)
{
    const int concealedFrames = lastPcmFrames > 0
        ? lastPcmFrames : int(kFfmpegPcmSamples);
    /* FDK applies its limiter after decoder concealment too.  Advance the
       same lookahead with silence: this emits at most the pending 15 ms of
       trustworthy audio and can never loop an old programme frame. */
    if (!ffmpegPcmLimiter.ApplySilence(size_t(concealedFrames),
                                       ffmpegPcmOutput))
        memset(ffmpegPcmOutput, 0,
               size_t(concealedFrames) * sizeof(ffmpegPcmOutput[0]));
    ++quarantinedAccessUnits;
    pcm = ffmpegPcmOutput;
    frames = concealedFrames;
    channels = 1;
    return DECODER_ERROR_CORRUPTED;
}
#endif

#ifdef DREAM_CH32H417
CAudioCodec::EDecError FfmpegAacCodec::DecodeInterleavedS16(
    const vector<uint8_t>& audioFrame, uint8_t,
    const int16_t*& pcm, int& frames, int& channels)
{
    ++dream_ch32_ffmpeg_decode_debug[0];
    const uint32_t traceIndex = uint32_t(dream_ch32_ffmpeg_decode_debug[0] - 1);
    int decoderStatus = 0;
    const uint8_t *encodedData = audioFrame.data();
    pcm = nullptr;
    frames = channels = 0;
    /* Trace the exact compressed AU and borrowed mono PCM before Dream's
       stereo copy/resampler. Opt-in diagnostics keep the live path cheap. */
    const auto finish = [&](EDecError result) {
#ifdef DREAM_CH32_NATIVE_PROFILE
        if (std::getenv("IQ_FFMPEG_AU_TRACE") != nullptr) {
            uint64_t inputHash = UINT64_C(1469598103934665603);
            uint64_t pcmHash = UINT64_C(1469598103934665603);
            for (size_t i = 0; i < audioFrame.size(); ++i) {
                inputHash ^= encodedData[i];
                inputHash *= UINT64_C(1099511628211);
            }
            for (int i = 0; pcm != nullptr && i < frames * channels; ++i) {
                const uint16_t sample = uint16_t(pcm[i]);
                pcmHash ^= sample & 255u;
                pcmHash *= UINT64_C(1099511628211);
                pcmHash ^= sample >> 8;
                pcmHash *= UINT64_C(1099511628211);
            }
            std::printf("FFAU index=%u bytes=%u input=%016llx result=%d "
                        "status=%d flags=%u errors=%u samples=%d pcm=%016llx\n",
                        traceIndex, unsigned(audioFrame.size()),
                        static_cast<unsigned long long>(inputHash), int(result),
                        decoderStatus, frame != nullptr ? unsigned(frame->flags) : 0,
                        frame != nullptr ? unsigned(frame->decode_error_flags) : 0,
                        frames * channels, static_cast<unsigned long long>(pcmHash));
            if (result != DECODER_ERROR_OK || traceIndex == 338 || traceIndex == 351) {
                std::printf("AU_BYTES index=%u hex=", traceIndex);
                for (size_t i = 0; i < audioFrame.size(); ++i)
                    std::printf("%02x", encodedData[i]);
                std::printf("\n");
            }
        }
#else
        if (dream_ch32_fixture_ffmpeg_au_probe != nullptr)
            dream_ch32_fixture_ffmpeg_au_probe(traceIndex, encodedData,
                uint32_t(audioFrame.size()), pcm, uint32_t(frames),
                uint32_t(channels), int(result), decoderStatus,
                frame != nullptr ? uint32_t(frame->flags) : 0,
                frame != nullptr ? uint32_t(frame->decode_error_flags) : 0);
#endif
        return result;
    };
    if (context == nullptr || packet == nullptr || frame == nullptr) {
        ++dream_ch32_ffmpeg_decode_debug[13];
        dream_ch32_ffmpeg_decode_debug[17] =
            (context != nullptr ? 1 : 0) |
            (packet != nullptr ? 2 : 0) |
            (frame != nullptr ? 4 : 0);
        ++decodeErrors;
        return finish(DECODER_ERROR_UNKNOWN);
    }
    if (audioFrame.empty() || audioFrame.size() > size_t(kPacketCapacity)) {
        ++dream_ch32_ffmpeg_decode_debug[13];
        dream_ch32_ffmpeg_decode_debug[16] = int(audioFrame.size());
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }

    /* The preceding call returns PCM borrowed from frame.  Release it only
       after AudioSourceDecoder has consumed it, immediately before asking
       libavcodec for the next access unit. */
    av_frame_unref(frame);

    const bool independent = isIndependentUsacAccessUnit(audioFrame);

    memcpy(packet->data, audioFrame.data(), audioFrame.size());
#ifdef DREAM_CH32_NATIVE_PROFILE
    if (dream_ch32_fixture_ffmpeg_packet_mutate != nullptr)
        dream_ch32_fixture_ffmpeg_packet_mutate(traceIndex, packet->data,
                                              uint32_t(audioFrame.size()));
#endif
    encodedData = packet->data;
    if (!validDrmAccessUnit(encodedData, audioFrame.size())) {
        decoderStatus = AVERROR_INVALIDDATA;
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }

    packet->size = int(audioFrame.size() - kDrmAuCrcBytes);
    encodedData = audioFrame.data();
    memset(packet->data + packet->size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    int status = avcodec_send_packet(context, packet);
    decoderStatus = status;
    if (status < 0) {
        ++dream_ch32_ffmpeg_decode_debug[1];
        dream_ch32_ffmpeg_decode_debug[2] = status;
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }

    status = avcodec_receive_frame(context, frame);
    decoderStatus = status;
    if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) {
        ++dream_ch32_ffmpeg_decode_debug[3];
        dream_ch32_ffmpeg_decode_debug[4] = status;
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }
    if (status < 0) {
        ++dream_ch32_ffmpeg_decode_debug[3];
        dream_ch32_ffmpeg_decode_debug[4] = status;
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }
    const int frameChannels = frame->ch_layout.nb_channels;
    /* A DRM USAC access unit produces exactly one mono planar-float frame.
       Convert into independent caller-owned PCM, just as the FDK path does;
       do not overwrite libavcodec's synthesis return buffer. */
    if (frame->format != AV_SAMPLE_FMT_FLTP || frameChannels != 1 ||
        frame->nb_samples <= 0 || frame->nb_samples > 4096) {
        ++dream_ch32_ffmpeg_decode_debug[5];
        dream_ch32_ffmpeg_decode_debug[10] = frame->format;
        dream_ch32_ffmpeg_decode_debug[11] = frameChannels;
        dream_ch32_ffmpeg_decode_debug[12] = frame->nb_samples;
        av_frame_unref(frame);
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }
    const bool outputCorrupt = unusableAudioFrame(*frame);
    if (independent && (frame->flags & AV_FRAME_FLAG_KEY) == 0) {
        ++dream_ch32_ffmpeg_decode_debug[6];
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }
    const float* input = reinterpret_cast<const float*>(frame->extended_data[0]);
    if (!ffmpegPcmLimiter.ApplyMono(input, size_t(frame->nb_samples),
                                    ffmpegPcmOutput)) {
        ++dream_ch32_ffmpeg_decode_debug[7];
        av_frame_unref(frame);
        ++decodeErrors;
        return finish(EmitConcealment(pcm, frames, channels));
    }

    lastPcmFrames = frame->nb_samples;
    ++dream_ch32_ffmpeg_decode_debug[8];
    ++decodedAccessUnits;
    pcm = ffmpegPcmOutput;
    frames = frame->nb_samples;
    channels = 1;
    if (outputCorrupt) {
        ++dream_ch32_ffmpeg_decode_debug[9];
        ++quarantinedAccessUnits;
        return finish(DECODER_ERROR_CORRUPTED);
    }
    return finish(DECODER_ERROR_OK);
}
#endif

CAudioCodec::EDecError FfmpegAacCodec::Decode(
    const vector<uint8_t>& audioFrame, uint8_t,
    CVector<_REAL>& left, CVector<_REAL>& right)
{
#ifdef DREAM_FFMPEG_MCU
    (void)audioFrame;
    (void)left;
    (void)right;
    return DECODER_ERROR_UNKNOWN;
#else
    if (context == nullptr)
        return DECODER_ERROR_UNKNOWN;
    if (!validDrmAccessUnit(audioFrame.data(), audioFrame.size())) {
        ++decodeErrors;
        return DECODER_ERROR_CORRUPTED;
    }

    const int payloadSize = int(audioFrame.size() - kDrmAuCrcBytes);
    const bool independent = isIndependentUsacAccessUnit(audioFrame);

    /* libavcodec may legally read AV_INPUT_BUFFER_PADDING_SIZE zero bytes
       beyond packet->size. Dream's vector has no such contract, so give the
       packet an owned, padded AVBuffer instead of borrowing vector storage. */
    int status = av_new_packet(packet, int(audioFrame.size()));
    if (status < 0) {
        ++decodeErrors;
        return DECODER_ERROR_UNKNOWN;
    }
    memcpy(packet->data, audioFrame.data(), audioFrame.size());
    status = avcodec_send_packet(context, packet);
    av_packet_unref(packet);
    if (status < 0) {
        ++decodeErrors;
        cerr << "FFmpeg: send failed at AU " << decodedAccessUnits
             << ": " << errorText(status) << endl;
        return DECODER_ERROR_CORRUPTED;
    }

    vector<_REAL> decodedLeft;
    vector<_REAL> decodedRight;
    int outputChannels = 0;
    int outputRate = 0;
    unsigned outputFrames = 0;
    bool outputCorrupt = false;
    for (;;) {
        status = avcodec_receive_frame(context, frame);
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF)
            break;
        if (status < 0) {
            ++decodeErrors;
            cerr << "FFmpeg: receive failed at AU " << decodedAccessUnits
                 << ": " << errorText(status) << endl;
            return DECODER_ERROR_CORRUPTED;
        }

        const int channels = frame->ch_layout.nb_channels;
        const int samples = frame->nb_samples;
        if (!supportedFormat(frame->format) || channels < 1 || channels > 2 ||
            samples <= 0 || (outputChannels != 0 && channels != outputChannels)) {
            cerr << "FFmpeg: unsupported output: format=" << frame->format
                 << " channels=" << channels << " samples=" << samples << endl;
            av_frame_unref(frame);
            ++decodeErrors;
            return DECODER_ERROR_UNKNOWN;
        }
        if (independent && (frame->flags & AV_FRAME_FLAG_KEY) == 0) {
            av_frame_unref(frame);
            ++decodeErrors;
            return DECODER_ERROR_CORRUPTED;
        }
        if (unusableAudioFrame(*frame)) {
            outputCorrupt = true;
            ++quarantinedAccessUnits;
        }
        outputChannels = channels;
        outputRate = frame->sample_rate;
        decodedLeft.reserve(decodedLeft.size() + size_t(samples));
        decodedRight.reserve(decodedRight.size() + size_t(samples));
        for (int i = 0; i < samples; ++i) {
            const _REAL l = sampleAt(frame, 0, i);
            decodedLeft.push_back(l);
            decodedRight.push_back(channels == 1 ? l : sampleAt(frame, 1, i));
        }
        ++outputFrames;
        av_frame_unref(frame);
    }

    if (decodedLeft.empty()) {
        ++decodeErrors;
        return DECODER_ERROR_CORRUPTED;
    }

    /* Keep diagnostic fixtures decoder-valid.  In particular, a truncated
       startup AU must not become the first packet in a replay and poison a
       stateful USAC decoder before the useful stream begins. */
    captureAccessUnit(audioFrame);
    writeFile(audioFrame);

    if (decodedAccessUnits < 3) {
        if (decodedLeft.empty())
            cerr << "FFmpeg: AU " << decodedAccessUnits << " ("
                 << audioFrame.size() << " bytes) buffered without PCM" << endl;
        else
            cerr << "FFmpeg: AU " << decodedAccessUnits << " decoded to "
                 << decodedLeft.size() << " samples/channel in " << outputFrames
                 << " frame(s), " << outputChannels << " channel(s), "
                 << outputRate << " Hz" << endl;
    }

    left.Init(int(decodedLeft.size()), 0.0);
    right.Init(int(decodedRight.size()), 0.0);
    for (int i = 0; i < int(decodedLeft.size()); ++i) {
        left[i] = decodedLeft[size_t(i)];
        right[i] = decodedRight[size_t(i)];
    }
    ++decodedAccessUnits;
    return outputCorrupt ? DECODER_ERROR_CORRUPTED : DECODER_ERROR_OK;
#endif
}

void FfmpegAacCodec::DecClose()
{
#ifndef DREAM_FFMPEG_MCU
    if (decodedAccessUnits != 0 || decodeErrors != 0 ||
        transportDiscontinuities != 0)
        cerr << "FFmpeg: closing after " << decodedAccessUnits
             << " access units, " << decodeErrors << " errors, "
             << transportDiscontinuities << " transport gaps, "
             << quarantinedAccessUnits << " concealed AUs" << endl;
#endif
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    decodedAccessUnits = 0;
    decodeErrors = 0;
    transportDiscontinuities = 0;
    quarantinedAccessUnits = 0;
    decoderConfig.clear();
#ifdef DREAM_FFMPEG_MCU
    lastPcmFrames = 0;
    ffmpegPcmLimiter.Reset();
#endif
}

void FfmpegAacCodec::DecUpdate(CAudioParam&) {}
string FfmpegAacCodec::EncGetVersion() { return "not available"; }
bool FfmpegAacCodec::CanEncode(CAudioParam::EAudCod) { return false; }
bool FfmpegAacCodec::EncOpen(const CAudioParam&, unsigned long&,
                             unsigned long&) { return false; }
int FfmpegAacCodec::Encode(CVector<_SAMPLE>&, unsigned long,
                           CVector<uint8_t>&, unsigned long) { return 0; }
void FfmpegAacCodec::EncClose() {}
void FfmpegAacCodec::EncSetBitrate(int) {}
void FfmpegAacCodec::EncUpdate(CAudioParam&) {}

string FfmpegAacCodec::fileName(const CParameter&) const
{
    return "dream-ffmpeg.usac";
}
