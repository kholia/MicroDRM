/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001-2005
 *
 * Author(s):
 *	Volker Fischer, Andrew Murphy, Julian Cable
 *
 * Description:
 *	DRM-receiver
 * The hand over of data is done via an intermediate-buffer. The calling
 * convention is always "input-buffer, output-buffer". Additionally, the
 * DRM-parameters are fed to the function.
 *
 * 11/21/2005 Andrew Murphy, BBC Research & Development, 2005
 *	- Additions to include AMSS demodulation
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

#include "DrmReceiver.h"
#ifdef DREAM_ESP32
#include "dream_esp32.h"
#endif
#include "util/Settings.h"
/*#include "util/Utilities.h"*/
#include "util/FileTyper.h"
#include <cstdlib>
#include <cstring>
#ifdef DREAM_EMBEDDED_MINIMAL
#include "dream_embedded_null_stream.h"
#endif
#ifdef _WIN32
  #include "darkmode.h"
#endif
#include "tuner.h"
#ifdef DREAM_CH32H417
#include "dream_ch32_overlay.h"
extern "C" int dream_ch32_fec_ready(unsigned channel) __attribute__((weak));
extern "C" int dream_ch32_audio_decode_ready(void) __attribute__((weak));
#endif

#if defined(DREAM_ESP32) && defined(ESP_PLATFORM)
#include "dream_esp32_profile.h"
#include "esp_timer.h"
#define DREAM_PROFILE_START(stage, name) const int64_t name = esp_timer_get_time()
#define DREAM_PROFILE_END(stage, name) \
    dream_esp32_profile_add(stage, esp_timer_get_time() - name)
#elif defined(DREAM_CH32H417)
#include "dream_esp32_profile.h"
/* The live ADC ISR snapshots the interrupted receiver stage on an overrun.
   A weak symbol keeps native/offline receiver builds independent of IO. */
extern "C" volatile uint32_t dream_ch32_rx_stage __attribute__((weak));
#define DREAM_PROFILE_START(stage, name) \
    const uint32_t name##_previous_stage = \
        &dream_ch32_rx_stage ? dream_ch32_rx_stage : 0u; \
    if (&dream_ch32_rx_stage) dream_ch32_rx_stage = (stage) + 1u; \
    const dream_profile_sample name = dream_profile_now()
#define DREAM_PROFILE_END(stage, name) do { \
    dream_profile_commit(stage, name); \
    if (&dream_ch32_rx_stage) dream_ch32_rx_stage = name##_previous_stage; \
    } while (0)
#else
#define DREAM_PROFILE_START(stage, name)
#define DREAM_PROFILE_END(stage, name)
#endif

#ifdef QT_MULTIMEDIA_LIB
# include <QAudioDeviceInfo>
#endif
#ifdef HAVE_LIBHAMLIB
# ifdef QT_CORE_LIB // TODO should not have dependency to qt here
/*#  include "util-QT/Rig.h"*/
# endif
#endif
#if 0
#include <fcd.h>
#endif
const int
CDRMReceiver::MAX_UNLOCKED_COUNT = 2;

#ifdef DREAM_CH32H417
namespace {
# ifndef __APPLE__
#  if defined(DREAM_CH32_CODEC_ITCM)
__attribute__((section(".ffmpeg_audio_workspace_dtcm"), aligned(32)))
#  elif defined(DREAM_XHE_CODEC_FFMPEG)
__attribute__((section(".ffmpeg_audio_workspace"), aligned(32)))
#  else
__attribute__((section(".audio_workspace"), aligned(32)))
#  endif
# else
alignas(32)
# endif
_SAMPLE gAudioTransferStorage[DREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES];

dream_embedded_msc_debug_stats gMscDebugStats = {};
}

extern "C" {
uint32_t dream_ch32_audio_input_overruns = 0;
}

extern "C" void dream_embedded_msc_debug_snapshot(
    dream_embedded_msc_debug_stats* stats)
{
    if (stats != nullptr)
        *stats = gMscDebugStats;
}
#elif defined(DREAM_ESP32)
extern "C" void dream_embedded_msc_debug_snapshot(
    dream_embedded_msc_debug_stats* stats)
{
    if (stats != nullptr)
        *stats = {};
}
#endif

/* Implementation *************************************************************/
CDRMReceiver::CDRMReceiver(CSettings* nPsettings) : CDRMTransceiver(),
    ReceiveData(), WriteData(),
    FreqSyncAcq(),
    ChannelEstimation(),
    UtilizeFACData(), UtilizeSDCData(), MSCDemultiplexer(),
    AudioSourceDecoder(),
#ifdef DREAM_EMBEDDED_NO_RSCI
    upstreamRSCI(), pUpstreamRSCI(&upstreamRSCI),
#else
    pUpstreamRSCI(new CUpstreamDI()),
#endif
    DecodeRSIMDI(), downstreamRSCI(),
    RSIPacketBuf(),
    MSCDecBuf(MAX_NUM_STREAMS), MSCUseBuf(MAX_NUM_STREAMS),
    MSCSendBuf(MAX_NUM_STREAMS), iAcquRestartCnt(0),
    iAcquDetecCnt(0), iGoodSignCnt(0), eReceiverMode(RM_DRM),
    eNewReceiverMode(RM_DRM), bExternalOFDM(false),
    bExternalEqualized(false),
    iAudioStreamID(STREAM_ID_NOT_USED),
    iDataStreamID(STREAM_ID_NOT_USED),
    rInitResampleOffset((_REAL) 0.0),
#ifndef DREAM_EMBEDDED_DRM_ONLY
    iBwAM(10000), iBwLSB(5000), iBwUSB(5000), iBwCW(150), iBwFM(6000),
#endif
    time_keeper(0),
    pTuner(nullptr), pRig(nullptr),
    PlotManager(), iPrevSigSampleRate(0), Parameters(), pSettings(nPsettings)
{
#ifdef DREAM_CH32H417
    AudSoDecBuf.AttachStorage(gAudioTransferStorage,
                              DREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES);
#endif
    Parameters.SetReceiver(this);
    downstreamRSCI.SetReceiver(this);
    PlotManager.SetReceiver(this);
#ifdef HAVE_LIBGPS
    Parameters.gps_data.gps_fd = -1;
#endif

}

bool CDRMReceiver::ConfigureExternalOFDM(int robustnessMode,
                                        int spectrumOccupancy)
{
    if (robustnessMode < RM_ROBUSTNESS_MODE_A ||
        robustnessMode > RM_ROBUSTNESS_MODE_D ||
        spectrumOccupancy < SO_0 || spectrumOccupancy > SO_5)
        return false;

    const ERobMode mode = static_cast<ERobMode>(robustnessMode);
    const ESpecOcc occupancy = static_cast<ESpecOcc>(spectrumOccupancy);
    const bool changed = !bExternalOFDM || bExternalEqualized ||
                         Parameters.GetWaveMode() != mode ||
                         Parameters.GetSpectrumOccup() != occupancy;
    bExternalOFDM = true;
    bExternalEqualized = false;
    if (changed)
    {
        Parameters.Lock();
        Parameters.InitCellMapTable(mode, occupancy);
        Parameters.Unlock();
        InitsForWaveMode();
        InitsForSpectrumOccup();
        OFDMDemodBuf.Init(Parameters.CellMappingTable.iNumCarrier);
        OFDMDemodBuf.Clear();
    }
    return true;
}

bool CDRMReceiver::ConfigureExternalEqualized(int robustnessMode,
                                              int spectrumOccupancy)
{
    if (robustnessMode < RM_ROBUSTNESS_MODE_A ||
        robustnessMode > RM_ROBUSTNESS_MODE_D ||
        spectrumOccupancy < SO_0 || spectrumOccupancy > SO_5)
        return false;

    const ERobMode mode = static_cast<ERobMode>(robustnessMode);
    const ESpecOcc occupancy = static_cast<ESpecOcc>(spectrumOccupancy);
    const bool changed = !bExternalOFDM || !bExternalEqualized ||
                         Parameters.GetWaveMode() != mode ||
                         Parameters.GetSpectrumOccup() != occupancy;
    bExternalOFDM = true;
    bExternalEqualized = true;
    if (changed)
    {
        Parameters.Lock();
        Parameters.InitCellMapTable(mode, occupancy);
        Parameters.Unlock();
        InitsForWaveMode();
        InitsForSpectrumOccup();
        ChanEstBuf.Init(Parameters.CellMappingTable.iNumCarrier);
        ChanEstBuf.Clear();
    }
    return true;
}

bool CDRMReceiver::PushExternalOFDMSymbol(const int16_t* interleavedIQ,
                                          int carrierCount,
                                          int timeCorrection)
{
    if (!bExternalOFDM || interleavedIQ == nullptr || carrierCount <= 0 ||
        carrierCount != Parameters.CellMappingTable.iNumCarrier)
        return false;

    /* A single-buffer transport deliberately applies backpressure.  Silently
       replacing an unconsumed symbol would destroy the interleaver state. */
    if (OFDMDemodBuf.GetFillLevel() != 0)
        return false;
    CVectorEx<_COMPLEX>* symbol = OFDMDemodBuf.QueryWriteBuffer();
    for (int i = 0; i < carrierCount; ++i)
        (*symbol)[i] = _COMPLEX(static_cast<_REAL>(interleavedIQ[2 * i]),
                               static_cast<_REAL>(interleavedIQ[2 * i + 1]));
    symbol->GetExData().iCurTimeCorr = timeCorrection;
    symbol->GetExData().iSymbolID = 0;
    symbol->GetExData().bSymbolIDHasChanged = false;
    OFDMDemodBuf.Put(carrierCount);
    return true;
}

bool CDRMReceiver::PushExternalEqualizedCells(const float* interleavedCells,
                                              int cellCount, int symbolID)
{
    if (!bExternalOFDM || !bExternalEqualized ||
        interleavedCells == nullptr || cellCount <= 0 ||
        cellCount != Parameters.CellMappingTable.iNumCarrier)
        return false;

    if (ChanEstBuf.GetFillLevel() != 0)
        return false;
    CVectorEx<CEquSig>* cells = ChanEstBuf.QueryWriteBuffer();
    for (int i = 0; i < cellCount; ++i)
    {
        const float* input = interleavedCells + 3 * i;
        (*cells)[i] = CEquSig(_COMPLEX(static_cast<_REAL>(input[0]),
                                      static_cast<_REAL>(input[1])),
                             static_cast<_REAL>(input[2]));
    }
    cells->GetExData().iSymbolID = symbolID;
    cells->GetExData().bSymbolIDHasChanged = false;
    cells->GetExData().iCurTimeCorr = 0;
    ChanEstBuf.Put(cellCount);
    return true;
}

CDRMReceiver::~CDRMReceiver()
{
#ifndef DREAM_EMBEDDED_NO_RSCI
    delete pUpstreamRSCI;
#endif
}

void
CDRMReceiver::SetReceiverMode(ERecMode eNewMode)
{
#ifdef DREAM_EMBEDDED_DRM_ONLY
    /* This image has no analog demodulator object graph. */
    if (eNewMode != RM_DRM && eNewMode != RM_NONE)
        eNewMode = RM_DRM;
#endif
    cerr<<"New receiver mode: " << eNewMode<<endl;
    if (eReceiverMode!=eNewMode || eNewReceiverMode != RM_NONE)
        eNewReceiverMode = eNewMode;
}

#ifndef DREAM_EMBEDDED_DRM_ONLY
void
CDRMReceiver::SetAMDemodType(EDemodType eNew)
{
    AMDemodulation.SetDemodType(eNew);
    switch (eNew)
    {
    case DT_AM:
        AMDemodulation.SetFilterBW(iBwAM);
        break;

    case DT_LSB:
        AMDemodulation.SetFilterBW(iBwLSB);
        break;

    case DT_USB:
        AMDemodulation.SetFilterBW(iBwUSB);
        break;

    case DT_CW:
        AMDemodulation.SetFilterBW(iBwCW);
        break;

    case DT_FM:
        AMDemodulation.SetFilterBW(iBwFM);
        break;
    }
}

