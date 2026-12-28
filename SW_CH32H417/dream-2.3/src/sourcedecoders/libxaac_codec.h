/******************************************************************************\
 * libxaac xHE-AAC adapter for Dream.
 *
 * The C decoder wrapper is shared with the ESP32-P4 pilot. Dream supplies the
 * USAC AudioSpecificConfig from SDC type 9 and one complete access unit per
 * Decode() call after MSC super-frame assembly.
\******************************************************************************/

#ifndef LIBXAAC_CODEC_H_
#define LIBXAAC_CODEC_H_

#include "AudioCodec.h"
#include "xheaac_decoder.h"

class LibxaacCodec : public CAudioCodec
{
public:
    LibxaacCodec();
    ~LibxaacCodec() override;

    std::string DecGetVersion() override;
    bool CanDecode(CAudioParam::EAudCod coding) override;
    bool DecOpen(const CAudioParam& audioParam, int& audioSampleRate) override;
    EDecError Decode(const std::vector<uint8_t>& audioFrame,
                     uint8_t aacCrcBits,
                     CVector<_REAL>& left,
                     CVector<_REAL>& right) override;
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
    bool ReopenAfterFatalError();

    xhe_decoder decoder;
    bool opened;
    uint32_t configuredSampleRate;
    uint32_t declaredSampleRateHz;
    uint32_t configuredChannels;
    uint32_t consecutiveDecodeErrors;
    std::vector<uint8_t> drmConfig;
};

#endif
