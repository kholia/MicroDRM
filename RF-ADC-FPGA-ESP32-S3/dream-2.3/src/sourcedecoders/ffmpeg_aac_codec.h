/******************************************************************************\
 * FFmpeg xHE-AAC adapter for Dream host qualification.
 *
 * The normal adapter is also used by the Cortex-M7 qualification target.  Its
 * MCU path returns one reusable interleaved S16 buffer and never allocates in
 * the per-access-unit PCM copy.
\******************************************************************************/

#ifndef FFMPEG_AAC_CODEC_H_
#define FFMPEG_AAC_CODEC_H_

#include "AudioCodec.h"
#include "fdk_pcm_limiter_float.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;

class FfmpegAacCodec : public CAudioCodec
{
public:
    FfmpegAacCodec();
    ~FfmpegAacCodec() override;

    std::string DecGetVersion() override;
    bool CanDecode(CAudioParam::EAudCod coding) override;
    bool DecOpen(const CAudioParam& audioParam, int& audioSampleRate) override;
    EDecError Decode(const std::vector<uint8_t>& audioFrame,
                     uint8_t aacCrcBits,
                     CVector<_REAL>& left,
                     CVector<_REAL>& right) override;
    void DecNotifyDiscontinuity() override;
#ifdef DREAM_CH32H417
    EDecError DecodeInterleavedS16(
        const std::vector<uint8_t>& audioFrame, uint8_t aacCrcBits,
        const int16_t*& pcm, int& frames, int& channels) override;
#endif
    void DecClose() override;
    void DecUpdate(CAudioParam& audioParam) override;

    std::string EncGetVersion() override;
    bool CanEncode(CAudioParam::EAudCod coding) override;
    bool EncOpen(const CAudioParam& audioParam,
                 unsigned long& inputSamples,
                 unsigned long& maxOutputBytes) override;
    int Encode(CVector<_SAMPLE>& input, unsigned long inputSamples,
               CVector<uint8_t>& output, unsigned long maxOutputBytes) override;
    void EncClose() override;
    void EncSetBitrate(int bitrate) override;
    void EncUpdate(CAudioParam& audioParam) override;
    std::string fileName(const CParameter& parameters) const override;

private:
#ifdef DREAM_FFMPEG_MCU
    EDecError EmitConcealment(const int16_t*& pcm, int& frames,
                              int& channels);
#endif

    AVCodecContext* context;
    AVPacket* packet;
    AVFrame* frame;
    uint64_t decodedAccessUnits;
    uint64_t decodeErrors;
    uint64_t transportDiscontinuities;
    uint64_t quarantinedAccessUnits;
    std::vector<uint8_t> decoderConfig;
#ifdef DREAM_FFMPEG_MCU
    /* DRM's complete logical-frame payload is only a few hundred bytes; the
       xHE bit-reservoir bound still keeps one AU well below 2 KiB.  A 4 KiB
       lifetime AVPacket occasionally failed after acquisition fragmented the
       small general heap, preventing the decoder from opening at all. */
    static const int kPacketCapacity = 2048;
    int lastPcmFrames;
#endif
};

#endif