void
CDRMReceiver::SetAMFilterBW(int value)
{
    /* Store filter bandwidth for this demodulation type */
    switch (AMDemodulation.GetDemodType())
    {
    case DT_AM:
        iBwAM = value;
        break;

    case DT_LSB:
        iBwLSB = value;
        break;

    case DT_USB:
        iBwUSB = value;
        break;

    case DT_CW:
        iBwCW = value;
        break;

    case DT_FM:
        iBwFM = value;
        break;
    }
    AMDemodulation.SetFilterBW(value);
}
#endif

void
CDRMReceiver::SetInputDevice(string s)
{
    ReceiveData.Stop();
    ReceiveData.ClearInputData();
    /* Get a fresh CUpstreamDI interface */
    if (pUpstreamRSCI->GetInEnabled())
    {
        delete pUpstreamRSCI;
        pUpstreamRSCI = new CUpstreamDI();
    }
    string device = s;
    FileTyper::type t = FileTyper::resolve(device);
    if (t == FileTyper::unrecognised) {
        vector<string> names;
        vector<string> descriptions;
        string def;
        ReceiveData.Enumerate(names, descriptions, def);
        if (names.size() > 0) {
            if (device == "" || device == "default") {
                device = def;
                t = FileTyper::pcm;
            }
            else {
                for (unsigned i = 0; i<names.size(); i++) {
                    cerr << names[i] << endl;
                    if (device == names[i]) {
                        t = FileTyper::pcm;
                        break;
                    }
                }
            }
        }
    }
    switch(t) {
    case FileTyper::pcm:
    {
        /* SetSyncInput to false, can be modified by pUpstreamRSCI */
#ifndef DREAM_EMBEDDED_MINIMAL
        InputResample.SetSyncInput(false);
#endif
        SyncUsingPil.SetSyncInput(false);
        TimeSync.SetSyncInput(false);
        ReceiveData.SetSoundInterface(device); // audio input
        CTuner *pSoundInTuner = ReceiveData.GetTuner();
#ifndef DREAM_EMBEDDED_MINIMAL
        fprintf(stderr, "Read pTuner = %p\n", static_cast<void*>(pSoundInTuner));
#endif
        if (pSoundInTuner) // sound in interface can be tuned (i.e. it's an SDR)
            pTuner = pSoundInTuner;
        else // sound-in interface can't be tuned. Send frequency changes to Hamlib instead (if present)
            pTuner = pRig;

        if (pTuner)
        {
            pTuner->LoadSettings(*pSettings);
        }
        break;
    }
    case FileTyper::unrecognised: // includes rsi network
    case FileTyper::pcap:
    case FileTyper::file_framing:
    case FileTyper::raw_af:
    case FileTyper::raw_pft:
        pUpstreamRSCI->SetOrigin(device);
    }
}

void
CDRMReceiver::SetOutputDevice(string device)
{
    WriteData.SetSoundInterface(device);
    WriteData.Init(Parameters);
}

void CDRMReceiver::EnumerateInputs(vector<string>& names, vector<string>& descriptions, string& defaultInput)
{
    ReceiveData.Enumerate(names, descriptions, defaultInput);
}

void CDRMReceiver::EnumerateOutputs(vector<string>& names, vector<string>& descriptions, string& defaultOutput)
{
    WriteData.Enumerate(names, descriptions, defaultOutput);
}

void
CDRMReceiver::DemodulateDRM(bool& bEnoughData)
{
    if (!bExternalOFDM)
    {
#ifndef DREAM_EMBEDDED_MINIMAL
    /* Resample input DRM-stream -------------------------------- */
    DREAM_PROFILE_START(DREAM_PROFILE_INPUT_RESAMPLE, input_resample_started);
    if (InputResample.ProcessData(Parameters, DemodDataBuf, InpResBuf))
    {
        bEnoughData = true;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_INPUT_RESAMPLE, input_resample_started);
#endif

    /* Frequency synchronization acquisition -------------------- */
    DREAM_PROFILE_START(DREAM_PROFILE_FREQ_SYNC, freq_sync_started);
#ifdef DREAM_EMBEDDED_MINIMAL
    if (FreqSyncAcq.ProcessData(Parameters, DemodDataBuf, FreqSyncAcqBuf))
#else
    if (FreqSyncAcq.ProcessData(Parameters, InpResBuf, FreqSyncAcqBuf))
#endif
    {
        bEnoughData = true;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_FREQ_SYNC, freq_sync_started);

    /* Time synchronization ------------------------------------- */
    DREAM_PROFILE_START(DREAM_PROFILE_TIME_SYNC, time_sync_started);
    if (TimeSync.ProcessData(Parameters, FreqSyncAcqBuf, TimeSyncBuf))
    {
        bEnoughData = true;
        /* Use count of OFDM-symbols for detecting
         * aquisition state for acquisition detection
         * only if no signal was decoded before */
        if (Parameters.eAcquiState == AS_NO_SIGNAL)
        {
            /* Increment symbol counter and check if bound is reached */
            iAcquDetecCnt++;

            if (iAcquDetecCnt > NUM_OFDMSYM_U_ACQ_WITHOUT)
                SetInStartMode();
        }
    }
    DREAM_PROFILE_END(DREAM_PROFILE_TIME_SYNC, time_sync_started);

    /* OFDM-demodulation ---------------------------------------- */
    DREAM_PROFILE_START(DREAM_PROFILE_OFDM_FFT, ofdm_fft_started);
    if (OFDMDemodulation.
            ProcessData(Parameters, TimeSyncBuf, OFDMDemodBuf))
    {
        bEnoughData = true;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_OFDM_FFT, ofdm_fft_started);
    }

    if (!bExternalEqualized)
    {
    /* Synchronization in the frequency domain (using pilots) --- */
    DREAM_PROFILE_START(DREAM_PROFILE_PILOT_SYNC, pilot_sync_started);
    if (SyncUsingPil.
            ProcessData(Parameters, OFDMDemodBuf, SyncUsingPilBuf))
    {
        bEnoughData = true;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_PILOT_SYNC, pilot_sync_started);

    /* Channel estimation and equalisation ---------------------- */
    DREAM_PROFILE_START(DREAM_PROFILE_CHANNEL_ESTIMATION, channel_estimation_started);
    if (ChannelEstimation.
            ProcessData(Parameters, SyncUsingPilBuf, ChanEstBuf))
    {
        bEnoughData = true;

        /* If this module has finished, all synchronization units
           have also finished their OFDM symbol based estimates.
           Update synchronization parameters histories */
#ifndef DREAM_ESP32
        /* Histories only feed desktop plots and cost a copy on each symbol. */
        PlotManager.UpdateParamHistories(eReceiverState);
#endif
    }
    DREAM_PROFILE_END(DREAM_PROFILE_CHANNEL_ESTIMATION,
                      channel_estimation_started);
    }

    /* Demapping of the MSC, FAC, SDC and pilots off the carriers */
    DREAM_PROFILE_START(DREAM_PROFILE_CELL_DEMAP, cell_demap_started);
#ifdef DREAM_STREAMING_MSC
    if (OFDMCellDemapping.ProcessData(Parameters, ChanEstBuf,
			SymbDeinterleaver, DeintlBuf,
			FACCarDemapBuf, SDCCarDemapBuf))
#else
    if (OFDMCellDemapping.ProcessData(Parameters, ChanEstBuf,
			MSCCarDemapBuf, FACCarDemapBuf, SDCCarDemapBuf))
#endif
    {
        bEnoughData = true;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_CELL_DEMAP, cell_demap_started);

}

void
CDRMReceiver::DecodeDRM(bool& bEnoughData, bool& bFrameToSend)
{
#ifdef DREAM_CH32H417
    /* FAC carries the current frame ID, which the demapper needs before
       starting the next frame. An owned FIFO does not make it safe to defer
       a complete FAC block beyond that deadline. A completed borrowed MSC
       row likewise must be consumed before another symbol is demapped. */
    if (dream_ch32_fec_ready && !dream_ch32_fec_ready(0)
        && FACCarDemapBuf.GetFillLevel() < NUM_FAC_CELLS
#ifdef DREAM_STREAMING_MSC
        && DeintlBuf.GetFillLevel() == 0
#endif
       )
        return;
#endif
    /* FAC ------------------------------------------------------ */
    if (FACMLCDecoder.ProcessData(Parameters, FACCarDemapBuf, FACDecBuf))
    {
        bEnoughData = true;
        bFrameToSend = true;
    }

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
    /* FAC is the acquisition oracle.  Do not instantiate the much larger SDC
       and MSC graph while it still says "no signal".  DetectAcquiFAC() only
       promotes this state after two successive good FAC CRCs, so random noise
       cannot create the payload decoder's working set. */
    if (Parameters.eAcquiState == AS_NO_SIGNAL)
        return;
#endif
#ifdef DREAM_CH32H417
    if (dream_ch32_fec_ready && !dream_ch32_fec_ready(1)
#ifdef DREAM_STREAMING_MSC
        && DeintlBuf.GetFillLevel() == 0
#endif
       )
        return;
#endif
    /* SDC ------------------------------------------------------ */
    if (SDCMLCDecoder.ProcessData(Parameters, SDCCarDemapBuf, SDCDecBuf))
    {
        bEnoughData = true;
    }

#ifdef DREAM_CH32H417
    /* SDC is small enough to run while acquisition is winding down, and is
       needed to preserve service/Journaline discovery.  The much larger MSC
       graph must wait until coarse-frequency storage has returned the shared
       SRAM. Drop its pre-lock cells instead of growing the compact FIFO. */
    if (dream_ch32_acquisition_overlay_active())
    {
		SymbDeinterleaver.ResetStreaming();
        return;
    }
#endif

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
    if (!OFDMCellDemapping.PayloadEnabled())
        return;
#endif

    /* MSC ------------------------------------------------------ */

    /* Symbol de-interleaver */
#ifndef DREAM_STREAMING_MSC
    DREAM_PROFILE_START(DREAM_PROFILE_MSC_INTERLEAVER, msc_intl_started);
    if (SymbDeinterleaver.ProcessData(Parameters, MSCCarDemapBuf, DeintlBuf))
    {
        bEnoughData = true;
#ifdef DREAM_CH32H417
        ++gMscDebugStats.deinterleaver_blocks;
#endif
    }
    DREAM_PROFILE_END(DREAM_PROFILE_MSC_INTERLEAVER, msc_intl_started);
#endif

    /* MLC decoder */
#ifdef DREAM_CH32H417
    /* A complete streaming MSC block is a borrowed deinterleaver row. It
       must be decoded before the next input symbol can reuse that row;
       deferring it makes PrepareStreaming discard data and lose alignment.
       The IQ ring absorbs this atomic FEC burst. With no completed block,
       graph initialization can still wait for RF headroom. */
    if (dream_ch32_fec_ready && !dream_ch32_fec_ready(2)
#ifdef DREAM_STREAMING_MSC
        && DeintlBuf.GetFillLevel() == 0
#endif
       )
        return;
#endif
    if (MSCMLCDecoder.ProcessData(Parameters, DeintlBuf, MSCMLCDecBuf))
    {
        bEnoughData = true;
#ifdef DREAM_CH32H417
        ++gMscDebugStats.mlc_blocks;
#ifdef DREAM_EMBEDDED_NO_RSCI
        /* Keep one extra selected-audio frame across a burst of RF work.
           Other local streams retain their single-frame transfer contract. */
        for (int i = 0; i < int(MSCUseBuf.size()); ++i) {
            if (MSCUseBuf[i].GetFillLevel() == 0)
                continue;
            const bool selectedAudio = i == iAudioStreamID ||
                (i == 0 && iAudioStreamID == STREAM_ID_NOT_USED &&
                 iDataStreamID == STREAM_ID_NOT_USED);
#ifdef DREAM_XHE_CODEC_FFMPEG
            if (selectedAudio) {
                if (!AudioSourceDecoder.DeferInputFrame(MSCUseBuf[i]))
                    ++dream_ch32_audio_input_overruns;
                continue;
            }
#else
            if (selectedAudio)
                ++dream_ch32_audio_input_overruns;
#endif
            MSCUseBuf[i].Clear();
        }
#endif
#endif
    }

    /* MSC demultiplexer (will leave FAC & SDC alone! */
    DREAM_PROFILE_START(DREAM_PROFILE_MSC_DEMUX, msc_demux_started);
#if defined(DREAM_CH32H417) && defined(DREAM_EMBEDDED_NO_RSCI)
    /* No downstream RSCI consumer exists on this build. Publish each logical
       frame directly to its local consumer instead of allocating a second
       complete set of MSC bit buffers in SplitMSC. */
    if (MSCDemultiplexer.ProcessData(Parameters, MSCMLCDecBuf, MSCUseBuf))
#else
    if (MSCDemultiplexer.ProcessData(Parameters, MSCMLCDecBuf, MSCDecBuf))
#endif
    {
        bEnoughData = true;
#ifdef DREAM_CH32H417
        ++gMscDebugStats.demux_blocks;
#endif
    }
    DREAM_PROFILE_END(DREAM_PROFILE_MSC_DEMUX, msc_demux_started);
}

