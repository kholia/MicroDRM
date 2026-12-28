/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Frequency synchronization acquisition (FFT-based)
 *
 * The input data is not modified by this module, it is just a measurement
 * of the frequency offset. The data is fed through this module.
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

#include "FreqSyncAcq.h"
#include "../matlib/MatlibSigProToolbox.h"
#include <cstdio>
#include <cstdlib>
#ifdef DREAM_CH32H417
# include "dream_ch32_overlay.h"
/* Live capture can defer a search FFT until its bounded input queue has
   runway. Offline/host receivers retain the original search cadence. */
extern "C" int dream_ch32_acquisition_fft_ready(void) __attribute__((weak));
#if defined(__riscv)
/* Non-blocking live diagnostics: PSD decisions, accepted pilot triplets,
   and the latest accepted frequency in Hz at the decoder input. */
extern "C" {
volatile unsigned dream_ch32_freq_acq_decisions;
volatile unsigned dream_ch32_freq_acq_matches;
volatile int dream_ch32_freq_acq_hz;
}
#endif
#endif

CFreqSyncAcq::~CFreqSyncAcq()
{
#ifdef DREAM_CH32H417
	ReleaseAcquisitionStorage();
#endif
}

/* Implementation *************************************************************/
void CFreqSyncAcq::ProcessDataInternal(CParameter& Parameters)
{
	int			i;
	int			iMaxIndex=0;
	CReal		rMaxValue = 0.0;
	//int			iDiffTemp;
	//CReal		rLevDiff;
	bool	bNoPeaksLeft;

	Parameters.Lock(); 

	/* OPH: update free-running symbol counter */
	iFreeSymbolCounter++;
	if (iFreeSymbolCounter >= Parameters.CellMappingTable.iNumSymPerFrame)
	{
		iFreeSymbolCounter = 0;
        bUnlockedFrameBoundary = true;
	}

	if (bAquisition)
	{

		/* Do not transfer any data to the next block if no frequency
		   acquisition was successfully done */
		iOutputBlockSize = 0;

		/* Add new samples to a circular history.  The former shift register
		   copied almost the full 18k-sample history on every input block. */
		for (i = 0; i < iInputBlockSize; i++)
		{
			vecrFFTHistory[iHistoryWritePos] = (*pvecInputData)[i];
			if (++iHistoryWritePos == iHistBufSize)
				iHistoryWritePos = 0;
		}


		/* Start algorithm when history memory is filled -------------------- */
		/* Wait until history memory is filled for the first FFT operation.
		   ("> 1" since, e.g., if we would have only one buffer, we can start
		   immediately) */
		if (iAquisitionCounter > 1)
		{
			/* Decrease counter */
			iAquisitionCounter--;
		}
		else
		{
#ifdef DREAM_CH32H417
			/* Always accept the input into the rolling history above, but do
			   not pile another FFT/search burst on top of a timing-sync burst.
			   No spectrum was computed, so leave PSD sums/averaging counters
			   untouched. There is no output while acquiring in either case. */
			if (dream_ch32_acquisition_fft_ready &&
				!dream_ch32_acquisition_fft_ready())
			{
				Parameters.Unlock();
				return;
			}
#endif
			/* Read the newest FFT window chronologically. */
			int iHistoryReadPos = iHistoryWritePos +
				iHistBufSize - iFrAcFFTSize;
			if (iHistoryReadPos >= iHistBufSize)
				iHistoryReadPos -= iHistBufSize;

			/* Calculate power spectrum (X = real(F)^2 + imag(F)^2) */
		#ifdef DREAM_PORTABLE_FFT
			FftRealPowerHammingCircular(vecrFFTHistory, iHistoryReadPos,
				iFrAcFFTSize, vecrSqMagFFTOut, FftPlan);
		#else
			for (i = 0; i < iFrAcFFTSize; i++)
			{
				vecrFFTInput[i] = vecrFFTHistory[iHistoryReadPos] *
					vecrHammingWin[i];
				if (++iHistoryReadPos == iHistBufSize)
					iHistoryReadPos = 0;
			}
			vecrSqMagFFTOut =
				SqMag(rfft(vecrFFTInput, FftPlan));
		#endif

			/* Accumulate a batch for the PSD estimate.  A sliding average kept
			   thirteen complete spectra solely to subtract the oldest one.  Batch
			   averaging has identical first-lock math and uses one spectrum. */
			for (i = 0; i < iHalfBuffer; i++)
				vecrPSDSum[i] += vecrSqMagFFTOut[i];

			/* Wait until we have sufficient data for averaging */
			if (iAverageCounter > 1)
			{
				/* Decrease counter */
				iAverageCounter--;
			}
			else
			{
				/* Analyze the accumulated spectrum in place; the per-frame FFT
				   output remains available for the next batch. */
				iAverageCounter = AcquisitionAverageBlocks();
				CRealVector& vecrPSD = vecrPSDSum;


				/* -------------------------------------------------------------
				   Low pass filtering over frequency axis. We do the filtering
				   from both sides, once from right to left and then from left
				   to the right side. Afterwards, these results are averaged
				   This way, the noise floor is estimated */

// TODO: Introduce offset to debar peak at DC frequency (cause by DC offset of
// sound cards). Set "iStartFilt" in Init() routine!
const int iStartFilt = 0; // <- no offset right now

				/* Store the left-to-right pass in the result vector. */
				vecrFiltRes[iStartFilt] = vecrPSD[iStartFilt];
				for (i = iStartFilt + 1; i < iHalfBuffer; i++)
				{
					vecrFiltRes[i] = (vecrFiltRes[i - 1] - vecrPSD[i]) *
						LAMBDA_FREQ_IIR_FILT + vecrPSD[i];
				}

				/* The reverse pass needs only its preceding scalar.  Average it
				   into the stored forward result as we walk back. */
				CReal rFiltRight = vecrPSD[iHalfBuffer - 1];
				vecrFiltRes[iHalfBuffer - 1] =
					(vecrFiltRes[iHalfBuffer - 1] + rFiltRight) * (CReal) 0.5;
				for (i = iHalfBuffer - 2; i >= iStartFilt; i--)
				{
					rFiltRight = (rFiltRight - vecrPSD[i]) *
						LAMBDA_FREQ_IIR_FILT + vecrPSD[i];
					vecrFiltRes[i] = (vecrFiltRes[i] + rFiltRight) *
						(CReal) 0.5;
				}

#ifdef _DEBUG_
#if 0
/* Stores curves for PSD estimation and filtering */
FILE* pFile2 = fopen("test/freqacqFilt.dat", "w");
for (i = 0; i < iHalfBuffer; i++)
	fprintf(pFile2, "%e %e\n", vecrPSD[i], vecrFiltRes[i]);
fclose(pFile2);
#endif
#endif

				/* Equalize PSD by "noise floor estimate" */
				for (i = 0; i < iHalfBuffer; i++)
				{
					/* Make sure we do not devide by zero */
					if (vecrFiltRes[i] != 0.0)
						vecrPSD[i] /= vecrFiltRes[i];
					else
						vecrPSD[i] = 0.0;
				}

				/* Correlate the pilot triplet, reject single-tone candidates,
				   and select the maximum in one streaming pass.  The former
				   implementation materialized a complete correlation vector and
				   a complete index vector, then swept both several more times. */
				bNoPeaksLeft = true;
#if defined(DREAM_CH32H417) && defined(__riscv)
				++dream_ch32_freq_acq_decisions;
#endif
				for (i = iStartDCSearch; i < iEndDCSearch; i++)
				{
					CReal rPilot0 = vecrPSD[i + veciTableFreqPilots[0]];
					CReal rPilot1 = vecrPSD[i + veciTableFreqPilots[1]];
					CReal rPilot2 = vecrPSD[i + veciTableFreqPilots[2]];
					const CReal rCorrelation = rPilot0 + rPilot1 + rPilot2;
					/* Written this way deliberately: NaNs failed the original
					   strict-greater candidate test and must still be rejected. */
					if (!(rCorrelation > rPeakBoundFiltToSig))
						continue;

					if (rPilot0 > rPilot1)
					{
						const CReal swap = rPilot0;
						rPilot0 = rPilot1;
						rPilot1 = swap;
					}
					if (rPilot1 > rPilot2)
					{
						const CReal swap = rPilot1;
						rPilot1 = rPilot2;
						rPilot2 = swap;
					}
					if (rPilot0 > rPilot1)
					{
						const CReal swap = rPilot0;
						rPilot0 = rPilot1;
						rPilot1 = swap;
					}

					if ((rPilot1 / rPilot2 < MAX_RAT_PEAKS_AT_PIL_POS_HIGH) &&
						(rPilot0 / rPilot2 < MAX_RAT_PEAKS_AT_PIL_POS_LOW))
						continue;

					/* >= preserves the old last-candidate tie behavior. */
					if (bNoPeaksLeft || rCorrelation >= rMaxValue)
					{
						bNoPeaksLeft = false;
						iMaxIndex = i;
						rMaxValue = rCorrelation;
					}
				}

				if (bNoPeaksLeft == false)
				{


						/* -----------------------------------------------------
						   An acquisition frequency offest estimation was
						   found */
						/* Calculate frequency offset and set global parameter
						   for offset */
						Parameters.rFreqOffsetAcqui =
							(_REAL) iMaxIndex / iFrAcFFTSize;
#if defined(DREAM_CH32H417) && defined(__riscv)
						++dream_ch32_freq_acq_matches;
						dream_ch32_freq_acq_hz = static_cast<int>(
							Parameters.rFreqOffsetAcqui * Parameters.GetSigSampleRate());
#endif
#ifndef DREAM_ESP32
						if (std::getenv("DREAM_TRACE_FREQ_ACQ") != nullptr)
							std::fprintf(stderr,
								"freq-acq: bin=%d fft=%d detected=%.3f-Hz correction=%.3f-Hz target=%.3f-Hz\n",
								iMaxIndex, iFrAcFFTSize,
								double(Parameters.rFreqOffsetAcqui * Parameters.GetSigSampleRate()),
								double((Parameters.rFreqOffsetAcqui - rInternIFNorm) * Parameters.GetSigSampleRate()),
								double(rInternIFNorm * Parameters.GetSigSampleRate()));
#endif

						/* Reset acquisition flag */
						bAquisition = false;


						/* Send out the data stored for FFT calculation ----- */
						/* This does not work for bandpass filter. TODO: make
						   this possible for bandpass filter, too */
						if (bUseRecFilter == false)
						{
#ifdef DREAM_FREQ_ACQ_DROP_HISTORY
							/* Replaying the pre-lock history forces the downstream FIFO
							   to retain about 144 KiB of complex samples at 48 kHz.
							   Its carrier phase is arbitrary, so start clean on the next
							   block and exchange 384 ms of latency for that SRAM. */
							iOutputBlockSize = 0;
							cCurExp = _COMPLEX(1.0, 0.0);
#else
							iOutputBlockSize = iHistBufSize;

							/* Frequency offset correction */
							const _REAL rNormCurFreqOffsFst = (_REAL) 2.0 * crPi *
								(Parameters.rFreqOffsetAcqui - rInternIFNorm);
							const _COMPLEX cAcqExpStep =
								_COMPLEX(Cos(rNormCurFreqOffsFst),
									Sin(-rNormCurFreqOffsFst));
							_COMPLEX cAcqExp = _COMPLEX(1.0, 0.0);

							for (i = 0; i < iHistBufSize; i++)
							{
								/* Mix with a recurrent oscillator.  The former loop
								   evaluated sin/cos twice for every history sample. */
								int iHistoryIndex = iHistoryWritePos + i;
								if (iHistoryIndex >= iHistBufSize)
									iHistoryIndex -= iHistBufSize;
								(*pvecOutputData)[i] = vecrFFTHistory[iHistoryIndex] *
									cAcqExp;
								cAcqExp *= cAcqExpStep;
							}

							/* Init "exp-step" for regular frequency shift which
							   is used in tracking mode to get contiuous mixing
							   signal */
							cCurExp = cAcqExp;
#endif
						}
#ifdef DREAM_CH32H417
							ReleaseAcquisitionStorage();
#endif
						}

					/* A failed decision starts a fresh non-overlapping batch.  A
				   successful decision will be cleared by StartAcquisition(). */
				if (bAquisition)
					vecrPSDSum.Reset((CReal) 0.0);
			}
		}
	}
	else
	{
		/* If synchronized DRM input stream is used, overwrite the detected
		   frequency offest estimate by the desired frequency, because we know
		   this value */
		if (bSyncInput)
		{
			Parameters.rFreqOffsetAcqui =
				(_REAL) Parameters.CellMappingTable.iIndexDCFreq / Parameters.CellMappingTable.iFFTSizeN;
		}

		/* Use the same block size as input block size */
		iOutputBlockSize = iInputBlockSize;


		/* Frequency offset correction -------------------------------------- */
		/* Total frequency offset from acquisition and tracking (we calculate
		   the normalized frequency offset) */
		const _REAL rNormCurFreqOffset =
			(_REAL) 2.0 * crPi * (Parameters.rFreqOffsetAcqui +
			Parameters.rFreqOffsetTrack - rInternIFNorm);

		/* New rotation vector for exp() calculation */
		const _COMPLEX cExpStep =
			_COMPLEX(Cos(rNormCurFreqOffset), Sin(rNormCurFreqOffset));

		/* Input data is real, make complex and compensate for frequency
		   offset */
		for (i = 0; i < iOutputBlockSize; i++)
		{
			(*pvecOutputData)[i] = (*pvecInputData)[i] * Conj(cCurExp);

			/* Rotate exp-pointer on step further by complex multiplication with
			   precalculated rotation vector cExpStep. This saves us from
			   calling sin() and cos() functions all the time (iterative
			   calculation of these functions) */
			cCurExp *= cExpStep;
		}


		/* Bandpass filter -------------------------------------------------- */
		if (bUseRecFilter)
			BPFilter.Process(*pvecOutputData);

	}
	Parameters.Unlock(); 
}

