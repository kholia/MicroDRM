/******************************************************************************\
 *
 * Copyright (c) 2013
 *
 * Author(s):
 *  David Flamand
 *
 * Description:
 *  AAC codec class
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/

#include "fdk_aac_codec.h"
#ifdef DREAM_FDK_DECODER_ONLY
#include <FDK_audio.h>
#else
# if __has_include(<fdk-aac/aacenc_lib.h>)
#  include <fdk-aac/aacenc_lib.h>
#  include <fdk-aac/FDK_audio.h>
# else
#  include <aacenc_lib.h>
#  include <FDK_audio.h>
# endif
#endif
/*#include "src/SDC/SDC.h"*/
#include <cstring>
#ifdef DREAM_CH32_NATIVE_PROFILE
#include <cstdio>
#include <cstdlib>
#endif
#ifndef DREAM_EMBEDDED_MINIMAL
#include <iomanip>
#include <iostream>
#include <sstream>
#else
#include "dream_embedded_null_stream.h"
#endif
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#endif
#ifdef DREAM_CH32H417
#include "dream_ch32_allocator.h"
#include "fdk_ch32_allocator.h"
#if defined(__riscv)
extern "C" void dream_ch32_fixture_au_probe(uint32_t, const uint8_t *,
    uint32_t, const int16_t *, uint32_t, uint32_t) __attribute__((weak));