void
CDRMReceiver::UtilizeDRM(bool& bEnoughData)
{
#ifdef DREAM_CH32H417
    gMscDebugStats.payload_enabled = OFDMCellDemapping.PayloadEnabled();
    gMscDebugStats.acquisition_overlay_active =
        dream_ch32_acquisition_overlay_active();
    gMscDebugStats.audio_required_bits = Parameters.iNumAudioDecoderBits;
#ifdef DREAM_STREAMING_MSC
    gMscDebugStats.deinterleaver_blocks =
        SymbDeinterleaver.DebugStreamingFrames();
    gMscDebugStats.deinterleaver_cells =
        SymbDeinterleaver.DebugStreamingCells();
    gMscDebugStats.deinterleaver_resets =
        SymbDeinterleaver.DebugStreamingResets();
    gMscDebugStats.deinterleaver_pending_cells =
        SymbDeinterleaver.DebugStreamingPendingCells();
    gMscDebugStats.stream_frame_cells =
        SymbDeinterleaver.DebugStreamingFrameCells();
    gMscDebugStats.reset_push = OFDMCellDemapping.DebugResetPush();
    gMscDebugStats.reset_symbol_id = OFDMCellDemapping.DebugResetSymbolID();
    gMscDebugStats.reset_frame_id = OFDMCellDemapping.DebugResetFrameID();
    gMscDebugStats.reset_cell_count =
        OFDMCellDemapping.DebugResetCellCount();
#endif
    gMscDebugStats.audio_buffer_bits =
        iAudioStreamID >= 0 &&
                iAudioStreamID < static_cast<int>(MSCUseBuf.size())
            ? static_cast<uint32_t>(MSCUseBuf[iAudioStreamID].GetFillLevel())
            : 0;
#endif
    if (UtilizeFACData.WriteData(Parameters, FACUseBuf))
    {
        bEnoughData = true;

        /* Use information of FAC CRC for detecting the acquisition
           requirement */
        DetectAcquiFAC();
    }

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
    if (Parameters.eAcquiState == AS_NO_SIGNAL)
        return;
#endif
#if 0
    saveSDCtoFile();
#endif

    if (UtilizeSDCData.WriteData(Parameters, SDCUseBuf))
    {
        bEnoughData = true;
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
        if (UtilizeSDCData.GetCRCOk())
            OFDMCellDemapping.SetPayloadEnabled(true);
#endif
    }

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
    if (!OFDMCellDemapping.PayloadEnabled())
        return;
#endif

    /* Data decoding */
    if (iDataStreamID != STREAM_ID_NOT_USED
#if defined(DREAM_CH32_AUDIO_ONLY) && DREAM_CH32_AUDIO_ONLY
        && false
#endif
    )
    {
        if (DataDecoder.WriteData(Parameters, MSCUseBuf[iDataStreamID]))
            bEnoughData = true;
    }
    /* Source decoding (audio) */
    DREAM_PROFILE_START(DREAM_PROFILE_AUDIO_MODULE, audio_started);
    if (iAudioStreamID != STREAM_ID_NOT_USED
#ifdef DREAM_CH32H417
        && !dream_ch32_acquisition_overlay_active()
        && (!dream_ch32_audio_decode_ready || dream_ch32_audio_decode_ready())
#endif
       )
    {
        //cerr << "audio processing. input buffer fill level="<<MSCUseBuf[iAudioStreamID].GetFillLevel() << endl;
        if (AudioSourceDecoder.ProcessData(Parameters,
                                           MSCUseBuf[iAudioStreamID],
                                           AudSoDecBuf))
        {
            bEnoughData = true;

            /* process() may call UtilizeDRM repeatedly before reaching its
             * output stage.  Drain complete PCM blocks after every decoded
             * logical frame so that those iterations cannot overflow the
             * comparatively small AudSoDecBuf transfer ring. */
            while (WriteData.WriteData(Parameters, AudSoDecBuf))
            {
            }

            /* Store the number of correctly decoded audio blocks for
             *                            the history */
            PlotManager.SetCurrentCDAud(AudioSourceDecoder.GetNumCorDecAudio());
        }
    }
    if( (iDataStreamID == STREAM_ID_NOT_USED)
            &&
            (iAudioStreamID == STREAM_ID_NOT_USED)
#ifdef DREAM_CH32H417
            && !dream_ch32_acquisition_overlay_active()
            && (!dream_ch32_audio_decode_ready || dream_ch32_audio_decode_ready())
#endif
      ) // try and decode stream 0 as audio anyway
    {
        if (AudioSourceDecoder.ProcessData(Parameters,
                                           MSCUseBuf[0],
                                           AudSoDecBuf))
        {
            bEnoughData = true;

            while (WriteData.WriteData(Parameters, AudSoDecBuf))
            {
            }

            /* Store the number of correctly decoded audio blocks for
             *                            the history */
            PlotManager.SetCurrentCDAud(AudioSourceDecoder.GetNumCorDecAudio());
        }
    }
    /* This is core-0 superframe parsing, queueing and PCM draining.  The
       actual xHE decoder is timed independently by the core-1 worker. */
    DREAM_PROFILE_END(DREAM_PROFILE_AUDIO_MODULE, audio_started);
}

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
void CDRMReceiver::FlushAsyncAudio()
{
    AudioSourceDecoder.FlushAsyncAudio();
    for (;;) {
        CVectorEx<_SAMPLE>* output = AudSoDecBuf.QueryWriteBuffer();
        const int count = AudioSourceDecoder.DrainAsyncAudio(output);
        if (count == 0)
            break;
        AudSoDecBuf.Put(count);
        while (WriteData.WriteData(Parameters, AudSoDecBuf)) {
        }
    }
}
#endif

#ifndef DREAM_EMBEDDED_DRM_ONLY
void
CDRMReceiver::DemodulateAM(bool& bEnoughData)
{
    /* The incoming samples are split 2 ways.
       One set is passed to the existing AM demodulator.
       The other set is passed to the new AMSS demodulator.
       The AMSS and AM demodulators work completely independently
     */
    if (Split.ProcessData(Parameters, DemodDataBuf, AMDataBuf, AMSSDataBuf))
    {
        bEnoughData = true;
    }

    /* AM demodulation ------------------------------------------ */
    if (AMDemodulation.ProcessData(Parameters, AMDataBuf, AMAudioBuf))
    {
        bEnoughData = true;
    }

    /* AMSS phase demodulation */
    if (AMSSPhaseDemod.ProcessData(Parameters, AMSSDataBuf, AMSSPhaseBuf))
    {
        bEnoughData = true;
    }
}

void
CDRMReceiver::DecodeAM(bool& bEnoughData)
{
    /* AMSS resampling */
    if (InputResample.ProcessData(Parameters, AMSSPhaseBuf, AMSSResPhaseBuf))
    {
        bEnoughData = true;
    }

    /* AMSS bit extraction */
    if (AMSSExtractBits.
            ProcessData(Parameters, AMSSResPhaseBuf, AMSSBitsBuf))
    {
        bEnoughData = true;
    }

    /* AMSS data decoding */
    if (AMSSDecode.ProcessData(Parameters, AMSSBitsBuf, SDCDecBuf))
    {
        bEnoughData = true;
    }
}

void
CDRMReceiver::UtilizeAM(bool& bEnoughData)
{
    if (UtilizeSDCData.WriteData(Parameters, SDCDecBuf))
    {
        bEnoughData = true;
    }
}

void CDRMReceiver::DemodulateFM(bool& bEnoughData)
{
    if (ConvertAudio.ProcessData(Parameters, DemodDataBuf, AMAudioBuf))
    {
        bEnoughData = true;
        iAudioStreamID = 0; // TODO
    }
}

void CDRMReceiver::DecodeFM(bool& bEnoughData)
{
    (void)bEnoughData;
}

void CDRMReceiver::UtilizeFM(bool& bEnoughData)
{
    (void)bEnoughData;
}
#endif

void
CDRMReceiver::DetectAcquiFAC()
{
    /* If upstreamRSCI in is enabled, do not check for acquisition state because we want
       to stay in tracking mode all the time */
    if (pUpstreamRSCI->GetInEnabled())
        return;

    /* Acquisition switch */
    if (!UtilizeFACData.GetCRCOk())
    {
        /* Reset "good signal" count */
        iGoodSignCnt = 0;

        iAcquRestartCnt++;

        /* Check situation when receiver must be set back in start mode */
        if ((Parameters.eAcquiState == AS_WITH_SIGNAL)
                && (iAcquRestartCnt > NUM_FAC_FRA_U_ACQ_WITH))
        {
            SetInStartMode();
        }
    }
    else
    {
        /* Set the receiver state to "with signal" not until two successive FAC
           frames are "ok", because there is only a 8-bit CRC which is not good
           for many bit errors. But it is very unlikely that we have two
           successive FAC blocks "ok" if no good signal is received */
        if (iGoodSignCnt > 0)
        {
            const bool enteringSignal =
                Parameters.eAcquiState != AS_WITH_SIGNAL;
            Parameters.eAcquiState = AS_WITH_SIGNAL;
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
            /* Acquisition initialized the cell demapper with only its tiny
               FAC output.  Grow the MSC/SDC outputs exactly once, now that a
               station has passed DREAM's two-CRC lock criterion. Re-running
               Init on every later good FAC frame resets a partially assembled
               streaming MSC frame, making payload completion impossible. */
            if (enteringSignal)
                OFDMCellDemapping.SetInitFlag();
#endif

            /* Take care of delayed tracking mode switch */
            if (iDelayedTrackModeCnt > 0)
                iDelayedTrackModeCnt--;
            else
                SetInTrackingModeDelayed();
        }
        else
        {
            /* If one CRC was correct, reset acquisition since
               we assume, that this was a correct detected signal */
            iAcquRestartCnt = 0;
            iAcquDetecCnt = 0;

            /* Set in tracking mode */
            SetInTrackingMode();

            iGoodSignCnt++;
        }
    }
}