void CFreqSyncAcq::InitInternal(CParameter& Parameters)
{
#ifdef DREAM_CH32H417
	/* A parameter-driven reinit can occur before a prior acquisition finishes.
	   Tear it down first so resize never needs old and new FFT worksets live.

	   Wave-mode and spectrum-occupancy updates also reinitialize this module
	   after frequency acquisition has completed.  Those tracking-only reinits
	   must not recreate the acquisition FFT workset: doing so permanently kept
	   ownership of the FDK bulk overlay and the MSC path consequently discarded
	   every cell while FAC and SDC continued to decode. */
	ReleaseAcquisitionStorage();
	if (bAquisition)
		dream_ch32_acquisition_overlay_begin();
#endif
	Parameters.Lock(); 

	/* Get sample rate */
	const int iSampleRate = Parameters.GetSigSampleRate();

	/* Needed for calculating offset in Hertz in case of synchronized input
	   (for simulation) */
	iFFTSize = Parameters.CellMappingTable.iFFTSizeN;

	/* We using parameters from robustness mode B as pattern for the desired
	   frequency pilot positions */
	veciTableFreqPilots[0] =
		iTableFreqPilRobModB[0][0] * iAcquisitionBlocks;
	veciTableFreqPilots[1] =
		iTableFreqPilRobModB[1][0] * iAcquisitionBlocks;
	veciTableFreqPilots[2] =
		iTableFreqPilRobModB[2][0] * iAcquisitionBlocks;

	/* Size of FFT */
	iFrAcFFTSize = ADJ_FOR_SRATE(RMB_FFT_SIZE_N, iSampleRate) * iAcquisitionBlocks;


	/* -------------------------------------------------------------------------
	   Set start- and endpoint of search window for DC carrier after the
	   correlation with the known pilot structure */
	/* Normalize the desired position and window size which are in Hertz */
	const _REAL rNormDesPos   = rCenterFreq < 0.0 ? 0.5 : rCenterFreq / iSampleRate * 2;
	const _REAL rNormHalfWinSize = rWinSize < 0.0 ? 0.5 : rWinSize    / iSampleRate;

	/* Length of the half of the spectrum of real input signal (the other half
	   is the same because of the real input signal). We have to consider the
	   Nyquist frequency ("iFrAcFFTSize" is always even!) */
	iHalfBuffer = iFrAcFFTSize / 2 + 1;

	/* Search window is smaller than haft-buffer size because of correlation
	   with pilot positions */
	iSearchWinSize = iHalfBuffer - veciTableFreqPilots[2];

	/* Calculate actual indices of start and end of search window */
	iStartDCSearch =
		(int) Floor((rNormDesPos - rNormHalfWinSize) * iHalfBuffer);
	iEndDCSearch = (int) Ceil((rNormDesPos + rNormHalfWinSize) * iHalfBuffer);

	/* Check range. If out of range -> correct */
	if (!((iStartDCSearch > 0) && (iStartDCSearch < iSearchWinSize)))
		iStartDCSearch = 0;

	if (!((iEndDCSearch > 0) && (iEndDCSearch < iSearchWinSize)))
		iEndDCSearch = iSearchWinSize;

	/* Set bound for ratio between filtered signal to signal. Use a lower bound
	   if the search window is smaller */
	if (((_REAL) iEndDCSearch - iStartDCSearch) / iHalfBuffer < (_REAL) 0.042)
		rPeakBoundFiltToSig = PEAK_BOUND_FILT2SIGNAL_0_042;
	else
		rPeakBoundFiltToSig = PEAK_BOUND_FILT2SIGNAL_1;


	/* Init vectors and FFT-plan -------------------------------------------- */
	/* Allocate memory for FFT-histories and init with zeros */
	iHistBufSize = iFrAcFFTSize * NUM_BLOCKS_USED_FOR_AV;
#ifdef DREAM_CH32H417
	if (bAquisition)
	{
#endif
	vecrFFTHistory.Init(iHistBufSize, (_REAL) 0.0);
	iHistoryWritePos = 0;
#ifndef DREAM_PORTABLE_FFT
	vecrFFTInput.Init(iFrAcFFTSize);
#endif
	vecrSqMagFFTOut.Init(iHalfBuffer);

	/* Init vector for bidirectional frequency filtering */
	vecrFiltRes.Init(iHalfBuffer);

	/* Init plans for FFT (faster processing of Fft and Ifft commands) */
	/* Portable real FFT packs even/odd samples into an N/2 complex plan. */
#ifdef DREAM_PORTABLE_FFT
	FftPlan.Init(iFrAcFFTSize / 2, CFftPlans::FP_FFTPlForw);
#else
	FftPlan.Init(iFrAcFFTSize, CFftPlans::FP_FFTPlForw);
#endif

	/* One accumulated PSD replaces thirteen historical spectra plus their sum. */
	vecrPSDSum.Init(iHalfBuffer, (CReal) 0.0);

#ifdef DREAM_CH32H417
	bAcquisitionStorageAllocated = true;
	dream_ch32_acquisition_overlay_end_allocations();
	}
#endif


	/* Frequency correction */
	/* Start with phase null (arbitrary) */
	cCurExp = (_REAL) 1.0;
	rInternIFNorm = (_REAL) Parameters.CellMappingTable.iIndexDCFreq / iFFTSize;


	/* Init bandpass filter object */
	/* The embedded zero-IF path normally disables this optional filter.  Its
	   polyphase state is sizeable, so do not allocate it merely to leave it
	   dormant for the receiver's lifetime. */
	if (bUseRecFilter)
		BPFilter.Init(iSampleRate, Parameters.CellMappingTable.iSymbolBlockSize,
			VIRTUAL_INTERMED_FREQ, Parameters.GetSpectrumOccup(),
			CDRMBandpassFilt::FT_RECEIVER);


	/* Define block-sizes for input (The output block size is set inside
	   the processing routine, therefore only a maximum block size is set
	   here) */
	iInputBlockSize = Parameters.CellMappingTable.iSymbolBlockSize;

	/* We have to consider that the next module can take up to two symbols per
	   step. This can be satisfied by multiplying with "3". Desktop builds also
	   replay the FFT history; the SRAM target deliberately starts with the next
	   fresh block after acquisition. */
#ifdef DREAM_CH32H417
	/* TimeSync can request two symbols after a timing correction, but the
	   receiver scheduler invokes this producer before TimeSync.  The third
	   symbol is therefore real producer-before-consumer runway, not circular-
	   buffer wraparound waste.  Two symbols let the next ProcessDataInternal()
	   write one complete complex symbol past FreqSyncAcqBuf and into allocator
	   metadata when TimeSync has not drained the prior pair yet.

	   Allocate for the largest 48 kHz DRM symbol from the start. Acquisition
	   commonly probes mode C (960 samples) before selecting mode A or B (1280
	   samples). Resizing 23,040 bytes to 30,720 bytes after lock can fail even
	   with enough aggregate SRAM because the exact-size allocator is then
	   fragmented. Keeping this stable also removes a hot-path allocation. */
	iMaxOutputBlockSize = 3 * ADJ_FOR_SRATE(1280, iSampleRate);
#else
	iMaxOutputBlockSize = 3 * Parameters.CellMappingTable.iSymbolBlockSize;
#endif
#ifndef DREAM_FREQ_ACQ_DROP_HISTORY
	iMaxOutputBlockSize += iHistBufSize;
#endif

	/* OPH: init free-running symbol counter */
	iFreeSymbolCounter = 0;
    bUnlockedFrameBoundary = false;


	Parameters.Unlock(); 
}

