/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 * Volker Fischer, Ollie Haffenden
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

#ifndef AUDIOSOURCEDECODER_H
#define AUDIOSOURCEDECODER_H

#include "../GlobalDefinitions.h"
#include "../Parameter.h"
#include "../util/Modul.h"
#include "../util/CRC.h"
#include "../datadecoding/DataDecoder.h"
#include "../TextMessage.h"
#include "../resample/Resample.h"
#include "../util/Utilities.h"
#include "AudioCodec.h"
#include "../MSC/audiosuperframe.h"

#ifdef DREAM_CH32H417
# include "dream_ch32_pcm_filter.h"
/* Both MCU codecs publish completed PCM prefixes before the next access unit
 * would overflow this bank.  16,384 stereo samples cover the largest xHE
 * access unit after rate conversion with runway for ordinary batching. The
 * full 400 ms logical-frame bank is unnecessary. */
# ifndef DREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES
#  define DREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES 16384
# endif
#endif
#ifndef DREAM_EMBEDDED_MINIMAL
#include "reverb.h"
#endif

#ifdef HAVE_SPEEX
# include "../resample/speexresampler.h"
#else
# include "../resample/caudioresample.h"
#endif

/* Classes ********************************************************************/

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
struct AudioAsyncState;
#endif

class CAudioSourceDecoder : public CReceiverModul<_BINARY, _SAMPLE>
{
public:
    CAudioSourceDecoder();

    virtual ~CAudioSourceDecoder();

    bool CanDecode(CAudioParam::EAudCod eAudCod) {
        switch (eAudCod)
        {
        case CAudioParam::AC_NONE: return true;
        case CAudioParam::AC_AAC:  return bCanDecodeAAC;
        case CAudioParam::AC_OPUS: return bCanDecodeOPUS;
        case CAudioParam::AC_xHE_AAC: return bCanDecodexHE_AAC;
        default: return false;
        }
        return false;
    }
    int GetNumCorDecAudio();
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    void BeginProcessCycle() { directAudioUsed = false; }
    void NotifyInputOverrun() { directInputGap = true; }
    bool DeferInputFrame(CSingleBuffer<_BINARY>& input);
    void ClearDeferredInput();
    bool ProcessData(CParameter&, CBuffer<_BINARY>&, CBuffer<_SAMPLE>&) override;
#endif
#ifdef DREAM_CH32H417
    /* Synchronously destroy every codec allocation before the acquisition
       phase borrows FDK's bulk SRAM. */
    void PrepareForAcquisition();
#endif
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    /* Wait until every queued superframe has reached the PCM sink. */
    void FlushAsyncAudio();
    int DrainAsyncAudio(CVectorEx<_SAMPLE>* output);
#endif
#ifdef DREAM_EMBEDDED_MINIMAL
    void SetReverbEffect(bool) {}
    bool GetReverbEffect() { return false; }
#else
    void SetReverbEffect(const bool bNER) {
        bUseReverbEffect = bNER;
    }
    bool GetReverbEffect() {
        return bUseReverbEffect;
    }
#endif

    bool bWriteToFile;

protected:

    /* General */
    bool DoNotProcessData;
    bool DoNotProcessAudDecoder;
    int iNumCorDecAudio;

    /* Text message */
    bool bTextMessageUsed;
    CTextMessageDecoder TextMessage;
    CVector<_BINARY> vecbiTextMessBuf;

    /* Resampling */
    int inputSampleRate, outputSampleRate;

#ifdef HAVE_SPEEX
    SpeexResampler ResampleObjL;
    SpeexResampler ResampleObjR;
#else
    CAudioResample ResampleObjL;
    CAudioResample ResampleObjR;
#endif

    CVector<_REAL> vecTempResBufInLeft;
    CVector<_REAL> vecTempResBufInRight;
    CVector<_REAL> vecTempResBufOutCurLeft;
    CVector<_REAL> vecTempResBufOutCurRight;
#ifdef DREAM_CH32H417
    /* State for the allocation-free rational-rate S16 interpolator. */
    std::vector<uint8_t> directEncodedFrame;
    int32_t directPcmPrevious[2];
    uint32_t directPcmPhase;
    int directPcmInputRate;
    int directPcmPreviousChannels;
    bool directPcmPrimed;
    DreamCh32PcmFilter directPcmFilter;
# ifdef DREAM_XHE_CODEC_FFMPEG
    bool directPcmRecoveryFadeIn;
    bool directAudioUsed;
    bool directGoodValues;
    bool directInputGap;
    unsigned directNextFrame;
    unsigned directFrameCount;
# ifdef DREAM_CH32_ASYNC_DAC_AUDIO
    static constexpr unsigned kDeferredAudioFrames = 3;
# else
    static constexpr unsigned kDeferredAudioFrames = 1;
# endif
    CSingleBuffer<_BINARY> directDeferredInput[kDeferredAudioFrames];
    unsigned directDeferredHead = 0;
    unsigned directDeferredCount = 0;
# endif
#endif

    /* Drop-out masking (reverberation) */
#ifndef DREAM_EMBEDDED_MINIMAL
    bool bAudioWasOK;
    bool bUseReverbEffect;
#endif

    AudioSuperFrame* pAudioSuperFrame;

    CAudioParam::EAudCod eAudioCoding;
    CAudioCodec* codec;
    int iBadBlockCount;
    std::string audiodecoder;
    bool bCanDecodeAAC;
    bool bCanDecodeOPUS;
    bool bCanDecodexHE_AAC;

    virtual void InitInternal(CParameter& Parameters);
    virtual void ProcessDataInternal(CParameter& Parameters);
    void CloseDecoder();
#ifndef DREAM_EMBEDDED_MINIMAL
    Reverb reverb;
#endif
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    AudioAsyncState* asyncAudio;
    friend struct AudioAsyncState;
#endif
};

#endif // AUDIOSOURCEDECODER_H