void
CDRMReceiver::InitReceiverMode()
{
    switch (eNewReceiverMode)
    {
#ifdef DREAM_EMBEDDED_DRM_ONLY
    case RM_AM:
    case RM_FM:
        return;
#endif
#ifndef DREAM_EMBEDDED_DRM_ONLY
    case RM_AM:
    case RM_FM:
#if 0
        if (pAMParam == nullptr)
        {
            /* its the first time we have been in AM mode */
            if (pDRMParam == nullptr)
            {
                /* DRM Mode was never invoked so we get to claim the default parameter instance */
                pAMParam = pParameters;
            }
            else
            {
                /* change from DRM to AM Mode - we better have our own copy
                 * but make sure we inherit the initial settings of the default
                 */
                pAMParam = new CParameter(*pDRMParam);
            }
        }
        else
        {
            /* we have been in AM mode before, and have our own parameters but
             * we might need some state from the DRM mode params
             */
            switch (eReceiverMode)
            {
            case RM_AM:
                /* AM to AM switch */
                break;
            case RM_FM:
                /* AM to FM switch - re-acquisition requested - no special action */
                break;
            case RM_DRM:
                /* DRM to AM switch - grab some common stuff */
                pAMParam->rSigStrengthCorrection = pDRMParam->rSigStrengthCorrection;
                pAMParam->bMeasurePSD = pDRMParam->bMeasurePSD;
                pAMParam->bMeasurePSDAlways = pDRMParam->bMeasurePSDAlways;
                pAMParam->bMeasureInterference = pDRMParam->bMeasureInterference;
                pAMParam->FrontEndParameters = pDRMParam->FrontEndParameters;
                pAMParam->gps_data = pDRMParam->gps_data;
                pAMParam->use_gpsd = pDRMParam->use_gpsd;
                pAMParam->sSerialNumber = pDRMParam->sSerialNumber;
                pAMParam->sReceiverID  = pDRMParam->sReceiverID;
                pAMParam->SetDataDirectory(pDRMParam->GetDataDirectory());
                break;
            case RM_NONE:
                /* Start from cold in AM mode - no special action */
                break;
            }
        }
        pAMParam->eReceiverMode = eNewReceiverMode;
        pParameters = pAMParam;

        if (pParameters == nullptr)
#ifdef DREAM_NO_EXCEPTIONS
            return;
#else
            throw CGenErr("Something went terribly wrong in the Receiver");
#endif
#endif
        Parameters.eReceiverMode = eNewReceiverMode;

        /* Tell the SDC decoder that it's AMSS to decode (no AFS index) */
        UtilizeSDCData.GetSDCReceive()->SetSDCType(CSDCReceive::SDC_AMSS);

        /* Set the receive status - this affects the RSI output */
        Parameters.ReceiveStatus.TSync.SetStatus(NOT_PRESENT);
        Parameters.ReceiveStatus.FSync.SetStatus(NOT_PRESENT);
        Parameters.ReceiveStatus.FAC.SetStatus(NOT_PRESENT);
        Parameters.ReceiveStatus.SDC.SetStatus(NOT_PRESENT);
        Parameters.ReceiveStatus.SLAudio.SetStatus(NOT_PRESENT);
        Parameters.ReceiveStatus.LLAudio.SetStatus(NOT_PRESENT);
        break;
#endif
    case RM_DRM:
#if 0
        if (pDRMParam == nullptr)
        {
            /* its the first time we have been in DRM mode */
            if (pAMParam == nullptr)
            {
                /* AM Mode was never invoked so we get to claim the default parameter instance */
                pDRMParam = pParameters;
            }
            else
            {
                /* change from AM to DRM Mode - we better have our own copy
                 * but make sure we inherit the initial settings of the default
                 */
                pDRMParam = new CParameter(*pAMParam);
            }
        }
        else
        {
            /* we have been in DRM mode before, and have our own parameters but
             * we might need some state from the AM mode params
             */
            switch (eReceiverMode)
            {
            case RM_AM:
            case RM_FM:
                /* AM to DRM switch - grab some common stuff */
                pDRMParam->rSigStrengthCorrection = pAMParam->rSigStrengthCorrection;
                pDRMParam->bMeasurePSD = pAMParam->bMeasurePSD;
                pDRMParam->bMeasurePSDAlways = pAMParam->bMeasurePSDAlways;
                pDRMParam->bMeasureInterference = pAMParam->bMeasureInterference;
                pDRMParam->FrontEndParameters = pAMParam->FrontEndParameters;
                pDRMParam->gps_data = pAMParam->gps_data;
                pDRMParam->use_gpsd = pAMParam->use_gpsd;
                pDRMParam->sSerialNumber = pAMParam->sSerialNumber;
                pDRMParam->sReceiverID  = pAMParam->sReceiverID;
                pDRMParam->SetDataDirectory(pAMParam->GetDataDirectory());
                break;
            case RM_DRM:
                /* DRM to DRM switch - re-acquisition requested - no special action */
                break;
            case RM_NONE:
                /* Start from cold in DRM mode - no special action */
                break;
            }
        }
#endif
//        pDRMParam->eReceiverMode = RM_DRM;
//        pParameters = pDRMParam;

//        if (pParameters == nullptr)
//            throw CGenErr("Something went terribly wrong in the Receiver");
        Parameters.eReceiverMode = eNewReceiverMode;

        UtilizeSDCData.GetSDCReceive()->SetSDCType(CSDCReceive::SDC_DRM);
        break;
    case RM_NONE:
        return;
    }

    eReceiverMode = eNewReceiverMode;
    /* Reset new mode flag */
    eNewReceiverMode = RM_NONE;

    /* Init all modules */
    SetInStartMode();

    if (pUpstreamRSCI->GetOutEnabled())
    {
        pUpstreamRSCI->SetReceiverMode(eReceiverMode);
    }
}

void
CDRMReceiver::CloseSoundInterfaces()
{
    ReceiveData.Stop();
    WriteData.Stop();
}

#ifndef DREAM_EMBEDDED_DRM_ONLY
void
CDRMReceiver::SetAMDemodAcq(_REAL rNewNorCen)
{
    /* Set the frequency where the AM demodulation should look for the
       aquisition. Receiver must be in AM demodulation mode */
    if (eReceiverMode == RM_AM)
    {
        AMDemodulation.SetAcqFreq(rNewNorCen);
        AMSSPhaseDemod.SetAcqFreq(rNewNorCen);
    }
}
#endif

void
CDRMReceiver::SetInStartMode()
{
    iUnlockedCount = MAX_UNLOCKED_COUNT;

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
    OFDMCellDemapping.SetPayloadEnabled(false);
#endif

#ifdef DREAM_CH32H417
    /* AudioSourceDecoder normally closes lazily on its next InitInternal().
       Acquisition is about to borrow FDK bulk SRAM, so close synchronously. */
    AudioSourceDecoder.PrepareForAcquisition();

    /* A loss of lock is a hard lifetime boundary on the MCU.  Clear() keeps
       std::vector capacity, which made the complete locked payload pipeline
       overlap the acquisition-only FFT/search overlay on reacquisition. */
    ReleasePayloadTransferStorage();
#endif

    Parameters.Lock();
    /* Load start parameters for all modules */

    /* Define with which parameters the receiver should try to decode the
       signal. If we are correct with our assumptions, the receiver does not
       need to reinitialize */
    Parameters.InitCellMapTable(RM_ROBUSTNESS_MODE_B, SO_3);

    /* Set initial MLC parameters */
    Parameters.SetInterleaverDepth(CParameter::SI_LONG);
    Parameters.SetMSCCodingScheme(CS_3_SM);
    Parameters.SetSDCCodingScheme(CS_2_SM);

    /* Select the service we want to decode. Always zero, because we do not
       know how many services are transmitted in the signal we want to
       decode */

    /* TODO: if service 0 is not used but another service is the audio service
     * we have a problem. We should check as soon as we have information about
     * services if service 0 is really the audio service
     */

    /* Set the following parameters to zero states (initial states) --------- */
    Parameters.ResetServicesStreams();
    Parameters.ResetCurSelAudDatServ();

    /* Protection levels */
    Parameters.MSCPrLe.iPartA = 0;
    Parameters.MSCPrLe.iPartB = 1;
    Parameters.MSCPrLe.iHierarch = 0;

    /* Number of audio and data services */
    Parameters.iNumAudioService = 0;
    Parameters.iNumDataService = 0;

    /* We start with FAC ID = 0 (arbitrary) */
    Parameters.iFrameIDReceiv = 0;

    /* Set synchronization parameters */
    Parameters.rResampleOffset = rInitResampleOffset;	/* Initial resample offset */
    Parameters.rFreqOffsetAcqui = (_REAL) 0.0;
    Parameters.rFreqOffsetTrack = (_REAL) 0.0;
    Parameters.iTimingOffsTrack = 0;

    Parameters.Unlock();

    /* Initialization of the modules */
    InitsForAllModules();

    /* Activate acquisition */
    FreqSyncAcq.StartAcquisition();
    TimeSync.StartAcquisition();
    ChannelEstimation.GetTimeSyncTrack()->StopTracking();
    ChannelEstimation.StartSaRaOffAcq();
    ChannelEstimation.GetTimeWiener()->StopTracking();

    SyncUsingPil.StartAcquisition();
    SyncUsingPil.StopTrackPil();

    Parameters.Lock();
    /* Set flag that no signal is currently received */
    Parameters.eAcquiState = AS_NO_SIGNAL;

    /* Set flag for receiver state */
    eReceiverState = RS_ACQUISITION;

    /* Reset counters for acquisition decision, "good signal" and delayed
       tracking mode counter */
    iAcquRestartCnt = 0;
    iAcquDetecCnt = 0;
    iGoodSignCnt = 0;
    iDelayedTrackModeCnt = NUM_FAC_DEL_TRACK_SWITCH;

    /* Reset GUI lights */
    Parameters.ReceiveStatus.InterfaceI.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.InterfaceO.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.TSync.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.FSync.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.FAC.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.SDC.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.SLAudio.SetStatus(NOT_PRESENT);
    Parameters.ReceiveStatus.LLAudio.SetStatus(NOT_PRESENT);

    /* Clear audio decoder string */
    Parameters.audiodecoder = "";

    Parameters.Unlock();

    /* In case upstreamRSCI is enabled, go directly to tracking mode, do not activate the
       synchronization units */
    if (pUpstreamRSCI->GetInEnabled())
    {
        /* We want to have as low CPU usage as possible, therefore set the
           synchronization units in a state where they do only a minimum
           work */
        FreqSyncAcq.StopAcquisition();
        TimeSync.StopTimingAcqu();
#ifndef DREAM_EMBEDDED_MINIMAL
        InputResample.SetSyncInput(true);
#endif
        SyncUsingPil.SetSyncInput(true);

        /* This is important so that always the same amount of module input
           data is queried, otherwise it could be that amount of input data is
           set to zero and the receiver gets into an infinite loop */
        TimeSync.SetSyncInput(true);

        /* Always tracking mode for upstreamRSCI */
        Parameters.Lock();
        Parameters.eAcquiState = AS_WITH_SIGNAL;
        Parameters.Unlock();

        SetInTrackingMode();
    }
}

void
CDRMReceiver::SetInTrackingMode()
{
    /* We do this with the flag "eReceiverState" to ensure that the following
       routines are only called once when the tracking is actually started */
    if (eReceiverState == RS_ACQUISITION)
    {
        /* In case the acquisition estimation is still in progress, stop it now
           to avoid a false estimation which could destroy synchronization */
        TimeSync.StopRMDetAcqu();

        /* Acquisition is done, deactivate it now and start tracking */
        ChannelEstimation.GetTimeWiener()->StartTracking();

        /* Reset acquisition for frame synchronization */
        SyncUsingPil.StopAcquisition();
        SyncUsingPil.StartTrackPil();

        /* Set receiver flag to tracking */
        eReceiverState = RS_TRACKING;
    }
}

void
CDRMReceiver::SetInTrackingModeDelayed()
{
    /* The timing tracking must be enabled delayed because it must wait until
       the channel estimation has initialized its estimation */
    TimeSync.StopTimingAcqu();
    ChannelEstimation.GetTimeSyncTrack()->StartTracking();
}