void CFreqSyncAcq::SetSearchWindow(_REAL rNewCenterFreq, _REAL rNewWinSize,
                                 int acquisitionBlocks)
{
	/* Set internal parameters */
	rCenterFreq = rNewCenterFreq;
	rWinSize = rNewWinSize;
	iAcquisitionBlocks = acquisitionBlocks;

	/* Set flag to initialize the module to the new parameters */
	SetInitFlag();
}

void CFreqSyncAcq::StartAcquisition()
{
	/* Set flag so that the actual acquisition routine is entered */
	bAquisition = true;

	/* Reset (or init) counters */
	iAquisitionCounter = iAcquisitionBlocks;
	iAverageCounter = AcquisitionAverageBlocks();
	vecrPSDSum.Reset((CReal) 0.0);

	/* Reset FFT-history */
	vecrFFTHistory.Reset((_REAL) 0.0);
	iHistoryWritePos = 0;
}

void CFreqSyncAcq::StopAcquisition()
{
	bAquisition = false;
#ifdef DREAM_CH32H417
	ReleaseAcquisitionStorage();
#endif
}

#ifdef DREAM_CH32H417
void CFreqSyncAcq::ReleaseAcquisitionStorage()
{
	if (!bAcquisitionStorageAllocated)
		return;
	FftPlan.Release();
	vecrFFTHistory.Free();
#ifndef DREAM_PORTABLE_FFT
	vecrFFTInput.Free();
#endif
	vecrSqMagFFTOut.Free();
	vecrPSDSum.Free();
	vecrFiltRes.Free();
	bAcquisitionStorageAllocated = false;
	dream_ch32_acquisition_overlay_release();
}
#endif

bool CFreqSyncAcq::GetUnlockedFrameBoundary()
{
    if (bUnlockedFrameBoundary)
    {
        bUnlockedFrameBoundary = false;
        return true;
    }
    return false;
}