#endif
namespace {
#ifdef DREAM_CH32_NATIVE_PROFILE
uint64_t trace_fnv_bytes(const uint8_t *data, size_t bytes) {
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= data[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}
#endif

void trace_audio_au(uint32_t index, const vector<uint8_t>& encoded,
                    const int16_t *decoded, size_t samples,
                    uint32_t channels) {
    if (index < 280 || index >= 400) return;
#if defined(DREAM_CH32_NATIVE_PROFILE)
    if (std::getenv("IQ_AU_TRACE") == nullptr) return;
    if (index == 338) {
        std::printf("AU_BYTES index=%u hex=", index);
        for (size_t i = 0; i < encoded.size(); ++i)
            std::printf("%02x", encoded[i]);
        std::printf("\n");
    }
    const uint64_t input_hash = trace_fnv_bytes(encoded.data(), encoded.size());
    const uint64_t output_hash = decoded == nullptr ? 0 :
        trace_fnv_bytes(reinterpret_cast<const uint8_t *>(decoded),
                        samples * sizeof(int16_t));
    std::printf("AU_TRACE index=%u bytes=%u input=%016llx samples=%u "
                "channels=%u pcm=%016llx\n", index,
                static_cast<unsigned>(encoded.size()),
                static_cast<unsigned long long>(input_hash),
                static_cast<unsigned>(samples), channels,
                static_cast<unsigned long long>(output_hash));
#elif defined(__riscv)
    if (dream_ch32_fixture_au_probe != nullptr)
        dream_ch32_fixture_au_probe(index, encoded.data(),
            static_cast<uint32_t>(encoded.size()), decoded,
            static_cast<uint32_t>(samples), channels);
#endif
}

class DreamAudioAllocPhase {
public:
    DreamAudioAllocPhase()
        : previous(dream_ch32_allocator_set_phase(DREAM_ALLOC_AUDIO)) {}
    ~DreamAudioAllocPhase() { dream_ch32_allocator_set_phase(previous); }
private:
    dream_ch32_alloc_phase previous;
};
}
#endif

#if defined(ESP_PLATFORM) && defined(DREAM_XHE_CODEC_FDK)
extern "C" int dream_esp32_reserve_xhe_arena(void)
{
    ESP_LOGI("dream-fdk", "fixed-point FDK decoder selected; no static "
             "libxaac arena; PSRAM-free=%u largest=%u",
             unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
    return 0;
}
#endif

FdkAacCodec::FdkAacCodec() :
    hDecoder(nullptr), hEncoder(nullptr),bUsac(false),decode_buf()
{
#ifdef ESP_PLATFORM
    profileFillUs = 0;
    profileDecodeUs = 0;
    profileCopyUs = 0;
    profileCalls = 0;
    profileGood = 0;
    profileErrors = 0;
#endif
}


FdkAacCodec::~FdkAacCodec()
{
    DecClose();
    //EncClose();
}

static void aacinfo(LIB_INFO& inf) {
    LIB_INFO info[12];
    memset(&inf, 0, sizeof(inf));
    memset(info, 0, sizeof(info));
    aacDecoder_GetLibInfo(info);
    for(int i=0; info[i].module_id!=FDK_NONE && i<12; i++) {
        if(info[i].module_id == FDK_AACDEC) {
            inf = info[i];
        }
    }
}

string
FdkAacCodec::DecGetVersion()
{
#ifdef DREAM_EMBEDDED_MINIMAL
    return "FDK AAC";
#else
    stringstream version;
    LIB_INFO info;
    aacinfo(info);
    version << info.title << " version " << info.versionStr << " " << info.build_date << endl;
    return version.str();
#endif
}

bool
FdkAacCodec::CanDecode(CAudioParam::EAudCod eAudioCoding)
{
    LIB_INFO linfo;
    aacinfo(linfo);
    if(eAudioCoding == CAudioParam::AC_AAC) {
        if((linfo.flags & CAPF_AAC_DRM_BSFORMAT) == 0) {
            cerr << "aac but codec has no drm" << endl;
            return false;
        }
        if((linfo.flags & CAPF_SBR_DRM_BS) ==0 ) {
            cerr << "aac but  codec has no sbr" << endl;
            return false;
        }
        if((linfo.flags & CAPF_SBR_PS_DRM) == 0) {
            cerr << "aac but  codec has no parametric stereo" << endl;
            return false;
        }
        return true;
    }
#ifdef HAVE_USAC
    if(eAudioCoding == CAudioParam::AC_xHE_AAC) {
        if((linfo.flags & CAPF_AAC_USAC) != 0)
            return true;
    }
#endif
    return false;
}

static void logAOT(const CStreamInfo& info) {
    switch (info.aot) {
    case AUDIO_OBJECT_TYPE::AOT_DRM_AAC:
        cerr << " AAC";
        break;
    case AUDIO_OBJECT_TYPE::AOT_DRM_SBR:
        cerr << " AAC-SBR";
        break;
    case AUDIO_OBJECT_TYPE::AOT_DRM_MPEG_PS:
        cerr << " AAC-SBR-PS";
        break;
    case AUDIO_OBJECT_TYPE::AOT_DRM_SURROUND:
        cerr << " AAC-Surround";
        break;
#ifdef HAVE_USAC
    case AUDIO_OBJECT_TYPE::AOT_USAC:
    case AUDIO_OBJECT_TYPE::AOT_DRM_USAC:
        cerr << " xHE-AAC";
        break;
#endif
    default:
        cerr << "unknown object type";
    }
    if(info.extAot == AUDIO_OBJECT_TYPE::AOT_SBR) {
        cerr << "+SBR";
    }
}
    /*
     * AC_ER_VCB11 1 means use  virtual codebooks
     * AC_ER_RVLC  1 means use huffman codeword reordering
     * AC_ER_HCR   1 means use virtual codebooks
     * AC_SCALABLE AAC Scalable
     * AC_ELD AAC-ELD
     * AC_LD AAC-LD
     * AC_ER ER syntax
     * AC_BSAC BSAC
     * AC_USAC USAC
     * AC_RSV603DA RSVD60 3D audio
     * AC_HDAAC HD-AAC
     * AC_RSVD50 Rsvd50
     * AC_SBR_PRESENT SBR present flag (from ASC)
     * AC_SBRCRC  SBR CRC present flag. Only relevant for AAC-ELD for now.
     * AC_PS_PRESENT PS present flag (from ASC or implicit)
     * AC_MPS_PRESENT   MPS present flag (from ASC or implicit)
     * AC_DRM DRM bit stream syntax
     * AC_INDEP Independency flag
     * AC_MPEGD_RES MPEG-D residual individual channel data.
     * AC_SAOC_PRESENT SAOC Present Flag
     * AC_DAB DAB bit stream syntax
     * AC_ELD_DOWNSCALE ELD Downscaled playout
     * AC_LD_MPS Low Delay MPS.
     * AC_DRC_PRESENT  Dynamic Range Control (DRC) data found.
     * AC_USAC_SCFGI3  USAC flag: If stereoConfigIndex is 3 the flag is set.
     */

static void logFlags(const CStreamInfo& info) {

    if((info.flags & AC_SCALABLE) == AC_SCALABLE) {
        cerr << "+SCL";
    }
    if((info.flags & AC_ELD) == AC_ELD) {
        cerr << "+ELD";
    }
    if((info.flags & AC_LD) == AC_LD) {
        cerr << "+LD";
    }
    if((info.flags & AC_ER) == AC_ER) {
        cerr << "+ER";
    }
    if((info.flags & AC_BSAC) == AC_BSAC) {
        cerr << "+BSAC";
    }
    if((info.flags & AC_USAC) == AC_USAC) {
        cerr << "+USAC";
    }
    if((info.flags & AC_RSV603DA) == AC_RSV603DA) {
        cerr << "+RSVD60-3DA";
    }
    if((info.flags & AC_HDAAC) == AC_HDAAC) {
        cerr << "+HD";
    }
    if((info.flags & AC_RSVD50) == AC_RSVD50) {
        cerr << "+RSVD50";
    }
    if((info.flags & AC_SBR_PRESENT) == AC_SBR_PRESENT) {
        cerr << "+SBR";
    }
    if((info.flags & AC_SBRCRC) == AC_SBRCRC) {
        cerr << "+SBR-CRC";
    }
    if((info.flags & AC_PS_PRESENT) == AC_PS_PRESENT) {
        cerr << "+PS";
    }
    if((info.flags & AC_MPS_PRESENT) == AC_MPS_PRESENT) {
        cerr << "+MPS";
    }
    if((info.flags & AC_DRM) == AC_DRM) {
        cerr << "+DRM";
    }
    if((info.flags & AC_MPEGD_RES) == AC_MPEGD_RES) {
        cerr << "+MPEGD";
    }
    if((info.flags & AC_SAOC_PRESENT) == AC_SAOC_PRESENT) {
        cerr << "+SAOC";
    }
    if((info.flags & AC_DAB) == AC_DAB) {
        cerr << "+DAB";
    }
    if((info.flags & AC_ELD_DOWNSCALE) == AC_ELD_DOWNSCALE) {
        cerr << "+ELD-DSCL";
    }
    if((info.flags & AC_LD_MPS) == AC_LD_MPS) {
        cerr << "+LD-MPS";
    }
    if((info.flags & AC_DRC_PRESENT) == AC_DRC_PRESENT) {
        cerr << "+DRC";
    }
    if((info.flags & AC_USAC_SCFGI3) == AC_USAC_SCFGI3) {
        cerr << "+USAC3";
    }
    if((info.flags & AC_INDEP) == AC_INDEP) {
        cerr << " (independent)";
    }
}

/*static void logNumbers(const CStreamInfo& info) {
    cerr << " channels coded " << info.aacNumChannels
         << " coded sample rate " << info.aacSampleRate
         << " channels " << info.numChannels
         << " channel config " << info.channelConfig
         << " sample rate " << info.sampleRate
         << " extended sample rate " << info.extSamplingRate
         << " samples per frame " << info.aacSamplesPerFrame
         << " decoded audio frame size " << info.frameSize
         << " flags " << hex << info.flags << dec;
    cerr << " channel 0 type " << int(info.pChannelType[0]) << " index " << int(info.pChannelIndices[0]);
    if(info.numChannels==2)
        cerr << " channel 1 type " << int(info.pChannelType[1]) << " index " << int(info.pChannelIndices[1]);
}*/

/*      FROM AACCodec:
    In case of SBR, AAC sample rate is half the total sample rate. Length of output is doubled if SBR is used
    if (AudioParam.eSBRFlag == CAudioParam::SB_USED)
    {
        iAudioSampleRate = iAACSampleRate * 2;
    }
    else
    {
        iAudioSampleRate = iAACSampleRate;
    }
*/

bool
FdkAacCodec::DecOpen(const CAudioParam& AudioParam, int& iAudioSampleRate)
{
    DecClose();
#ifdef ESP_PLATFORM
    profileFillUs = 0;
    profileDecodeUs = 0;
    profileCopyUs = 0;
    profileCalls = 0;
    profileGood = 0;
    profileErrors = 0;
#endif
    unsigned type9Size;
    UCHAR *t9;
    hDecoder = aacDecoder_Open (TRANSPORT_TYPE::TT_DRM, 3);

    // provide a default value for iAudioSampleRate in case we can't do better. TODO xHEAAC
    int iDefaultSampleRate;
    switch (AudioParam.eAudioSamplRate)
    {
    case CAudioParam::AS_12KHZ:
        iDefaultSampleRate = 12000;
        break;

    case CAudioParam::AS_24KHZ:
        iDefaultSampleRate = 24000;
        break;
    default:
        iDefaultSampleRate = 12000;
        break;
    }
    if (AudioParam.eSBRFlag == CAudioParam::SB_USED)
    {
        iDefaultSampleRate = iDefaultSampleRate * 2;
    }

    if(hDecoder == nullptr) {
        iAudioSampleRate = iDefaultSampleRate;
        return false;
    }

#ifdef DREAM_CH32H417
    decode_buf = static_cast<int16_t*>(FDK_port_calloc(
        kDecodeCapacity, sizeof(*decode_buf), 0));
    if (decode_buf == nullptr ||
        aacDecoder_SetExternalWorkBufferCore5(
            hDecoder, decode_buf,
            UINT(kDecodeCapacity * sizeof(*decode_buf))) != AAC_DEC_OK)
    {
        iAudioSampleRate = iDefaultSampleRate;
        DecClose();
        return false;
    }
#endif

    vector<uint8_t> type9 = AudioParam.getType9Bytes();
    if (type9.empty()) {
        iAudioSampleRate = iDefaultSampleRate;
        DecClose();
        return false;
    }
    type9Size = unsigned(type9.size());
    t9 = &type9[0];

    AAC_DECODER_ERROR err = aacDecoder_ConfigRaw (hDecoder, &t9, &type9Size);
    if(err == AAC_DEC_OK) {
        CStreamInfo *pinfo = aacDecoder_GetStreamInfo(hDecoder);
        if (pinfo==nullptr) {
            cerr << "DecOpen No stream info" << endl;
            iAudioSampleRate = iDefaultSampleRate;
            return true;// TODO
        }
        cerr << "DecOpen";
        logAOT(*pinfo);
        logFlags(*pinfo);
        //logNumbers(*pinfo);
        cerr << endl;
        iAudioSampleRate = pinfo->extSamplingRate;

        if(iAudioSampleRate == 0) {
            iAudioSampleRate = iDefaultSampleRate; // get from AudioParam if codec couldn't get it
        }

        if(pinfo->aot == AUDIO_OBJECT_TYPE::AOT_USAC) bUsac = true;
#ifdef HAVE_USAC
        else if(pinfo->aot == AUDIO_OBJECT_TYPE::AOT_DRM_USAC) bUsac = true;
#endif
        else bUsac = false;

        return true;
    }
    cerr << "FDK: DRM AudioSpecificConfig rejected, status 0x"
         << hex << int(err) << dec << endl;
    iAudioSampleRate = iDefaultSampleRate;
    DecClose();
    return false;
 }

#ifdef DREAM_CH32H417
CAudioCodec::EDecError FdkAacCodec::DecodeInterleavedS16(
    const vector<uint8_t>& audio_frame, uint8_t aac_crc_bits,
    const int16_t*& pcm, int& frames, int& channels)
#else
CAudioCodec::EDecError FdkAacCodec::Decode(
    const vector<uint8_t>& audio_frame, uint8_t aac_crc_bits,
    CVector<_REAL>& left, CVector<_REAL>& right)
#endif
{
#ifdef DREAM_CH32H417
    DreamAudioAllocPhase audioAllocPhase;
    static uint32_t traceAccessUnit = 0;
    const uint32_t traceIndex = traceAccessUnit++;
    pcm = nullptr;
    frames = channels = 0;
#endif
#ifdef ESP_PLATFORM
    const int64_t profileStarted = esp_timer_get_time();
#endif
    writeFile(audio_frame);
    vector<uint8_t> data;
    uint8_t* pData;
    UINT bufferSize;
    if(bUsac) {
        pData = const_cast<uint8_t*>(&audio_frame[0]);
        bufferSize = UINT(audio_frame.size());
    }
    else {
        data.resize(audio_frame.size()+1);
        data[0] = aac_crc_bits;

        for (size_t i = 0; i < audio_frame.size(); i++)
            data[i + 1] = audio_frame[i];

        pData = &data[0];
        bufferSize = UINT(data.size());
    }
    UINT bytesValid = bufferSize;
    AAC_DECODER_ERROR err = aacDecoder_Fill(hDecoder, &pData, &bufferSize, &bytesValid);
#ifdef ESP_PLATFORM
    const int64_t profileFilled = esp_timer_get_time();
#endif
    if(err != AAC_DEC_OK) {
#ifdef ESP_PLATFORM
        ++profileCalls;
        ++profileErrors;
        profileFillUs += uint64_t(profileFilled - profileStarted);
        ProfileLogMaybe(nullptr);
#endif
        cerr << "fill failed " << int(err) << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }

    if (bytesValid != 0) {
#ifdef ESP_PLATFORM
        ++profileCalls;
        ++profileErrors;
        profileFillUs += uint64_t(profileFilled - profileStarted);
        ProfileLogMaybe(nullptr);
#endif
        cerr << "Unable to feed all " << bufferSize << " input bytes, bytes left " << bytesValid << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }

    /* StreamInfo describes the previous frame and is deliberately incomplete
       before the first USAC access unit. Always offer the decoder the full
       fixed buffer; deriving the capacity from stale frameSize/numChannels
       caused false OUTPUT_BUFFER_TOO_SMALL failures during configuration
       transitions. */
#ifdef DREAM_CH32H417
    const int decodeCapacity = kDecodeCapacity;
    if (decode_buf == nullptr)
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
#else
    constexpr int decodeCapacity = int(sizeof(decode_buf) / sizeof(decode_buf[0]));
#endif
    err = aacDecoder_DecodeFrame(hDecoder, decode_buf, decodeCapacity, 0);
#ifdef DREAM_CH32H417
    if (err != AAC_DEC_OK)
        trace_audio_au(traceIndex, audio_frame, nullptr, 0, 0);
#endif
#ifdef ESP_PLATFORM
    const int64_t profileDecoded = esp_timer_get_time();
    ++profileCalls;
    profileFillUs += uint64_t(profileFilled - profileStarted);
    profileDecodeUs += uint64_t(profileDecoded - profileFilled);
#endif

    if(err == AAC_DEC_OK) {
        //double d = 0.0;
        //for(size_t i=0; i<output_size; i++) d += double(decode_buf[i]);
        //cerr << "energy in good frame " << (d/output_size) << endl;
    }
    else if(err == AAC_DEC_PARSE_ERROR) {
#ifdef ESP_PLATFORM
        ++profileErrors;
        ProfileLogMaybe(aacDecoder_GetStreamInfo(hDecoder));
#endif
        cerr << "error parsing bitstream." << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
#ifdef HAVE_USAC
    else if(err == AAC_DEC_OUTPUT_BUFFER_TOO_SMALL) {
#ifdef ESP_PLATFORM
        ++profileErrors;
        ProfileLogMaybe(aacDecoder_GetStreamInfo(hDecoder));
#endif
        cerr << "The provided output buffer is too small." << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
#endif
    else if(err == AAC_DEC_OUT_OF_MEMORY) {
#ifdef ESP_PLATFORM
        ++profileErrors;
        ProfileLogMaybe(aacDecoder_GetStreamInfo(hDecoder));
#endif
        cerr << "Heap returned NULL pointer. Output buffer is invalid." << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
    else if(err == AAC_DEC_UNKNOWN) {
#ifdef ESP_PLATFORM
        ++profileErrors;
        ProfileLogMaybe(aacDecoder_GetStreamInfo(hDecoder));
#endif
        cerr << "Error condition is of unknown reason, or from a another module. Output buffer is invalid." << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
    else {
#ifdef ESP_PLATFORM
        ++profileErrors;
        ProfileLogMaybe(aacDecoder_GetStreamInfo(hDecoder));
#endif
        cerr << "other error " << hex << int(err) << dec << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }

    CStreamInfo *pinfo = aacDecoder_GetStreamInfo(hDecoder);
    if (pinfo == nullptr || pinfo->frameSize <= 0 ||
        pinfo->numChannels <= 0 || pinfo->numChannels > 2) {
        cerr << "FDK: invalid decoded stream geometry" << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
    const size_t output_size =
        size_t(pinfo->frameSize) * size_t(pinfo->numChannels);
    if (output_size > size_t(decodeCapacity)) {
        cerr << "FDK: decoded output exceeds fixed buffer" << endl;
        return CAudioCodec::DECODER_ERROR_UNKNOWN;
    }
#ifdef DREAM_CH32H417
    trace_audio_au(traceIndex, audio_frame, decode_buf, output_size,
                   static_cast<uint32_t>(pinfo->numChannels));
#endif

#ifdef DREAM_PCM_PARITY_TRACE
    /* The decoder emits signed 16-bit fixed PCM. Hash this boundary before
       float conversion/resampling so cross-target diagnostics can distinguish
       codec arithmetic from Dream's audio post-processing. */
    static uint32_t traceAccessUnit = 0;
    uint64_t rawHash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < output_size; ++i) {
        const uint16_t value = static_cast<uint16_t>(decode_buf[i]);
        rawHash ^= value & 0xffu;
        rawHash *= UINT64_C(1099511628211);
        rawHash ^= value >> 8;
        rawHash *= UINT64_C(1099511628211);
    }
    cerr << "dream-parity: fdk-au=" << traceAccessUnit++
         << " samples=" << output_size
         << " channels=" << pinfo->numChannels
         << " hash=" << hex << setw(16) << setfill('0') << rawHash
         << dec << setfill(' ') << endl;
#endif

#ifdef DREAM_CH32H417
    /* FDK already produced the exact format consumed by the MCU I2S path.
       Publishing this borrowed view avoids two 16 KiB float vectors and a
       signed16 -> float -> signed16 round trip on every access unit. */
    pcm = decode_buf;
    frames = pinfo->frameSize;
    channels = pinfo->numChannels;
#else
    left.Init(pinfo->frameSize, 0.0);
    right.Init(pinfo->frameSize, 0.0);

    if (pinfo->numChannels == 1)
    {
        /* Mono */
        // << "mono " << pinfo->frameSize << endl;
        for(int i = 0; i<pinfo->frameSize; i++) {
            left[int(i)] = _REAL(decode_buf[i]) / 2.0;
            right[int(i)] = _REAL(decode_buf[i]) / 2.0;
        }
    }
    else
    {
        /* Stereo docs claim non-interleaved but we are getting interleaved! */
        //cerr << "stereo " << iResOutBlockSize << endl;
        for(int i = 0; i<pinfo->frameSize; i++) {
            left[int(i)] = _REAL(decode_buf[2*i]);
            right[int(i)] = _REAL(decode_buf[2*i+1]);
        }
    }
#endif
#ifdef ESP_PLATFORM
    ++profileGood;
    profileCopyUs += uint64_t(esp_timer_get_time() - profileDecoded);
    ProfileLogMaybe(pinfo);
#endif
    return CAudioCodec::DECODER_ERROR_OK;
}

#ifdef DREAM_CH32H417
CAudioCodec::EDecError FdkAacCodec::Decode(
    const vector<uint8_t>& audio_frame, uint8_t aac_crc_bits,
    CVector<_REAL>& left, CVector<_REAL>& right)
{
    const int16_t* pcm = nullptr;
    int frames = 0;
    int channels = 0;
    const EDecError error = DecodeInterleavedS16(
        audio_frame, aac_crc_bits, pcm, frames, channels);
    if (error != DECODER_ERROR_OK)
        return error;

    left.Init(frames, 0.0);
    right.Init(frames, 0.0);
    if (channels == 1) {
        for (int i = 0; i < frames; ++i)
            left[i] = right[i] = _REAL(pcm[i]) / 2.0;
    } else {
        for (int i = 0; i < frames; ++i) {
            left[i] = _REAL(pcm[2 * i]);
            right[i] = _REAL(pcm[2 * i + 1]);
        }
    }
    return DECODER_ERROR_OK;
}
#endif

#ifdef ESP_PLATFORM
void FdkAacCodec::ProfileLogMaybe(const CStreamInfo* info)
{
    if (profileCalls == 0 || (profileCalls & 31u) != 0)
        return;
    ESP_LOGI("dream-fdk",
             "AUs=%u good=%u errors=%u avg-fill-us=%llu avg-decode-us=%llu "
             "avg-copy-us=%llu frame=%d rate=%d channels=%d PSRAM-free=%u",
             unsigned(profileCalls), unsigned(profileGood),
             unsigned(profileErrors),
             static_cast<unsigned long long>(profileFillUs / profileCalls),
             static_cast<unsigned long long>(profileDecodeUs / profileCalls),
             static_cast<unsigned long long>(profileCopyUs /
                 (profileGood == 0 ? 1u : profileGood)),
             info == nullptr ? 0 : info->frameSize,
             info == nullptr ? 0 : info->sampleRate,
             info == nullptr ? 0 : info->numChannels,
             unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}
#endif

void
FdkAacCodec::DecClose()
{
    if (hDecoder != nullptr)
	{
        aacDecoder_Close(hDecoder);
        hDecoder = nullptr;
	}
#ifdef DREAM_CH32H417
    if (decode_buf != nullptr)
    {
        FDK_port_free(decode_buf);
        decode_buf = nullptr;
    }
#endif
}

void
FdkAacCodec::DecUpdate(CAudioParam&)
{
}


string
FdkAacCodec::EncGetVersion()
{
#ifdef DREAM_FDK_DECODER_ONLY
    return "disabled in receive-only build";
#else
    /*
    LIB_INFO info;
    aacEncGetLibInfo(&info);
    stringstream version;
    version << int((info.version >> 24) & 0xff)
            << '.'
            << int((info.version >> 16) & 0xff)
            << '.'
            << int((info.version >> 8) & 0xff);
    return version.str();
    */
    return "1.0";
#endif
}

bool
FdkAacCodec::CanEncode(CAudioParam::EAudCod eAudioCoding)
{
#ifdef DREAM_FDK_DECODER_ONLY
    (void)eAudioCoding;
    return false;
#else
    return (eAudioCoding == CAudioParam::AC_MPEGAAC);

    if(eAudioCoding != CAudioParam::AC_AAC)
        return false;
    if(hEncoder == nullptr) {
        AACENC_ERROR r = aacEncOpen(&hEncoder, 0x01|0x02|0x04|0x08, 0); // allocate all modules except the metadata module, let library allocate channels in case we get to use MPS
        if(r!=AACENC_OK) {
            hEncoder = nullptr;
            return false;
        }
        UINT aot = aacEncoder_GetParam(hEncoder, AACENC_AOT);
        if(aot==AOT_DRM_AAC)
                return true;
        if(aot==AOT_DRM_SBR)
                return true;
        if(aot==AOT_DRM_MPEG_PS)
                return true;
        //if(aot==AOT_DRM_SURROUND)
        //        return true;
        r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_DRM_SBR);
        aacEncoder_SetParam(hEncoder, AACENC_AOT, aot);
        aacEncClose(&hEncoder);
        hEncoder = nullptr;
        return r==AACENC_OK;
    }
    else {
        UINT aot = aacEncoder_GetParam(hEncoder, AACENC_AOT);
        if(aot==AOT_DRM_AAC)
                return true;
        if(aot==AOT_DRM_SBR)
                return true;
        if(aot==AOT_DRM_MPEG_PS)
                return true;
        //if(aot==AOT_DRM_SURROUND)
        //        return true;
    }
    return false;
#endif
}

#ifndef DREAM_FDK_DECODER_ONLY
bool
FdkAacCodec::EncOpen(const CAudioParam& AudioParam, unsigned long& lNumSampEncIn, unsigned long& lMaxBytesEncOut)
{
    AACENC_ERROR r = aacEncOpen(&hEncoder, 0x01|0x02|0x04|0x08, 0); // allocate all modules except the metadata module, let library allocate channels in case we get to use MPS
    if(r!=AACENC_OK) {
        cerr << "error opening encoder " << r << endl;
        return false;
    }
    /*
     *  AOT_DRM_AAC      = 143,  Virtual AOT for DRM (ER-AAC-SCAL without SBR)
     *  AOT_DRM_SBR      = 144,  Virtual AOT for DRM (ER-AAC-SCAL with SBR)
     *  AOT_DRM_MPEG_PS  = 145,  Virtual AOT for DRM (ER-AAC-SCAL with SBR and MPEG-PS)
     *  AOT_DRM_SURROUND = 146,  Virtual AOT for DRM Surround (ER-AAC-SCAL (+SBR) +MPS)
     *  AOT_DRM_USAC     = 147   Virtual AOT for DRM with USAC
     * NB decoder uses only AOT_DRM_AAC and puts SBR, PS in sub fields - what should we do with the encoder?
     */
    switch (AudioParam.eAudioMode) {
    case CAudioParam::AM_RESERVED:break;
    case CAudioParam::AM_MONO:
        if(AudioParam.eSBRFlag) {
            r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_DRM_SBR);
        }
        else {
            r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_AAC_LC); // OpenDigitalRadio version doesn't claim to support AOT_DRM_AAC
        }
        break;
    case CAudioParam::AM_P_STEREO:
        r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_DRM_MPEG_PS);
        break;
    case CAudioParam::AM_STEREO:
        r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_DRM_SBR);
        break;
    //case CAudioParam::AM_SURROUND:
        //r = aacEncoder_SetParam(hEncoder, AACENC_AOT, AOT_DRM_SURROUND);
    }
    if(r!=AACENC_OK) {
        if(r==AACENC_INVALID_CONFIG) {
            cerr << "invalid config setting DRM mode" << endl;
        }
        else {
            cerr << "error setting DRM mode" << hex << r << dec << endl;
        }
        return false;
    }
    switch (AudioParam.eAudioSamplRate) {
    case CAudioParam::AS_12KHZ:
        r = aacEncoder_SetParam(hEncoder, AACENC_SAMPLERATE, 12000);
        break;
    case CAudioParam::AS_24KHZ:
        r = aacEncoder_SetParam(hEncoder, AACENC_SAMPLERATE, 24000);
        break;
    case CAudioParam::AS_16KHZ:
    case CAudioParam::AS_32KHZ:
    case CAudioParam::AS_9_6KHZ:
    case CAudioParam::AS_19_2KHZ:
    case CAudioParam::AS_38_4KHZ:
    case CAudioParam::AS_48KHZ:
        ;
    }
    if(r!=AACENC_OK) {
        cerr << "error setting sample rate " << hex << r << dec << endl;
        return false;
    }
    switch (AudioParam.eAudioMode) {
    case CAudioParam::AM_MONO:
        r = aacEncoder_SetParam(hEncoder, AACENC_CHANNELMODE, MODE_1);
        break;
    case CAudioParam::AM_P_STEREO:
        r = aacEncoder_SetParam(hEncoder, AACENC_CHANNELMODE, MODE_2);
        break;
    case CAudioParam::AM_STEREO:
        r = aacEncoder_SetParam(hEncoder, AACENC_CHANNELMODE, MODE_2);
       break;
    case CAudioParam::AM_RESERVED:;
    //case CAudioParam::AM_SURROUND:
        //r = aacEncoder_SetParam(hEncoder, AACENC_CHANNELMODE, MODE_6_1); // TODO provide more options ES 201 980 6.4.3.10
    }
    if(r!=AACENC_OK) {
        cerr << "error setting channel mode " << hex << r << dec << endl;
        return false;
    }
    r = aacEncoder_SetParam(hEncoder, AACENC_TRANSMUX, TT_MP4_ADTS); // ADTS
    if(r!=AACENC_OK) {
        cerr << "error setting transport type " << hex << r << dec << endl;
        return false;
    }
    r = aacEncoder_SetParam(hEncoder, AACENC_BITRATE,  128000);
    if(r!=AACENC_OK) {
        cerr << "error setting bitrate " << hex << r << dec << endl;
        return false;
    }
    //r = aacEncoder_SetParam(hEncoder, AACENC_GRANULE_LENGTH, 960); // might let us set frameLength
    //if(r!=AACENC_OK) {
    //    cerr << "error setting frame length " << hex << r << dec << endl;
    //    return false;
   // }
    r = aacEncEncode(hEncoder, nullptr, nullptr, nullptr, nullptr);
    if(r!=AACENC_OK) {
        cerr << "error initialising encoder " << hex << r << dec << endl;
        return false;
    }
    AACENC_InfoStruct info;
    r = aacEncInfo(hEncoder, &info);
    if(r!=AACENC_OK) {
        cerr << "error getting encoder info " << hex << r << dec << endl;
        return false;
    }
    cerr << "maxOutBufBytes " << info.maxOutBufBytes << endl;
    cerr << "maxAncBytes " << info.maxAncBytes << endl;
    cerr << "inputChannels " << info.inputChannels << endl;
    cerr << "frameLength " << info.frameLength << endl;
    cerr << "maxAncBytes " << info.maxAncBytes << endl;
    lNumSampEncIn=info.frameLength * info.inputChannels;
    lMaxBytesEncOut=info.maxOutBufBytes; // TODO
    return true;
}

int
FdkAacCodec::Encode(CVector<_SAMPLE>& vecsEncInData, unsigned long lNumSampEncIn, CVector<uint8_t>& vecsEncOutData, unsigned long lMaxBytesEncOut)
{
    int bytesEncoded = 0;
    static INT_PCM inputBuffer[8*2048];
    static UCHAR outputBuffer[8192];

    static void* inBuffer[] = { inputBuffer };
    static INT inBufferIds[] = { IN_AUDIO_DATA };
    static INT inBufferSize[] = { sizeof(inputBuffer) };
    static INT inBufferElSize[] = { sizeof(INT_PCM) };
    static void* outBuffer[] = { outputBuffer };
    static INT outBufferIds[] = { OUT_BITSTREAM_DATA };
    static INT outBufferSize[] = { sizeof(outputBuffer) };
    static INT outBufferElSize[] = { sizeof(UCHAR) };

    AACENC_BufDesc inBufDesc;
    AACENC_BufDesc outBufDesc;

    inBufDesc.numBufs = sizeof(inBuffer)/sizeof(void*);
    inBufDesc.bufs = (void**)&inBuffer;
    inBufDesc.bufferIdentifiers = inBufferIds;
    inBufDesc.bufSizes = inBufferSize;
    inBufDesc.bufElSizes = inBufferElSize;

    outBufDesc.numBufs = sizeof(outBuffer)/sizeof(void*);
    outBufDesc.bufs = (void**)&outBuffer;
    outBufDesc.bufferIdentifiers = outBufferIds;
    outBufDesc.bufSizes = outBufferSize;
    outBufDesc.bufElSizes = outBufferElSize;

    AACENC_InArgs inargs;
    AACENC_OutArgs outargs;

    inargs.numInSamples = lNumSampEncIn;

    for (unsigned int i=0; i<lNumSampEncIn; i++)
       inputBuffer[i] = vecsEncInData[i];

    if (hEncoder != nullptr) {
      AACENC_ERROR err = aacEncEncode(hEncoder, &inBufDesc, &outBufDesc, &inargs, &outargs);
      if (err != AACENC_OK)
        cerr<<"FDK AAC Encoder error "<<err<<endl;
      bytesEncoded = outargs.numOutBytes;
      //cerr<<"encoded "<<outargs.numInSamples<<" samples and produced "<<bytesEncoded<<" bytes."<<endl;
      if (bytesEncoded > lMaxBytesEncOut) {
        cerr<<"Output buffer too small!"<<endl;
	return 0;
      }

      //cerr<<"Encoded audio: ";
      for (int i=0; i<bytesEncoded; i++) {
        //if (i<100 || i>bytesEncoded-100) cerr<<hex<<setw(2)<<setfill('0')<<int(outputBuffer[i]);
        //if (i==100) cerr<<" ... ";
        vecsEncOutData[i] = outputBuffer[i];
      }
      //cerr<<endl;
    }
    return bytesEncoded;
}

void
FdkAacCodec::EncClose()
{
    if (hEncoder != nullptr)
	{
        aacEncClose(&hEncoder);
        hEncoder = nullptr;
	}
}

void
FdkAacCodec::EncSetBitrate(int iBitRate)
{
    if (hEncoder != nullptr)
	{
        aacEncoder_SetParam(hEncoder, AACENC_BITRATE, UINT(iBitRate));
    }
}

void
FdkAacCodec::EncUpdate(CAudioParam&)
{
}
#else
bool FdkAacCodec::EncOpen(const CAudioParam&, unsigned long&, unsigned long&)
{
    return false;
}

int FdkAacCodec::Encode(CVector<_SAMPLE>&, unsigned long,
                        CVector<uint8_t>&, unsigned long)
{
    return 0;
}

void FdkAacCodec::EncClose()
{
    hEncoder = nullptr;
}

void FdkAacCodec::EncSetBitrate(int)
{
}

void FdkAacCodec::EncUpdate(CAudioParam&)
{
}
#endif

string
FdkAacCodec::fileName(const CParameter& Parameters) const
{
#ifdef DREAM_EMBEDDED_MINIMAL
    (void)Parameters;
    return "";
#else
    // Store AAC-data in file
    stringstream ss;
    ss << "aac_";

    const CAudioParam& audioParam = Parameters.Service[unsigned(Parameters.GetCurSelAudioService())].AudioParam;

//    Parameters.Lock(); // TODO CAudioSourceDecoder::InitInternal() already have the lock
    if (audioParam.eAudioSamplRate == CAudioParam::AS_12KHZ)
    {
        ss << "12kHz_";
    }
    else
        ss << "24kHz_";

    switch (audioParam.eAudioMode)
    {
    case CAudioParam::AM_MONO:
        ss << "mono";
        break;

    case CAudioParam::AM_P_STEREO:
        ss << "pstereo";
        break;

    case CAudioParam::AM_STEREO:
        ss << "stereo";
        break;
    case CAudioParam::AM_RESERVED:;
    }

    if (audioParam.eSBRFlag == CAudioParam::SB_USED)
    {
        ss << "_sbr";
    }
    ss << ".dat";

    return ss.str();
#endif
}