void
CDRMReceiver::process()
{
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    /* Return to input/demodulation between codec AUs, even when UtilizeDRM
       loops to drain another local consumer in this process invocation. */
    AudioSourceDecoder.BeginProcessCycle();
#endif
    bool bFrameToSend = false;
    bool bEnoughData = true;

    /* Input - from upstream RSCI or input and demodulation from sound card / file */
    if (pUpstreamRSCI->GetInEnabled())
    {
        RSIPacketBuf.Clear();
        pUpstreamRSCI->ReadData(Parameters, RSIPacketBuf);
        if (RSIPacketBuf.GetFillLevel() > 0)
        {
            time_keeper = time(nullptr);
            DecodeRSIMDI.ProcessData(Parameters, RSIPacketBuf, FACDecBuf, SDCDecBuf, MSCDecBuf);
            PlotManager.UpdateParamHistoriesRSIIn();
            bFrameToSend = true;
        }
        else
        {
            time_t now = time(nullptr);
            if ((now - time_keeper) > 2)
            {
                Parameters.ReceiveStatus.InterfaceI.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.InterfaceO.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.TSync.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.FSync.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.FAC.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.SDC.SetStatus(NOT_PRESENT);
                Parameters.ReceiveStatus.SLAudio.SetStatus(NOT_PRESENT);
            }
        }
    }
    else
    {

#ifndef DREAM_EMBEDDED_MINIMAL
        if (!bExternalOFDM && WriteIQFile.IsRecording())
        {
            /* Receive data in RecDataBuf */
            ReceiveData.ReadData(Parameters, RecDataBuf);

            /* Split samples, one output to the demodulation, another for IQ recording */
            if (SplitForIQRecord.ProcessData(Parameters, RecDataBuf, DemodDataBuf, IQRecordDataBuf))
            {
                bEnoughData = true;
            }
        }
        else
#endif
        if (!bExternalOFDM)
        {
            /* No I/Q recording then receive data directly in DemodDataBuf */
            DREAM_PROFILE_START(DREAM_PROFILE_INPUT, input_started);
            ReceiveData.ReadData(Parameters, DemodDataBuf);
            DREAM_PROFILE_END(DREAM_PROFILE_INPUT, input_started);
        }

        switch (eReceiverMode)
        {
        case RM_DRM:
        {
            DemodulateDRM(bEnoughData);
            DREAM_PROFILE_START(DREAM_PROFILE_CHANNEL_DECODE, channel_decode_started);
            DecodeDRM(bEnoughData, bFrameToSend);
            DREAM_PROFILE_END(DREAM_PROFILE_CHANNEL_DECODE,
                              channel_decode_started);
            break;
        }
#ifndef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
            DemodulateAM(bEnoughData);
            DecodeAM(bEnoughData);
            break;
        case RM_FM:
            DemodulateFM(bEnoughData);
            DecodeFM(bEnoughData);
            break;
#endif
#ifdef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
        case RM_FM:
#endif
        case RM_NONE:
            break;
        }
    }

    /* Split the data for downstream RSCI and local processing. TODO make this conditional */
    DREAM_PROFILE_START(DREAM_PROFILE_SPLIT, split_started);
    switch (eReceiverMode)
    {
    case RM_DRM:
#ifdef DREAM_EMBEDDED_NO_RSCI
        SplitFAC.ProcessData(Parameters, FACDecBuf, FACUseBuf);
#else
        SplitFAC.ProcessData(Parameters, FACDecBuf, FACUseBuf, FACSendBuf);
#endif

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
        if (Parameters.eAcquiState == AS_NO_SIGNAL)
            break;
#endif

        /* if we have an SDC block, make a copy and keep it until the next frame is to be sent */
        if (SDCDecBuf.GetFillLevel() == Parameters.iNumSDCBitsPerSFrame)
        {
#ifdef DREAM_EMBEDDED_NO_RSCI
            SplitSDC.ProcessData(Parameters, SDCDecBuf, SDCUseBuf);
#else
            SplitSDC.ProcessData(Parameters, SDCDecBuf, SDCUseBuf, SDCSendBuf);
#endif
        }

#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
        if (!OFDMCellDemapping.PayloadEnabled())
            break;
#endif

        for (int i = 0; i < int(MSCDecBuf.size()); i++)
        {
#ifdef DREAM_CH32H417
            /* Consume only the selected audio/data streams (including
               Journaline). Before SDC selects either service, retain stream
               zero for the best-effort audio fallback. Clear other logical
               frames so their single-block fill levels cannot accumulate.
               The local-only build receives them directly from demux; RSCI
               builds retain the separate downstream fan-out below. */
            const bool noSelectedStream =
                iAudioStreamID == STREAM_ID_NOT_USED &&
                iDataStreamID == STREAM_ID_NOT_USED;
            if (i != iAudioStreamID && i != iDataStreamID &&
                !(noSelectedStream && i == 0))
            {
#ifdef DREAM_EMBEDDED_NO_RSCI
                MSCUseBuf[i].Clear();
#else
                MSCDecBuf[i].Clear();
#endif
                continue;
            }
#endif
#if defined(DREAM_CH32H417) && defined(DREAM_EMBEDDED_NO_RSCI)
            /* DecodeDRM already published directly to MSCUseBuf. */
#elif defined(DREAM_EMBEDDED_NO_RSCI)
            SplitMSC[i].ProcessData(Parameters, MSCDecBuf[i], MSCUseBuf[i]);
#else
            SplitMSC[i].ProcessData(Parameters, MSCDecBuf[i], MSCUseBuf[i], MSCSendBuf[i]);
#endif
        }
        break;
#ifndef DREAM_EMBEDDED_DRM_ONLY
    case RM_AM:
        SplitAudio.ProcessData(Parameters, AMAudioBuf, AudSoDecBuf, AMSoEncBuf);
        break;
    case RM_FM:
        SplitAudio.ProcessData(Parameters, AMAudioBuf, AudSoDecBuf, AMSoEncBuf);
        break;
#endif
#ifdef DREAM_EMBEDDED_DRM_ONLY
    case RM_AM:
    case RM_FM:
#endif
    case RM_NONE:
        break;
    }
    DREAM_PROFILE_END(DREAM_PROFILE_SPLIT, split_started);

    /* Decoding */
    DREAM_PROFILE_START(DREAM_PROFILE_UTILIZE, utilize_started);
    while (bEnoughData) // TODO break if stop requested
    {
        /* Init flag */
        bEnoughData = false;

#ifndef DREAM_EMBEDDED_MINIMAL
        // Write output I/Q file
        if (WriteIQFile.IsRecording())
        {
            if (WriteIQFile.WriteData(Parameters, IQRecordDataBuf))
            {
                bEnoughData = true;
            }
        }
#endif

        switch (eReceiverMode)
        {
        case RM_DRM:
            UtilizeDRM(bEnoughData);
            break;
#ifndef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
            UtilizeAM(bEnoughData);
            break;
        case RM_FM:
            UtilizeFM(bEnoughData);
            break;
#endif
#ifdef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
        case RM_FM:
#endif
        case RM_NONE:
            break;
        }
    }
    DREAM_PROFILE_END(DREAM_PROFILE_UTILIZE, utilize_started);

    /* Output to downstream RSCI */
    if (downstreamRSCI.GetOutEnabled())
    {
        switch (eReceiverMode)
        {
        case RM_DRM:
            if (Parameters.eAcquiState == AS_NO_SIGNAL)
            {
                /* we will get one of these between each FAC block, and occasionally we */
                /* might get two, so don't start generating free-wheeling RSCI until we've. */
                /* had three in a row */
                if (FreqSyncAcq.GetUnlockedFrameBoundary())
                {
                    if (iUnlockedCount < MAX_UNLOCKED_COUNT)
                        iUnlockedCount++;
                    else
		    {
                        downstreamRSCI.SendUnlockedFrame(Parameters);
		    }
                }
            }
            else if (bFrameToSend)
            {
                downstreamRSCI.SendLockedFrame(Parameters, FACSendBuf, SDCSendBuf, MSCSendBuf);
                iUnlockedCount = 0;
                //bFrameToSend = false;
            }
            break;
#ifndef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
        case RM_FM:
#ifndef DREAM_EMBEDDED_DRM_ONLY
            /* Encode audio for RSI output */
            if (AudioSourceEncoder.ProcessData(Parameters, AMSoEncBuf, MSCSendBuf[0]))
                bFrameToSend = true;

            if (bFrameToSend)
                downstreamRSCI.SendAMFrame(Parameters, MSCSendBuf[0]);
#endif
            break;
#endif
#ifdef DREAM_EMBEDDED_DRM_ONLY
        case RM_AM:
        case RM_FM:
#endif
        case RM_NONE:
            break;
        }
    }
    /* Check for RSCI commands */
    if (downstreamRSCI.GetInEnabled())
    {
        downstreamRSCI.poll();
    }

    /* Play and/or save the audio */
#ifdef DREAM_EMBEDDED_DRM_ONLY
    if (iAudioStreamID != STREAM_ID_NOT_USED)
#else
    if (iAudioStreamID != STREAM_ID_NOT_USED || (eReceiverMode == RM_AM) || (eReceiverMode == RM_FM))
#endif
    {
        DREAM_PROFILE_START(DREAM_PROFILE_OUTPUT, output_started);
        /* xHE-AAC access units are variable length and several complete
         * 400 ms playback blocks can become available in one receiver pass.
         * Leaving all but one in the small cyclic transfer buffer lets a
         * later decode burst overwrite PCM that has never reached the sound
         * interface. Drain every complete block now; the sound interface
         * provides the required backpressure when its jitter buffer is full. */
        while (WriteData.WriteData(Parameters, AudSoDecBuf))
        {
        }
        DREAM_PROFILE_END(DREAM_PROFILE_OUTPUT, output_started);
    }
}

void CDRMReceiver::updatePosition()
{
#ifdef HAVE_LIBGPS
//TODO locking
    gps_data_t* gps_data = &Parameters.gps_data;
    int result=0;
    if(Parameters.restart_gpsd)
    {
        stringstream s;
        s <<  Parameters.gps_port;
        if(gps_data->gps_fd != -1) (void)gps_close(gps_data);
        result = gps_open(Parameters.gps_host.c_str(), s.str().c_str(), gps_data);
        if(!result) (void)gps_stream(gps_data, WATCH_ENABLE, nullptr);
        if(result) gps_data->gps_fd = -1;
        Parameters.restart_gpsd = false;
    }
    if(gps_data->gps_fd != -1)
    {
        if(Parameters.use_gpsd)
# if GPSD_API_MAJOR_VERSION < 7
            result = gps_read(gps_data);
# else
            result = gps_read(gps_data, NULL, 0);
# endif
        else
        {
            (void)gps_close(gps_data);
            gps_data->gps_fd = -1;
        }
    }
    (void)result;
#endif
}

#ifdef DREAM_CH32H417
void
CDRMReceiver::ReleasePayloadTransferStorage()
{
    /* FAC remains alive because acquisition uses it to establish lock. */
    /* Detach zero-copy transfer views before freeing their owning modules. */
    DeintlBuf.ReleaseStorage();
    MSCMLCDecBuf.ReleaseStorage();

    SDCMLCDecoder.ReleaseStorage();
    SymbDeinterleaver.ReleaseStorage();
    MSCMLCDecoder.ReleaseStorage();

    SDCCarDemapBuf.ReleaseStorage();

    SDCDecBuf.ReleaseStorage();
    SDCUseBuf.ReleaseStorage();
    SDCSendBuf.ReleaseStorage();
    RSIPacketBuf.ReleaseStorage();

    for (size_t i = 0; i < MSCDecBuf.size(); ++i)
    {
        MSCDecBuf[i].ReleaseStorage();
        MSCUseBuf[i].ReleaseStorage();
        MSCSendBuf[i].ReleaseStorage();
    }

    /* Linker-owned PCM runway is independent of the acquisition/FDK overlay. */
    AudSoDecBuf.Clear();
}
#endif

#if defined(__riscv) && (defined(DREAM_CH32_ASYNC_USB_AUDIO) || \
                        defined(DREAM_CH32_ASYNC_DAC_AUDIO))
/* The V5F boot trap landed on the second halfword of an instruction
   here with the USB interrupt enabled. Keep this initialization path
   word-aligned and prohibit compressed instructions in it. */
