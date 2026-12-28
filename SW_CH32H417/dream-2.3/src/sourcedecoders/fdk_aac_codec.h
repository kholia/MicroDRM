/******************************************************************************\
 *
 * Copyright (c) 2013
 *
 * Author(s):
 *  David Flamand
 *
 * Description:
 *  See aac_codec.cpp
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

#ifndef FDK_AAC_CODEC_H_
#define FDK_AAC_CODEC_H_

#include "AudioCodec.h"
#ifdef DREAM_FDK_DECODER_ONLY
#include <aacdecoder_lib.h>
/* The MCU component deliberately omits the encoder modules.  Keep the class
   ABI intact without making the receiver pull in their public headers. */
using HANDLE_AACENCODER = void*;
#else
# if __has_include(<fdk-aac/aacdecoder_lib.h>)
#  include <fdk-aac/aacdecoder_lib.h>
#  include <fdk-aac/aacenc_lib.h>
# else
#  include <aacdecoder_lib.h>
#  include <aacenc_lib.h>
# endif
#endif

class FdkAacCodec : public CAudioCodec
{
public:
    FdkAacCodec();
    virtual ~FdkAacCodec();
	/* Decoder */
	virtual std::string DecGetVersion();
	virtual bool CanDecode(CAudioParam::EAudCod eAudioCoding);
    virtual bool DecOpen(const CAudioParam& AudioParam, int& iAudioSampleRate);
    virtual EDecError Decode(const std::vector<uint8_t>& audio_frame, uint8_t aac_crc_bits, CVector<_REAL>& left,  CVector<_REAL>& right);
#ifdef DREAM_CH32H417
    virtual EDecError DecodeInterleavedS16(
        const std::vector<uint8_t>& audio_frame, uint8_t aac_crc_bits,
        const int16_t*& pcm, int& frames, int& channels);
#endif
    virtual void DecClose();
	virtual void DecUpdate(CAudioParam& AudioParam);
    /* Encoder */
	virtual std::string EncGetVersion();
	virtual bool CanEncode(CAudioParam::EAudCod eAudioCoding);
    virtual bool EncOpen(const CAudioParam& AudioParam, unsigned long& lNumSampEncIn, unsigned long& lMaxBytesEncOut);
    virtual int Encode(CVector<_SAMPLE>&, unsigned long, CVector<uint8_t>&, unsigned long);
    virtual void EncClose();
	virtual void EncSetBitrate(int iBitRate);
	virtual void EncUpdate(CAudioParam& AudioParam);
    virtual void resetFile(std::string) {}
    virtual std::string fileName(const CParameter& Parameters) const;
protected:
#ifdef ESP_PLATFORM
    void ProfileLogMaybe(const CStreamInfo* info);
    uint64_t profileFillUs;
    uint64_t profileDecodeUs;
    uint64_t profileCopyUs;
    uint32_t profileCalls;
    uint32_t profileGood;
    uint32_t profileErrors;
#endif
    HANDLE_AACDECODER hDecoder;
    HANDLE_AACENCODER hEncoder;
    bool bUsac;
#ifdef DREAM_CH32H417
    /* One aligned allocation is both 32-bit Core5 scratch and final 16-bit
       PCM. Only the first 4096 elements contain stereo output. */
    static const int kDecodeCapacity = 2 * 2 * 2048;
    int16_t* decode_buf;
#else
    int16_t decode_buf[13840];
#endif
};

#endif // FDK_AAC_CODEC_H_