__attribute__((aligned(4), target("arch=rv32imaf_zbb_zicsr_zifencei")))
#endif
void
CDRMReceiver::InitsForAllModules()
{
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    AudioSourceDecoder.ClearDeferredInput();
#endif
    if (downstreamRSCI.GetOutEnabled())
    {
        Parameters.bMeasureDelay = true;
        Parameters.bMeasureDoppler = true;
        Parameters.bMeasureInterference = true;
        Parameters.bMeasurePSD = true;
    }
    else
    {
        Parameters.bMeasureDelay = false;
        Parameters.bMeasureDoppler = false;
        Parameters.bMeasureInterference = false;
        if(Parameters.bMeasurePSDAlways)
            Parameters.bMeasurePSD = true;
        else
            Parameters.bMeasurePSD = false;
    }

    /* Set init flags */
    SplitFAC.SetInitFlag();
    SplitSDC.SetInitFlag();
    for (size_t i = 0; i < MSCDecBuf.size(); i++)
    {
        SplitMSC[i].SetStream(i);
        SplitMSC[i].SetInitFlag();
        MSCDecBuf[i].Clear();
        MSCUseBuf[i].Clear();
        MSCSendBuf[i].Clear();
    }
#ifndef DREAM_EMBEDDED_DRM_ONLY
    ConvertAudio.SetInitFlag();
#endif

    ReceiveData.SetInitFlag();
#ifndef DREAM_EMBEDDED_MINIMAL
    InputResample.SetInitFlag();
#endif
    FreqSyncAcq.SetInitFlag();
    TimeSync.SetInitFlag();
    OFDMDemodulation.SetInitFlag();
    SyncUsingPil.SetInitFlag();
    ChannelEstimation.SetInitFlag();
    OFDMCellDemapping.SetInitFlag();
    FACMLCDecoder.SetInitFlag();
    UtilizeFACData.SetInitFlag();
    SDCMLCDecoder.SetInitFlag();
    UtilizeSDCData.SetInitFlag();
    SymbDeinterleaver.SetInitFlag();
    MSCMLCDecoder.SetInitFlag();
    DecodeRSIMDI.SetInitFlag();
    MSCDemultiplexer.SetInitFlag();
    AudioSourceDecoder.SetInitFlag();
    DataDecoder.SetInitFlag();
    WriteData.SetInitFlag();

    Split.SetInitFlag();
#ifndef DREAM_EMBEDDED_DRM_ONLY
    SplitAudio.SetInitFlag();
    AudioSourceEncoder.SetInitFlag();
    AMDemodulation.SetInitFlag();
#endif

#ifndef DREAM_EMBEDDED_MINIMAL
    SplitForIQRecord.SetInitFlag();
    WriteIQFile.SetInitFlag();
#endif
#ifndef DREAM_EMBEDDED_DRM_ONLY
    /* AMSS */
    AMSSPhaseDemod.SetInitFlag();
    AMSSExtractBits.SetInitFlag();
    AMSSDecode.SetInitFlag();
#endif

    pUpstreamRSCI->SetInitFlag();
    //downstreamRSCI.SetInitFlag();

    /* Clear all buffers (this is especially important for the "AudSoDecBuf"
       buffer since AM mode and DRM mode use the same buffer. When init is
       called or modes are switched, the buffer could have some data left which
       lead to an overrun) */
#ifndef DREAM_EMBEDDED_MINIMAL
    RecDataBuf.Clear();
#endif
#ifndef DREAM_EMBEDDED_DRM_ONLY
    AMDataBuf.Clear();
#endif

    DemodDataBuf.Clear();
#ifndef DREAM_EMBEDDED_MINIMAL
    IQRecordDataBuf.Clear();
#endif

#ifndef DREAM_EMBEDDED_DRM_ONLY
    AMSSDataBuf.Clear();
    AMSSPhaseBuf.Clear();
    AMSSResPhaseBuf.Clear();
    AMSSBitsBuf.Clear();
#endif

#ifndef DREAM_EMBEDDED_MINIMAL
    InpResBuf.Clear();
#endif
    FreqSyncAcqBuf.Clear();
    TimeSyncBuf.Clear();
    OFDMDemodBuf.Clear();
    SyncUsingPilBuf.Clear();
    ChanEstBuf.Clear();
#ifndef DREAM_STREAMING_MSC
    MSCCarDemapBuf.Clear();
#endif
    FACCarDemapBuf.Clear();
    SDCCarDemapBuf.Clear();
    DeintlBuf.Clear();
    FACDecBuf.Clear();
    SDCDecBuf.Clear();
    MSCMLCDecBuf.Clear();
    RSIPacketBuf.Clear();
    AudSoDecBuf.Clear();
#ifndef DREAM_EMBEDDED_DRM_ONLY
    AMAudioBuf.Clear();
    AMSoEncBuf.Clear();
#endif

    //this->SetIQRecording(true);
}

/* -----------------------------------------------------------------------------
   Initialization routines for the modules. We have to look into the modules
   and decide on which parameters the modules depend on */
void
CDRMReceiver::InitsForWaveMode()
{
    /* Reset averaging of the parameter histories (needed, e.g., because the
       number of OFDM symbols per DRM frame might have changed) */
    PlotManager.Init();

    /* After a new robustness mode was detected, give the time synchronization
       a bit more time for its job */
    iAcquDetecCnt = 0;

    /* Set init flags */
    ReceiveData.SetInitFlag();
#ifndef DREAM_EMBEDDED_MINIMAL
    InputResample.SetInitFlag();
#endif
    FreqSyncAcq.SetInitFlag();
    Split.SetInitFlag();
#ifndef DREAM_EMBEDDED_DRM_ONLY
    AMDemodulation.SetInitFlag();
    AudioSourceEncoder.SetInitFlag();
#endif

#ifndef DREAM_EMBEDDED_MINIMAL
    SplitForIQRecord.SetInitFlag();
    WriteIQFile.SetInitFlag();
#endif

#ifndef DREAM_EMBEDDED_DRM_ONLY
    AMSSPhaseDemod.SetInitFlag();
    AMSSExtractBits.SetInitFlag();
    AMSSDecode.SetInitFlag();
#endif

    TimeSync.SetInitFlag();
    OFDMDemodulation.SetInitFlag();
    SyncUsingPil.SetInitFlag();
    ChannelEstimation.SetInitFlag();
    OFDMCellDemapping.SetInitFlag();
    SymbDeinterleaver.SetInitFlag();	// Because of "iNumUsefMSCCellsPerFrame"
    MSCMLCDecoder.SetInitFlag();	// Because of "iNumUsefMSCCellsPerFrame"
    SDCMLCDecoder.SetInitFlag();	// Because of "iNumSDCCellsPerSFrame"
}

void
CDRMReceiver::InitsForSpectrumOccup()
{
    /* Set init flags */
    FreqSyncAcq.SetInitFlag();	// Because of bandpass filter
    OFDMDemodulation.SetInitFlag();
    SyncUsingPil.SetInitFlag();
    ChannelEstimation.SetInitFlag();
    OFDMCellDemapping.SetInitFlag();
    SymbDeinterleaver.SetInitFlag();	// Because of "iNumUsefMSCCellsPerFrame"
    MSCMLCDecoder.SetInitFlag();	// Because of "iNumUsefMSCCellsPerFrame"
    SDCMLCDecoder.SetInitFlag();	// Because of "iNumSDCCellsPerSFrame"
}

/* SDC ---------------------------------------------------------------------- */
void
CDRMReceiver::InitsForSDCCodSche()
{
    /* Set init flags */
    SDCMLCDecoder.SetInitFlag();

#ifdef USE_DD_WIENER_FILT_TIME
    ChannelEstimation.SetInitFlag();
#endif
}

void
CDRMReceiver::InitsForNoDecBitsSDC()
{
    /* Set init flag */
    SplitSDC.SetInitFlag();
    UtilizeSDCData.SetInitFlag();
}

/* MSC ---------------------------------------------------------------------- */
void
CDRMReceiver::InitsForInterlDepth()
{
    /* Can be absolutely handled seperately */
    SymbDeinterleaver.SetInitFlag();
}

void
CDRMReceiver::InitsForMSCCodSche()
{
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    AudioSourceDecoder.ClearDeferredInput();
#endif
    /* Set init flags */
    MSCMLCDecoder.SetInitFlag();
    MSCDemultiplexer.SetInitFlag();	// Not sure if really needed, look at code! TODO

#ifdef USE_DD_WIENER_FILT_TIME
    ChannelEstimation.SetInitFlag();
#endif
}

void
CDRMReceiver::InitsForMSC()
{
    /* Set init flags */
    MSCMLCDecoder.SetInitFlag();

    InitsForMSCDemux();
}

void
CDRMReceiver::InitsForMSCDemux()
{
    /* Set init flags */
    DecodeRSIMDI.SetInitFlag();
    MSCDemultiplexer.SetInitFlag();
    for (size_t i = 0; i < MSCDecBuf.size(); i++)
    {
        SplitMSC[i].SetStream(i);
        SplitMSC[i].SetInitFlag();
    }
    InitsForAudParam();
    InitsForDataParam();

    /* Reset value used for the history because if an audio service was selected
       but then only a data service is selected, the value would remain with the
       last state */
    PlotManager.SetCurrentCDAud(0);
}

void
CDRMReceiver::InitsForAudParam()
{
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    AudioSourceDecoder.ClearDeferredInput();
#endif
    for (size_t i = 0; i < MSCDecBuf.size(); i++)
    {
        MSCDecBuf[i].Clear();
        MSCUseBuf[i].Clear();
        MSCSendBuf[i].Clear();
    }

    /* Set init flags */
    DecodeRSIMDI.SetInitFlag();
    MSCDemultiplexer.SetInitFlag();
    int a = Parameters.GetCurSelAudioService();
    iAudioStreamID = Parameters.GetAudioParam(a).iStreamID;
    Parameters.SetNumAudioDecoderBits(Parameters.GetStreamLen(iAudioStreamID) * SIZEOF__BYTE);
    AudioSourceDecoder.SetInitFlag();
}

void
CDRMReceiver::InitsForDataParam()
{
    /* Set init flags */
    DecodeRSIMDI.SetInitFlag();
    MSCDemultiplexer.SetInitFlag();
    int d = Parameters.GetCurSelDataService();
    iDataStreamID = Parameters.GetDataParam(d).iStreamID;
    Parameters.SetNumDataDecoderBits(Parameters.
                                     GetStreamLen(iDataStreamID) *
                                     SIZEOF__BYTE);
    DataDecoder.SetInitFlag();
}

void CDRMReceiver::GetTunedFrequency(int& freq, bool useOffset)
{
    if (pTuner != nullptr)
        pTuner->GetTunedFrequency(freq, useOffset);
}

void CDRMReceiver::SetFrequency(int iNewFreqkHz, bool useOffset)
{
    Parameters.Lock();
    Parameters.SetFrequency(iNewFreqkHz, useOffset);
#ifndef DREAM_EMBEDDED_DRM_ONLY
    /* clear out AMSS data and re-initialise AMSS acquisition */
    if (Parameters.eReceiverMode == RM_AM)
        Parameters.ResetServicesStreams();
#endif
    Parameters.Unlock();

    if (pUpstreamRSCI->GetOutEnabled())
    {
        pUpstreamRSCI->SetFrequency(iNewFreqkHz, useOffset);
    }

    if(pTuner)
        pTuner->SetFrequency(iNewFreqkHz + int(Parameters.FrontEndParameters.rTunerFrequencyOffset), useOffset);
#if 0
    {
        FCD_MODE_ENUM fme;
        unsigned int uFreq, rFreq;
        int lnbOffset = 6;
        double d = (double) (iNewFreqkHz-lnbOffset);

        //d *= 1.0 + n/1000000.0;
        uFreq = (unsigned int) d;

        fme = fcdAppSetFreq(uFreq, &rFreq);

        if ((fme != FCD_MODE_APP) || (uFreq != rFreq))
        {
            stringstream ss;
            ss << "Error in" << __FUNCTION__ << "set:" << uFreq << "read:" << rFreq;
            qDebug(ss.str().c_str());
        }
    }
#endif
    if (downstreamRSCI.GetOutEnabled())
        downstreamRSCI.NewFrequency(Parameters);

#ifndef DREAM_EMBEDDED_MINIMAL
    /* tell the IQ file writer that freq has changed in case it needs to start a new file */
    WriteIQFile.NewFrequency(Parameters);
#endif
}

void
CDRMReceiver::SetIQRecording(bool bON)
{
#ifdef DREAM_EMBEDDED_MINIMAL
    (void)bON;
#else
    InitsForAllModules(); // the data path gets changed, so maybe best to reset all
    if (bON)
    {
        cout<<"Starting I/Q recording"<<endl;
        WriteIQFile.StartRecording(Parameters);
    }
    else
    {
        cout<<"Stopping I/Q recording"<<endl;
        WriteIQFile.StopRecording();
    }
#endif
}

void
CDRMReceiver::SetRSIRecording(bool bOn, const char cProfile)
{
    downstreamRSCI.SetRSIRecording(Parameters, bOn, cProfile);
}

/* TEST store information about alternative frequency transmitted in SDC */
void
CDRMReceiver::saveSDCtoFile()
{
    static FILE *pFile = nullptr;

    if (pFile == nullptr)
        pFile = fopen("test/altfreq.dat", "w");

    if (pFile == NULL) {
        return;
    }

    Parameters.Lock();
    size_t inum = Parameters.AltFreqSign.vecMultiplexes.size();
    for (size_t z = 0; z < inum; z++)
    {
        fprintf(pFile, "sync:%d sr:", Parameters.AltFreqSign.vecMultiplexes[z].bIsSyncMultplx);

        for (int k = 0; k < 4; k++)
            fprintf(pFile, "%d", Parameters.AltFreqSign.vecMultiplexes[z].  veciServRestrict[k]);
        fprintf(pFile, " fr:");

        for (size_t kk = 0; kk < Parameters.AltFreqSign.vecMultiplexes[z].veciFrequencies.size(); kk++)
            fprintf(pFile, "%d ", Parameters.AltFreqSign.vecMultiplexes[z].  veciFrequencies[kk]);

        fprintf(pFile, " rID:%d sID:%d   /   ",
                Parameters.AltFreqSign.vecMultiplexes[z].iRegionID,
                Parameters.AltFreqSign.vecMultiplexes[z].iScheduleID);
    }
    Parameters.Unlock();
    fprintf(pFile, "\n");
    fflush(pFile);
}

void
CDRMReceiver::LoadSettings()
{
    if (pSettings == nullptr) return;
    CSettings& s = *pSettings;

#ifdef DREAM_EMBEDDED_MINIMAL
    /* Fixed-purpose receiver: retain only settings on the live DRM path. */
    Parameters.SetNewAudSampleRate(
        s.Get("Receiver", "samplerateaud", int(DEFAULT_SOUNDCRD_SAMPLE_RATE)));
    Parameters.SetNewSoundcardSigSampleRate(
        s.Get("Receiver", "sampleratesig", int(DEFAULT_SOUNDCRD_SAMPLE_RATE)));
    Parameters.SetNewSigUpscaleRatio(1);
    Parameters.SetNewSigDownscaleRatio(1);
    Parameters.FetchNewSampleRate();
    Parameters.bMeasurePSDAlways =
        s.Get("Receiver", "measurepsdalways", 0);
    SetInputDevice(s.Get("Receiver", "snddevin", string("embedded")));
    SetOutputDevice(s.Get("Receiver", "snddevout", string("checksum")));
#ifdef DREAM_CH32_LOW_MEMORY_CHANNEL_ESTIMATOR
	/* Keep Wiener filtering in time and frequency. Compact coefficient and
	 * phase tables preserve the filters while fitting the CH32 heap. */
	SetFreqInt(FWIENER);
	SetTimeInt(TWIENER);
#ifdef DREAM_CH32_NATIVE_PROFILE
    /* Offline comparison on identical recorded IQ, without the MCU's SRAM
       limit. Keep the live firmware's estimator unchanged. */
    const char* estimator = std::getenv("IQ_CHANNEL_ESTIMATOR");
    if (estimator)
    {
        SetFreqInt(std::strcmp(estimator, "dft-wiener") == 0 ? FDFTFILTER :
                   (std::strcmp(estimator, "wiener") == 0 ||
                    std::strcmp(estimator, "freq-wiener") == 0)
                       ? FWIENER : FLINEAR);
        SetTimeInt((std::strcmp(estimator, "dft-wiener") == 0 ||
                    std::strcmp(estimator, "wiener") == 0 ||
                    std::strcmp(estimator, "time-wiener") == 0)
                       ? TWIENER : TLINEAR);
    }
#endif
#else
	SetFreqInt(FWIENER);
	SetTimeInt(TWIENER);
#endif
    SetTiSyncTracType(TSENERGY);
    ReceiveData.SetFlippedSpectrum(false);
    const auto inputChannel = static_cast<EInChanSel>(
        s.Get("Receiver", "inchansel", int(CS_MIX_CHAN)));
    ReceiveData.SetInChanSel(inputChannel);
    WriteData.SetOutChanSel(CS_BOTH_BOTH);
    WriteData.MuteAudio(false);
    AudioSourceDecoder.SetReverbEffect(false);
    FreqSyncAcq.SetRecFilter(s.Get("Receiver", "filter", false));
    // Direct zero-IF input has already selected the RF channel. Look near
    // its known virtual IF and halve the FFT so capture can keep draining.
#if defined(DREAM_XHE_CODEC_FFMPEG) && !defined(USE_FRQOFFS_TRACK_GUARDCORR)
    const bool centered = inputChannel == CS_IQ_POS_ZERO_DIRECT;
#else
    const bool centered = false;
#endif
    FreqSyncAcq.SetSearchWindow(
        s.Get("command", "fracwincent", centered ? int(VIRTUAL_INTERMED_FREQ) : -1),
        s.Get("command", "fracwinsize", centered ? 900 : -1),
        centered ? 2 : NUM_BLOCKS_4_FREQ_ACQU);
    ChannelEstimation.SetIntCons(false);
#ifdef DREAM_CH32_MSC_ITERATIONS
    MSCMLCDecoder.SetNumIterations(DREAM_CH32_MSC_ITERATIONS);
#else
    MSCMLCDecoder.SetNumIterations(1);
#endif
#ifdef DREAM_CH32_NATIVE_PROFILE
    /* Compare FEC settings against identical IQ without rebuilding the host
       receiver or altering the live firmware's selected pass count. */
    if (const char* iterations = std::getenv("IQ_MSC_ITERATIONS")) {
        const int count = std::atoi(iterations);
        if (count >= 0 && count <= 4)
            MSCMLCDecoder.SetNumIterations(count);
    }
#endif
    SetReceiverMode(RM_DRM);
    Parameters.lenient_RSCI = false;
#else
    /* Serial Number */
    string sValue = s.Get("Receiver", "serialnumber");
    if (sValue != "")
    {
        // Pad to a minimum of 6 characters
        while (sValue.length() < 6)
            sValue += "_";
        Parameters.sSerialNumber = sValue;
    }

    Parameters.GenerateReceiverID();

    /* Data files directory */
    string sDataFilesDirectory = s.Get(
                                     "Receiver", "datafilesdirectory", Parameters.GetDataDirectory());
    Parameters.SetDataDirectory(sDataFilesDirectory);
    s.Put("Receiver", "datafilesdirectory", Parameters.GetDataDirectory());

    /* Receiver ------------------------------------------------------------- */

    /* Sound card audio sample rate, some settings below depends on this one */
    Parameters.SetNewAudSampleRate(s.Get("Receiver", "samplerateaud", int(DEFAULT_SOUNDCRD_SAMPLE_RATE)));

    /* Sound card signal sample rate, some settings below depends on this one */
    Parameters.SetNewSoundcardSigSampleRate(s.Get("Receiver", "sampleratesig", int(DEFAULT_SOUNDCRD_SAMPLE_RATE)));

    /* Signal upscale ratio */
    Parameters.SetNewSigUpscaleRatio(s.Get("Receiver", "sigupratio", int(1)));

    /* Signal upscale ratio */
    Parameters.SetNewSigDownscaleRatio(s.Get("Receiver", "sigdownratio", int(1)));

    /* Fetch new sample rate if any */
    Parameters.FetchNewSampleRate();

    /* if 0 then only measure PSD when RSCI in use otherwise always measure it */
    Parameters.bMeasurePSDAlways = s.Get("Receiver", "measurepsdalways", 0);

    /* Upstream RSCI if any */
    string str = s.Get("command", "rsiin");
    if (str == "") {

        /* Input from file if any */
        str = s.Get("command", string("fileio"));
        if (str == "") {
            /* Sound In device */
            str = s.Get("Receiver", "snddevin", string());
            if(str == "") {
                vector<string> vn,vd;
                EnumerateInputs(vn, vd, str);
            }
        }
    }
    SetInputDevice(str);

    /* Channel Estimation: Frequency Interpolation */
    SetFreqInt((ETypeIntFreq)s.Get("Receiver", "freqint", int(FWIENER)));

    /* Channel Estimation: Time Interpolation */
    SetTimeInt((ETypeIntTime)s.Get("Receiver", "timeint", int(TWIENER)));

#if defined(DREAM_SPLIT_OFDM_HOST) && !defined(DREAM_CH32H417)
    /* FPGA architecture experiment: select a deterministic channel profile
       without touching the user's persistent Dream settings.  The default is
       unchanged.  This is host-oracle plumbing, not an MCU runtime option. */
    if (const char* profile = std::getenv("DREAM_CHANNEL_PROFILE"))
    {
        if (std::strcmp(profile, "linear") == 0)
        {
            SetFreqInt(FLINEAR);
            SetTimeInt(TLINEAR);
        }
        else if (std::strcmp(profile, "dft-linear") == 0)
        {
            SetFreqInt(FDFTFILTER);
            SetTimeInt(TLINEAR);
        }
        else if (std::strcmp(profile, "linear-wiener") == 0)
        {
            SetFreqInt(FLINEAR);
            SetTimeInt(TWIENER);
        }
        else if (std::strcmp(profile, "wiener") != 0)
        {
#ifndef DREAM_EMBEDDED_MINIMAL
            fprintf(stderr, "Unknown DREAM_CHANNEL_PROFILE=%s; using configured profile\n",
                    profile);
#endif
        }
    }
#endif

    /* Time Sync Tracking */
    SetTiSyncTracType((ETypeTiSyncTrac)s.Get("Receiver", "timesync", int(TSENERGY)));

    /* Flip spectrum flag */
    ReceiveData.SetFlippedSpectrum(s.Get("Receiver", "flipspectrum", false));

    /* Input channel selection */
    ReceiveData.SetInChanSel((EInChanSel)s.Get("Receiver", "inchansel", int(CS_MIX_CHAN)));

    /* Output channel selection */
    WriteData.SetOutChanSel((EOutChanSel)s.Get("Receiver", "outchansel", int(CS_BOTH_BOTH)));

    /* AM Parameters */

    /* AGC */
    AMDemodulation.SetAGCType((EAmAgcType)s.Get("AM Demodulation", "agc", 0));

    /* noise reduction */
    AMDemodulation.SetNoiRedType((ENoiRedType)s.Get("AM Demodulation", "noisered", 0));

#ifdef HAVE_SPEEX
    /* noise reduction level */
    AMDemodulation.SetNoiRedLevel(s.Get("AM Demodulation", "noiseredlvl", -12));
#endif

    /* pll enabled/disabled */
    AMDemodulation.EnablePLL(s.Get("AM Demodulation", "enablepll", 0));

    /* auto frequency acquisition */
    AMDemodulation.EnableAutoFreqAcq(s.Get("AM Demodulation", "autofreqacq", 0));

    /* demodulation type and bandwidth */
    EDemodType eDemodType = (EDemodType)s.Get("AM Demodulation", "demodulation", DT_AM);
    iBwAM = s.Get("AM Demodulation", "filterbwam", 10000);
    iBwUSB = s.Get("AM Demodulation", "filterbwusb", 5000);
    iBwLSB = s.Get("AM Demodulation", "filterbwlsb", 5000);
    iBwCW = s.Get("AM Demodulation", "filterbwcw", 150);
    iBwFM = s.Get("AM Demodulation", "filterbwfm", 6000);

    /* Load user's saved filter bandwidth and demodulation type */
    SetAMDemodType(eDemodType);

    /* Sound Out device */
    str = s.Get("Receiver", "snddevout", string());
    if(str == "") {
        vector<string> vn,vd;
        EnumerateOutputs(vn, vd, str);
    }
    SetOutputDevice(str);

    str = s.Get("command", "rciout");
    if (str != "")
        pUpstreamRSCI->SetDestination(str);

    /* downstream RSCI */
    string rsiout = s.Get("command", "rsiout", string(""));
    string rciin = s.Get("command", "rciin", string(""));
    if(rsiout != "" || rciin != "")
    {
        istringstream cc(rciin);
        vector<string> rci;
        while(cc >> str)
        {
            rci.push_back(str);
        }
        istringstream ss(rsiout);
        size_t n=0;
        while(ss >> str)
        {
            char profile = str[0];
            string dest = str.substr(2);
            if(rci.size()>n)
            {
                downstreamRSCI.AddSubscriber(dest, profile, rci[n]);
                n++;
            }
            else
            {
                downstreamRSCI.AddSubscriber(dest, profile);
            }
        }
        for(; n<rci.size(); n++)
            downstreamRSCI.AddSubscriber("", ' ', rci[n]);
    }
    /* RSCI File Recording */
    str = s.Get("command", "rsirecordprofile");
    string s2 = s.Get("command", "rsirecordtype");
    if (str != "" || s2 != "")
        downstreamRSCI.SetRSIRecording(Parameters, true, str[0], s2);

    /* IQ File Recording */
    if (s.Get("command", "recordiq", false))
        WriteIQFile.StartRecording(Parameters);

    /* Mute audio flag */
    WriteData.MuteAudio(s.Get("Receiver", "muteaudio", false));

    /* Output to File */
    str = s.Get("command", "writewav");
    if (str != "")
    {
        WriteData.Init(Parameters); /* Needed for iAudSampleRate initialization */
        WriteData.StartWriteWaveFile(str);
    }

    /* Reverberation flag */
    AudioSourceDecoder.SetReverbEffect(s.Get("Receiver", "reverb", true));

    /* Bandpass filter flag */
    FreqSyncAcq.SetRecFilter(s.Get("Receiver", "filter", false));

    /* Set parameters for frequency acquisition search window */
    const _REAL rFreqAcSeWinCenter = s.Get("command", "fracwincent", -1);
    const _REAL rFreqAcSeWinSize = s.Get("command", "fracwinsize", -1);
    FreqSyncAcq.SetSearchWindow(rFreqAcSeWinCenter, rFreqAcSeWinSize);

    /* Modified metrics flag */
    ChannelEstimation.SetIntCons(s.Get("Receiver", "modmetric", false));

    /* Number of iterations for MLC setting */
    MSCMLCDecoder.SetNumIterations(s.Get("Receiver", "mlciter", 1));

    /* Receiver mode (DRM, AM, FM) */
    SetReceiverMode(ERecMode(s.Get("Receiver", "mode", int(0))));

    /* Tuned Frequency */
    Parameters.SetFrequency(s.Get("Receiver", "frequency", 0), GetReceiverMode() == RM_DRM);

    /* Front-end - combine into Hamlib? */
    CFrontEndParameters& FrontEndParameters = Parameters.FrontEndParameters;

    FrontEndParameters.eSMeterCorrectionType =
        CFrontEndParameters::ESMeterCorrectionType(s.Get("FrontEnd", "smetercorrectiontype", 0));

    FrontEndParameters.rSMeterBandwidth = s.Get("FrontEnd", "smeterbandwidth", (_REAL) 0.0);

    FrontEndParameters.rDefaultMeasurementBandwidth = s.Get("FrontEnd", "defaultmeasurementbandwidth", 0);

    FrontEndParameters.bAutoMeasurementBandwidth = s.Get("FrontEnd", "automeasurementbandwidth", true);

    FrontEndParameters.rCalFactorDRM = s.Get("FrontEnd", "calfactordrm", (_REAL) 0.0);

    FrontEndParameters.rCalFactorAM = s.Get("FrontEnd", "calfactoram", (_REAL) 0.0);

    FrontEndParameters.rIFCentreFreq = s.Get("FrontEnd", "ifcentrefrequency", (_REAL(DEFAULT_SOUNDCRD_SAMPLE_RATE) / 4));

    FrontEndParameters.rTunerFrequencyOffset = s.Get("FrontEnd", "tunerfreqoffset", (_REAL) 0.0);

    /* Latitude string (used to be just for log file) */
    double latitude, longitude;
    latitude = s.Get("GPS", "latitude", s.Get("Logfile", "latitude", (_REAL) 1000.0));
    /* Longitude string */
    longitude = s.Get("GPS", "longitude", s.Get("Logfile", "longitude", (_REAL) 1000.0));
    Parameters.Lock();
    if(-90.0 <= latitude && latitude <= 90.0 && -180.0 <= longitude  && longitude <= 180.0)
    {
        Parameters.gps_data.set = LATLON_SET;
        Parameters.gps_data.fix.latitude = latitude;
        Parameters.gps_data.fix.longitude = longitude;
    }
    else {
        Parameters.gps_data.set = 0;
    }
    bool use_gpsd = s.Get("GPS", "usegpsd", false);
    Parameters.use_gpsd=use_gpsd;
    string host = s.Get("GPS", "host", string("localhost"));
    Parameters.gps_host = host;
    Parameters.gps_port = s.Get("GPS", "port", string("2947"));
    if(use_gpsd)
        Parameters.restart_gpsd=true;

    bool permissive = s.Get("command", "permissive", false);
    Parameters.lenient_RSCI = permissive;

    Parameters.Unlock();
#ifdef _WIN32
    SetDarkMode();
#endif
#endif
}

void
CDRMReceiver::SaveSettings()
{
    if (pSettings == nullptr) return;
    CSettings& s = *pSettings;

#ifdef DREAM_EMBEDDED_MINIMAL
    /* Flash-only firmware has no persistent settings backend. Keeping the
       desktop serializer here retains formatting, file and AM-only code. */
    (void)s;
    return;
#else
    s.Put("Receiver", "mode", int(eReceiverMode));

    /* Receiver ------------------------------------------------------------- */

    /* Fetch new sample rate if any */
    Parameters.FetchNewSampleRate();

    /* Sound card audio sample rate */
    s.Put("Receiver", "samplerateaud", Parameters.GetAudSampleRate());

    /* Sound card signal sample rate */
    s.Put("Receiver", "sampleratesig", Parameters.GetSoundCardSigSampleRate());

    /* Signal upscale ratio */
    s.Put("Receiver", "sigupratio", Parameters.GetSigUpscaleRatio());

    /* Signal downscale ratio */
    s.Put("Receiver", "sigdownratio", Parameters.GetSigDownscaleRatio());

    /* if 0 then only measure PSD when RSCI in use otherwise always measure it */
    s.Put("Receiver", "measurepsdalways", Parameters.bMeasurePSDAlways);

    /* Channel Estimation: Frequency Interpolation */
    s.Put("Receiver", "freqint", GetFrequencyInterpolationAlgorithm());

    /* Channel Estimation: Time Interpolation */
    s.Put("Receiver", "timeint", GetTimeInterpolationAlgorithm());

    /* Time Sync Tracking */
    s.Put("Receiver", "timesync", GetTiSyncTracType());

    /* Flip spectrum flag */
    s.Put("Receiver", "flipspectrum", ReceiveData.GetFlippedSpectrum());

    /* Input channel selection */
    s.Put("Receiver", "inchansel", ReceiveData.GetInChanSel());

    /* Output channel selection */
    s.Put("Receiver", "outchansel",  WriteData.GetOutChanSel());

    /* Mute audio flag */
    s.Put("Receiver", "muteaudio", WriteData.GetMuteAudio());

    /* Reverberation */
    s.Put("Receiver", "reverb", AudioSourceDecoder.GetReverbEffect());

    /* Bandpass filter flag */
    s.Put("Receiver", "filter", FreqSyncAcq.GetRecFilter());

    /* Modified metrics flag */
    s.Put("Receiver", "modmetric", ChannelEstimation.GetIntCons());

    /* Sound In device - don't save files, only devices */
    string indev = ReceiveData.GetSoundInterface();
    FileTyper::type t = FileTyper::resolve(indev);
    if (t == FileTyper::unrecognised) {
        s.Put("Receiver", "snddevin", indev);
    }

    /* Sound Out device */
    s.Put("Receiver", "snddevout", WriteData.GetSoundInterface());
    /* Number of iterations for MLC setting */
    s.Put("Receiver", "mlciter", MSCMLCDecoder.GetInitNumIterations());

    /* Tuned Frequency */
    s.Put("Receiver", "frequency", Parameters.GetFrequency());

    /* AM Parameters */

    /* AGC */
    s.Put("AM Demodulation", "agc", AMDemodulation.GetAGCType());

    /* noise reduction */
    s.Put("AM Demodulation", "noisered", AMDemodulation.GetNoiRedType());

#ifdef HAVE_SPEEX
    /* noise reduction level */
    s.Put("AM Demodulation", "noiseredlvl", AMDemodulation.GetNoiRedLevel());
#endif

    /* pll enabled/disabled */
    s.Put("AM Demodulation", "enablepll", AMDemodulation.PLLEnabled());

    /* auto frequency acquisition */
    s.Put("AM Demodulation", "autofreqacq", AMDemodulation.AutoFreqAcqEnabled());

    /* demodulation */
    s.Put("AM Demodulation", "demodulation", AMDemodulation.GetDemodType());

    s.Put("AM Demodulation", "filterbwam", iBwAM);
    s.Put("AM Demodulation", "filterbwusb", iBwUSB);
    s.Put("AM Demodulation", "filterbwlsb", iBwLSB);
    s.Put("AM Demodulation", "filterbwcw", iBwCW);
    s.Put("AM Demodulation", "filterbwfm", iBwFM);

    /* Front-end - combine into Hamlib? */
    s.Put("FrontEnd", "smetercorrectiontype", int(Parameters.FrontEndParameters.eSMeterCorrectionType));

    s.Put("FrontEnd", "smeterbandwidth", int(Parameters.FrontEndParameters.rSMeterBandwidth));

    s.Put("FrontEnd", "defaultmeasurementbandwidth", int(Parameters.FrontEndParameters.rDefaultMeasurementBandwidth));

    s.Put("FrontEnd", "automeasurementbandwidth", Parameters.FrontEndParameters.bAutoMeasurementBandwidth);

    s.Put("FrontEnd", "calfactordrm", int(Parameters.FrontEndParameters.rCalFactorDRM));

    s.Put("FrontEnd", "calfactoram", int(Parameters.FrontEndParameters.rCalFactorAM));

    s.Put("FrontEnd", "ifcentrefrequency", int(Parameters.FrontEndParameters.rIFCentreFreq));

    s.Put("FrontEnd", "tunerfreqoffset", int(Parameters.FrontEndParameters.rTunerFrequencyOffset));

    if (pTuner)
        pTuner->SaveSettings(s);
    /* Serial Number */
    s.Put("Receiver", "serialnumber", Parameters.sSerialNumber);

    s.Put("Receiver", "datafilesdirectory", Parameters.GetDataDirectory());

    /* GPS */
    if(Parameters.gps_data.set & LATLON_SET) {
        s.Put("GPS", "latitude", (_REAL) Parameters.gps_data.fix.latitude);
        s.Put("GPS", "longitude", (_REAL) Parameters.gps_data.fix.longitude);
    }
    s.Put("GPS", "usegpsd", Parameters.use_gpsd);
    s.Put("GPS", "host", Parameters.gps_host);
    s.Put("GPS", "port", Parameters.gps_port);
#endif
}

void CConvertAudio::InitInternal(CParameter& Parameters)
{
    iInputBlockSize = Parameters.CellMappingTable.iSymbolBlockSize;
    iOutputBlockSize = 2*iInputBlockSize;
    iMaxOutputBlockSize = 2 * int((_REAL) Parameters.GetAudSampleRate() * (_REAL) 0.4 /* 400 ms */);
}

void CConvertAudio::ProcessDataInternal(CParameter& Parameters)
{
    (void)Parameters;
    for (int i = 0; i < this->iInputBlockSize; i++)
    {
        (*this->pvecOutputData)[2*i] = _SAMPLE((*this->pvecInputData)[i]);
        (*this->pvecOutputData)[2*i+1] = _SAMPLE((*this->pvecInputData)[i]);
    }
}
