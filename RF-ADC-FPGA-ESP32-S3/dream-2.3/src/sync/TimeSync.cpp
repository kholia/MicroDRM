/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Time synchronization
 * This module can have different amounts of input data. If two
 * possible FFT-window positions are found, the next time no new block is
 * requested.
 *
 * Robustness-mode detection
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

#include "TimeSync.h"
#include "../matlib/MatlibSigProToolbox.h"
#ifdef DREAM_CH32H417
# include "dream_ch32_overlay.h"
#endif

#ifdef DREAM_FIXED_TIMESYNC
static int16_t Q15TimeSyncSample(CReal rValue)
{
	if (rValue >= (CReal) 32767.0)
		return 32767;
	if (rValue <= (CReal) -32768.0)
		return -32768;
	return (int16_t) (rValue >= 0 ? rValue + (CReal) 0.5 :
								  rValue - (CReal) 0.5);
}
#endif


/* Implementation *************************************************************/
#ifdef DREAM_CH32H417
bool CTimeSync::ProcessData(CParameter& Parameters,
		CBuffer<_COMPLEX>& InputBuffer, CSingleBuffer<_COMPLEX>& OutputBuffer)
{
	if (bDoInit)
	{
		/* Output aliases HistoryBuf, so do not allocate TimeSyncBuf. */
		Init(Parameters);
		bDoInit = false;
		OutputBuffer.Clear();
	}
	if (iInputBlockSize == 0)
	{
		InputBuffer.Clear();
		return false;
	}
	if (InputBuffer.GetFillLevel() < iInputBlockSize)
		return false;

	pvecInputData = InputBuffer.Get(iInputBlockSize);
	ProcessDataThreadSave(Parameters);
	if (bResetBuf)
	{
		bResetBuf = false;
		OutputBuffer.Clear();
		return true;
	}

	OutputBuffer.AttachBlock(&HistoryBuf[iOutputViewOffset], iOutputBlockSize);
	pvecOutputData = OutputBuffer.QueryWriteBuffer();
	pvecOutputData->SetExData(pvecInputData->GetExData());
	pvecOutputData->GetExData().iCurTimeCorr = iOutputTimeCorr;
	OutputBuffer.Put(iOutputBlockSize);
	return true;
}
#endif

void CTimeSync::ProcessDataInternal(CParameter& Parameters)
{
	int				i, j, k;
	int				iIntDiffToCenter;
	int				iCurPos;
	int				iDecInpuSize = 0;
	CReal			rMaxValRMCorr;
	CReal			rSecHighPeak;
	//CReal			rFreqOffsetEst;
	CReal			rResMode[NUM_ROBUSTNESS_MODES];
	CReal			rLatestRMCorr[NUM_ROBUSTNESS_MODES];
	int				iNewStIndCount = 0;
	/* Max number of detected peaks ("5" for safety reasons. Could be "2") */
	int				iNewStartIndexField[5];

	/* Init start index (in case no timing could be detected or init phase) */
	int iStartIndex;

	/* Write new block of data at the end of shift register */
	HistoryBuf.AddEnd(*pvecInputData, iInputBlockSize);

	/* In case the time domain frequency offset estimation method is activated,
	   the hilbert filtering of input signal must always be applied */
#ifndef USE_FRQOFFS_TRACK_GUARDCORR
	if ((bTimingAcqu) || (bRobModAcqu))
#endif
	{
		/* ---------------------------------------------------------------------
		   Data must be band-pass-filtered before applying the algorithms,
		   because we do not know which mode is active when we synchronize
		   the timing and we must assume the worst-case, therefore use only
		   from DC to 4.5 kHz. If the macro "USE_10_KHZ_HILBFILT" is defined,
		   a bandwith of approx. 10 kHz is used. In this case, we have better
		   performance with the most probable 10 kHz mode but may have worse
		   performance with the 4.5 or 5 kHz modes (for the acquisition) */

		bool bUsedFixedTimeSync = false;
#ifdef DREAM_FIXED_TIMESYNC
		if (bQ15TimeSyncFir)
		{
			for (i = 0; i < iInputBlockSize; i++)
			{
				vecsQ15TimeSyncInput[2 * i] =
					Q15TimeSyncSample((*pvecInputData)[i].real());
				vecsQ15TimeSyncInput[2 * i + 1] =
					Q15TimeSyncSample((*pvecInputData)[i].imag());
			}
			const int32_t iProduced = dream_q15_timesync_fir_process(
				&q15TimeSyncFir, &vecsQ15TimeSyncInput[0], iInputBlockSize,
				&veciQ15TimeSyncOutput[0], veciQ15TimeSyncOutput.Size() / 2);
			if (iProduced >= 0)
			{
				iDecInpuSize = (int) iProduced;
				cvecOutTmpInterm.Init(iDecInpuSize);
				for (i = 0; i < iDecInpuSize; i++)
					cvecOutTmpInterm[i] = CComplex(
						(CReal) veciQ15TimeSyncOutput[2 * i],
						(CReal) veciQ15TimeSyncOutput[2 * i + 1]);
				bUsedFixedTimeSync = true;
			}
		}
#endif
		if (!bUsedFixedTimeSync)
		{
			FirFiltDec(cvecB, *pvecInputData, iInputBlockSize, cvecZ,
					   iGrdcrrDecFact,
					   cvecOutTmpInterm);
			iDecInpuSize = cvecOutTmpInterm.Size();
		}

		/* Write new block of data at the end of shift register */
		HistoryBufCorr.AddEnd(cvecOutTmpInterm, iDecInpuSize);


#ifdef USE_FRQOFFS_TRACK_GUARDCORR
		/* ---------------------------------------------------------------------
		   Frequency offset tracking estimation method based on guard-interval
		   correlation.
		   Problem: The tracking frequency range is "GRDCRR_DEC_FACT"-times
		   smaller than the one in the frequency domain tracking algorithm.
		   Therefore, the acquisition unit must work more precisely
		   (see FreqSyncAcq.h) */

		/* Guard-interval correlation at ML estimated timing position */
		/* Calculate start points for correlation. Consider delay from
		   Hilbert-filter */
		const int iHalHilFilDelDec = iNumTapsHilbFilt / 2 / iGrdcrrDecFact;
		const int iCorrPosFirst = iDecSymBS + iHalHilFilDelDec;
		const int iCorrPosSec =
			iDecSymBS + iHalHilFilDelDec + iLenUsefPart[iSelectedMode];

		/* Actual correlation over entire guard-interval */
		CComplex cGuardCorrFreqTrack = 0.0;
		for (i = 0; i < iLenGuardInt[iSelectedMode]; i++)
		{
			/* Use start point from ML timing estimation. The input stream is
			   automatically adjusted to have this point at "iDecSymBS" */
			cGuardCorrFreqTrack += HistoryBufCorr[i + iCorrPosFirst] *
				Conj(HistoryBufCorr[i + iCorrPosSec]);
		}

		/* Average vector, real and imaginary part separately */
		IIR1(cFreqOffAv, cGuardCorrFreqTrack, rLamFreqOff);

		/* Calculate argument */
		const CReal rFreqOffsetEst = Angle(cFreqOffAv);

		/* Correct measurement average for actually applied frequency
		   correction */
		cFreqOffAv *= CComplex(Cos(-rFreqOffsetEst), Sin(-rFreqOffsetEst));

		/* Integrate the result for controling the frequency offset, normalize
		   estimate */
		Parameters.Lock(); 
		Parameters.rFreqOffsetTrack -= rFreqOffsetEst * rNormConstFOE;
		Parameters.Unlock(); 
#endif


		if ((bTimingAcqu) || (bRobModAcqu))
		{
			/* Guard-interval correlation ----------------------------------- */
			/* Set position pointer back for this block */
			iTimeSyncPos -= iDecInpuSize;

			/* Init start-index count */
			iNewStIndCount = 0;

			/* We use the block in the middle of the buffer for observation */
			for (i = iDecSymBS + iDecSymBS - iDecInpuSize;
				i < iDecSymBS + iDecSymBS; i++)
			{
				/* Only every "STEP_SIZE_GUARD_CORR"'th value is calculated for
				   efficiency reasons */
				if (i == iTimeSyncPos)
				{
					/* Do the following guard interval correlation for all
					   possible robustness modes (this is needed for robustness
					   mode detection) */
					/* Once the robustness mode is known, timing acquisition only
					   needs that mode's guard correlation.  Continuing to scan all
					   four modes wastes roughly 3/4 of this hot loop and keeps four
					   long mode-history rings live while OFDM/channel workspaces are
					   being initialized. */
					const int iFirstMode = bRobModAcqu ? 0 : iSelectedMode;
					const int iEndMode = bRobModAcqu ? NUM_ROBUSTNESS_MODES
					                                      : iSelectedMode + 1;
					for (j = iFirstMode; j < iEndMode; j++)
					{
						/* Guard-interval correlation ----------------------- */
						/* Speed optimized calculation of the guard-interval
						   correlation. We devide the total block, which has to
						   be computed, in parts of length "STEP_SIZE_GUARD_CORR".
						   The results of these blocks are stored in a vector.
						   Now, only one new part has to be calculated and one
						   old one has to be subtracted from the global result.
						   Special care has to be taken since "iGuardSize" must
						   not be a multiple of "STEP_SIZE_GUARD_CORR". Therefore
						   the "if"-condition */
						/* First subtract correlation values shifted out */
						cGuardCorr[j] -= 
							veccIntermCorrRes[j][iPosInIntermCResBuf[j]];
						rGuardPow[j] -= 
							vecrIntermPowRes[j][iPosInIntermCResBuf[j]];

						/* Calculate new block and add in memory */
						for (k = iLengthOverlap[j]; k < iLenGuardInt[j]; k++)
						{
							/* Actual correlation */
							iCurPos = iTimeSyncPos + k;
							cGuardCorrBlock[j] += HistoryBufCorr[iCurPos] * 
								Conj(HistoryBufCorr[iCurPos + iLenUsefPart[j]]);

							/* Energy calculation for ML solution */
							rGuardPowBlock[j] +=
								SqMag(HistoryBufCorr[iCurPos]) +
								SqMag(HistoryBufCorr[iCurPos + iLenUsefPart[j]]);

							/* If one complete block is ready -> store it. We
							   need to add "1" to the k, because otherwise
							   "iLengthOverlap" would satisfy the
							   "if"-condition */
							if (((k + 1) % STEP_SIZE_GUARD_CORR) == 0)
							{
								veccIntermCorrRes[j][iPosInIntermCResBuf[j]] =
									cGuardCorrBlock[j];

								vecrIntermPowRes[j][iPosInIntermCResBuf[j]] =
									rGuardPowBlock[j];

								/* Add the new block to the global result */
								cGuardCorr[j] += cGuardCorrBlock[j];
								rGuardPow[j] += rGuardPowBlock[j];

								/* Reset block result */
								cGuardCorrBlock[j] = (CReal) 0.0;
								rGuardPowBlock[j] = (CReal) 0.0;

								/* Increase position pointer and test if wrap */
								iPosInIntermCResBuf[j]++;
								if (iPosInIntermCResBuf[j] == iLengthIntermCRes[j])
									iPosInIntermCResBuf[j] = 0;
							}
						}

						/* Save the ML result in a ring. The old implementation
						   shifted all four long mode-history vectors here. */
						rLatestRMCorr[j] =
							abs(cGuardCorr[j] + cGuardCorrBlock[j]) -
							(rGuardPow[j] + rGuardPowBlock[j]) / 2;
						if (bRobModAcqu)
						{
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
							/* The window is one integer DFT bin. Dropping the
							   oldest value shifts every phase by -step, and
							   the newest value enters at that same phase. */
							const CReal real = rRMCorrReal[j] + (rLatestRMCorr[j] -
								vecrRMCorrBuffer[j][iRMCorrWritePos[j]]);
							const CReal imag = rRMCorrImag[j];
							rRMCorrReal[j] = real * rRMCorrCosStep[j] + imag * rRMCorrSinStep[j];
							rRMCorrImag[j] = imag * rRMCorrCosStep[j] - real * rRMCorrSinStep[j];
#endif
							vecrRMCorrBuffer[j][iRMCorrWritePos[j]] = rLatestRMCorr[j];
							iRMCorrWritePos[j]++;
							if (iRMCorrWritePos[j] == iRMCorrBufSize)
								iRMCorrWritePos[j] = 0;
						}
					}

					/* Energy of guard intervall calculation and detection of
					   peak is only needed if timing aquisition is true */
					if (bTimingAcqu)
					{
						/* Start timing detection not until initialization phase
						   is finished */
						if (iTiSyncInitCnt > 1)
						{
							/* Decrease counter */
							iTiSyncInitCnt--;
						}
						else
						{
							/* Average the correlation results */
							IIR1(vecCorrAvBuf[iCorrAvInd],
								rLatestRMCorr[iSelectedMode],
								1 - rLambdaCoAv);


							/* Energy of guard-interval correlation calculation
							   (this is simply a moving average operation) */
							vecrGuardEnMovAv.Add(vecCorrAvBuf[iCorrAvInd]);


							/* Taking care of correlation average buffer ---- */
							/* We use a "cyclic buffer" structure. This index
							   defines the position in the buffer */
							iCorrAvInd++;
							if (iCorrAvInd == iMaxDetBufSize)
							{
								/* Adaptation of the lambda parameter for
								   guard-interval correlation averaging IIR
								   filter. With this adaptation we achieve
								   better averaging results. A lower bound is
								   defined for this parameter */
								if (rLambdaCoAv <= 0.1f)
									rLambdaCoAv = 0.1f;
								else
									rLambdaCoAv /= 2;

								iCorrAvInd = 0;
							}


							/* Detection buffer ----------------------------- */
							/* Update buffer for storing the moving average
							   results */
							pMaxDetBuffer[iMaxDetWritePos] = vecrGuardEnMovAv.GetAverage();
							if (++iMaxDetWritePos == iMaxDetBufSize)
								iMaxDetWritePos = 0;

							/* Only the center can mark the FFT window. Stop at
							   the first competing peak, retaining the original
							   preference for the earliest equal maximum. */
							int centerPos = iMaxDetWritePos + iCenterOfMaxDetBuf;
							if (centerPos >= iMaxDetBufSize)
								centerPos -= iMaxDetBufSize;
							const CReal center = pMaxDetBuffer[centerPos];
							bool centerIsPeak = center > (CReal) -_MAXREAL;
							int pos = iMaxDetWritePos;
							for (k = 0; centerIsPeak && k < iCenterOfMaxDetBuf; k++)
							{
								centerIsPeak = !(pMaxDetBuffer[pos] >= center);
								if (++pos == iMaxDetBufSize)
									pos = 0;
							}
							if (++pos == iMaxDetBufSize)
								pos = 0;
							for (k = iCenterOfMaxDetBuf + 1;
								 centerIsPeak && k < iMaxDetBufSize; k++)
							{
								centerIsPeak = !(pMaxDetBuffer[pos] > center);
								if (++pos == iMaxDetBufSize)
									pos = 0;
							}

							if (centerIsPeak)
							{
								/* The optimal start position for the FFT-window
								   is the middle of the "MaxDetBuffer" */
								iNewStartIndexField[iNewStIndCount] = 
									iTimeSyncPos * iGrdcrrDecFact -
									iSymbolBlockSize / 2 -
									/* Compensate for Hilbert-filter delay. The
									   delay is introduced in the downsampled
									   domain, therefore devide it by
									   "GRDCRR_DEC_FACT" */
									iNumTapsHilbFilt / 2 / iGrdcrrDecFact;

								iNewStIndCount++;
							}
						}
					}

					/* Set position pointer to next step */
					iTimeSyncPos += STEP_SIZE_GUARD_CORR;
				}
			}


			/* Robustness mode detection ------------------------------------ */
			if (bRobModAcqu)
			{
				/* Start robustness mode detection not until the buffer is
				   filled */
				if (iRobModInitCnt > 1)
				{
					/* Decrease counter */
					iRobModInitCnt--;
				}
				else
				{
					int	iDetectedRModeInd=-1; /* ensures test fails if no assigment in loop */
					/* Correlation of guard-interval correlation with prepared
					   cos-vector. Store highest peak */
					rMaxValRMCorr = (CReal) 0.0;
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
					/* Recompute once per window to bound floating-point drift
					   during extended acquisitions. */
					const bool rebaseModeScores = (++modeScoreChecks % NUM_BLOCKS_FOR_RM_CORR) == 0;
#endif
					for (j = 0; j < NUM_ROBUSTNESS_MODES; j++)
					{
						/* Correlation with symbol rate frequency (Correlations
						   must be normalized to be comparable!
						   ("/ iGuardSizeX")) */
                        CReal rModeCorrelation = (CReal) 0.0;
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
						if (!rebaseModeScores)
							rModeCorrelation = rRMCorrReal[j];
						else
#endif
						{
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
							CReal imaginary = (CReal) 0.0;
#endif
							int iRingPos = iRMCorrWritePos[j];
							CReal rOscCos = (CReal) 1.0;
							CReal rOscSin = (CReal) 0.0;
							for (k = 0; k < iRMCorrBufSize; k++)
							{
								rModeCorrelation +=
									vecrRMCorrBuffer[j][iRingPos] * rOscCos;
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
								imaginary += vecrRMCorrBuffer[j][iRingPos] * rOscSin;
#endif
								const CReal rNextCos = rOscCos * rRMCorrCosStep[j] -
									rOscSin * rRMCorrSinStep[j];
								rOscSin = rOscSin * rRMCorrCosStep[j] +
									rOscCos * rRMCorrSinStep[j];
								rOscCos = rNextCos;
								iRingPos++;
								if (iRingPos == iRMCorrBufSize)
									iRingPos = 0;
							}
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
							rRMCorrReal[j] = rModeCorrelation;
							rRMCorrImag[j] = imaginary;
#endif
						}
						rResMode[j] = Abs(rModeCorrelation) / iLenGuardInt[j];

						/* Search for maximum */
						if (rResMode[j] > rMaxValRMCorr)
						{
							rMaxValRMCorr = rResMode[j];
							iDetectedRModeInd = j;
						}
					}

					/* Get second highest peak */
					rSecHighPeak = (CReal) 0.0;
					for (j = 0; j < NUM_ROBUSTNESS_MODES; j++)
					{
						if ((rResMode[j] > rSecHighPeak) &&
							(iDetectedRModeInd != j))
						{
							rSecHighPeak = rResMode[j];
						}
					}

					/* Find out if we have a reliable measure
					   (distance to next peak) */
					if ((rMaxValRMCorr / rSecHighPeak) > THRESHOLD_RELI_MEASURE)
					{
						/* Reset aquisition flag for robustness mode detection */
						bRobModAcqu = false;
						iSelectedMode = iDetectedRModeInd;

#ifdef DREAM_CH32H417
						/* The four long decision histories have no role after this
						   point.  Keep only the selected mode's short running
						   correlation for timing acquisition. */
						ReleaseRobustnessModeStorage();
#endif

						/* Set wave mode */
						Parameters.Lock(); 
						if (Parameters.
							SetWaveMode(GetRModeFromInd(iDetectedRModeInd)))
						{
							/* Reset output cyclic-buffer because wave mode has
							   changed and the data written in the buffer is not
							   valid anymore */
							SetBufReset1();
						}
						Parameters.Unlock(); 
					}
				}
			}
		}
	}

	if (bTimingAcqu)
	{
		/* Use all measured FFT-window start points for determining the "real"
		   one */	
		for (i = 0; i < iNewStIndCount; i++)
		{
			/* Check if new measurement is in range of predefined bound. This
			   bound shall eliminate outliers for the calculation of the
			   filtered result */
			if (((iNewStartIndexField[i] < (iCenterOfBuf + TIMING_BOUND_ABS)) &&
				(iNewStartIndexField[i] > (iCenterOfBuf - TIMING_BOUND_ABS))))
			{
				/* New measurement is in range -> use it for filtering */
				/* Low-pass filter detected start of frame */
				IIR1(rStartIndex, (CReal) iNewStartIndexField[i],
					LAMBDA_LOW_PASS_START);

				/* Reset counters for non-linear correction algorithm */
				iCorrCounter = 0;
				iAveCorr = 0;

				/* GUI message that timing is ok */
				Parameters.Lock(); 
				Parameters.ReceiveStatus.TSync.SetStatus(RX_OK);
				Parameters.Unlock(); 

				/* Acquisition was successful, reset init flag (just in case it
				   was not reset by the non-linear correction unit */
				bInitTimingAcqu = false;
			}
			else
			{
				/* Non-linear correction of the filter-output to ged rid of
				   large differences between current measurement and
				   filter-output */
				iCorrCounter++;

				/* Average the NUM_SYM_BEFORE_RESET measurements for reset
				   rStartIndex */
				iAveCorr += iNewStartIndexField[i];

				/* If pre-defined number of outliers is exceed, correct */
				if (iCorrCounter > NUM_SYM_BEFORE_RESET)
				{
					/* If this is the first correction after an initialization
					   was done, reset flag and do not show red light */
					if (bInitTimingAcqu)
					{
						/* Reset flag */
						bInitTimingAcqu = false;

						/* Right after initialization, the first estimate is
						   used for correction */
						rStartIndex = (CReal) iNewStartIndexField[i];
					}
					else
					{
						/* Correct filter-output */
						rStartIndex =
							(CReal) iAveCorr / (NUM_SYM_BEFORE_RESET + 1);

						/* GUI message that timing was corrected (red light) */
						Parameters.Lock(); 
						Parameters.ReceiveStatus.TSync.SetStatus(CRC_ERROR);
						Parameters.Unlock(); 
					}

					/* Reset counters */
					iCorrCounter = 0;
					iAveCorr = 0;
				}
				else
				{
					/* GUI message that timing is yet ok (yellow light). Do not
					   show any light if init was done right before this */
					if (bInitTimingAcqu == false)
					{
						Parameters.Lock(); 
						Parameters.ReceiveStatus.TSync.SetStatus(DATA_ERROR);
						Parameters.Unlock(); 
					}
				}
			}

#ifdef _DEBUG_
/* Save estimated positions of timing (acquisition) */
static FILE* pFile = fopen("test/testtime.dat", "w");
fprintf(pFile, "%d %d\n", iNewStartIndexField[i], iInputBlockSize);
fflush(pFile);
#endif
		}

		/* Convert result to integer format for cutting out the FFT-window */
		iStartIndex = (int) rStartIndex;
	}
	else
	{
		Parameters.Lock(); 
		/* Detect situation when acquisition was deactivated right now */
		if (bAcqWasActive)
		{
			bAcqWasActive = false;

			/* Reset also the tracking value since the tracking could not get
			   right parameters since the timing was not yet correct */
			Parameters.iTimingOffsTrack = 0;
		}

		/* In case of tracking only, use final acquisition result "rStartIndex"
		   (which is not updated any more) and add tracking correction */
		iStartIndex = (int) rStartIndex + Parameters.iTimingOffsTrack;

		/* Timing acquisition was successfully finished, show always green
		   light */
		Parameters.ReceiveStatus.TSync.SetStatus(RX_OK);

		Parameters.Unlock(); 

#ifdef _DEBUG_
/* Save estimated positions of timing (tracking) */
static FILE* pFile = fopen("test/testtimetrack.dat", "w");
static int iTimeTrackAbs = 0;
iTimeTrackAbs += Parameters.iTimingOffsTrack; /* Integration */
fprintf(pFile, "%d\n", iTimeTrackAbs);
fflush(pFile);
#endif
	}

	/* -------------------------------------------------------------------------
	   Cut out the estimated optimal time window and write it to the output
	   vector. Add the acquisition and tracking offset together for the final
	   timing */
	/* Check range of "iStartIndex" to prevent from vector overwrites. It must
	   be larger than "0" since then the input block size would be also "0" and
	   than the processing routine of the modul would not be called any more */
	const int i2SymBlSize = iSymbolBlockSize + iSymbolBlockSize;
	if (iStartIndex <= 0)
		iStartIndex = 1;
	if (iStartIndex >= i2SymBlSize)
		iStartIndex = i2SymBlSize;

	/* Cut out the useful part of the OFDM symbol. The MCU consumer runs before
	 * the next history shift, so a direct view removes an 8 KiB copy/buffer. */
#ifdef DREAM_CH32H417
	iOutputViewOffset = iStartIndex;
#else
	for (k = iStartIndex; k < iStartIndex + iDFTSize; k++)
		(*pvecOutputData)[k - iStartIndex] = HistoryBuf[k];
#endif

	/* If synchronized DRM input stream is used, overwrite the detected
	   timing */
	if (bSyncInput)
	{
		/* Set fixed timing position */
		iStartIndex = iSymbolBlockSize;

		/* Cut out guard-interval at right position -> no channel estimation
		   needed when having only one path. No delay introduced in this
		   module  */
		#ifdef DREAM_CH32H417
		iOutputViewOffset = iTotalBufferSize - iInputBlockSize + iGuardSize;
		#else
		for (k = iGuardSize; k < iSymbolBlockSize; k++)
		{
			(*pvecOutputData)[k - iGuardSize] = 
				HistoryBuf[iTotalBufferSize - iInputBlockSize + k];
		}
		#endif
	}


	/* -------------------------------------------------------------------------
	   Adjust filtered measurement so that it is back in the center of the
	   buffer */
	/* Integer part of the difference between filtered measurement and the
	   center of the buffer */
	iIntDiffToCenter = iCenterOfBuf - iStartIndex;

	/* Set input block size for next block and reset filtered measurement. This
	   is equal to a global shift of the observation window by the
	   rearrangement of the filtered measurement */
	iInputBlockSize = iSymbolBlockSize - iIntDiffToCenter;

	/* In acquisition mode, correct start index */
	if (bTimingAcqu)
		rStartIndex += (CReal) iIntDiffToCenter;


	/* -------------------------------------------------------------------------
	   The channel estimation needs information about timing corrections,
	   because it is using information from the symbol memory. After a
	   timing correction all old symbols must be corrected by a phase
	   rotation as well */
#ifdef DREAM_CH32H417
	iOutputTimeCorr = iIntDiffToCenter;
#else
	(*pvecOutputData).GetExData().iCurTimeCorr = iIntDiffToCenter;
#endif
}

void CTimeSync::InitInternal(CParameter& Parameters)
{
	int	i;
	int	iMaxSymbolBlockSize;
	int	iObservedFreqBin;
	CReal	rArgTemp;
	int	iCorrBuffSize;

#ifdef DREAM_CH32H417
	ReleaseAcquisitionStorage();
#endif

	Parameters.Lock(); 

	/* Get parameters from info class */
	iSampleRate = Parameters.GetSigSampleRate();

	/* Adjusting fft size to sample rate */
	const int iRMAFFTSizeN = ADJ_FOR_SRATE(RMA_FFT_SIZE_N, iSampleRate);
	const int iRMBFFTSizeN = ADJ_FOR_SRATE(RMB_FFT_SIZE_N, iSampleRate);
	const int iRMCFFTSizeN = ADJ_FOR_SRATE(RMC_FFT_SIZE_N, iSampleRate);
	const int iRMDFFTSizeN = ADJ_FOR_SRATE(RMD_FFT_SIZE_N, iSampleRate);

	/* Adjusting GRDCRR_DEC_FACT to sample rate */
	iGrdcrrDecFact = ADJ_FOR_SRATE(GRDCRR_DEC_FACT, iSampleRate);

	/* Set Hilbert-filter parameters according to sample rate */
	switch (iSampleRate)
	{
#if NUM_TAPS_HILB_FILT_24 > 0
	case 24000:
		iNumTapsHilbFilt = NUM_TAPS_HILB_FILT_24;
# ifdef USE_10_KHZ_HILBFILT
		fHilLPProt = fHilLPProt10_24;
# else
		fHilLPProt = fHilLPProt5_24;
# endif
		break;
#endif
#if NUM_TAPS_HILB_FILT_48 > 0
	case 48000:
		iNumTapsHilbFilt = NUM_TAPS_HILB_FILT_48;
# ifdef USE_10_KHZ_HILBFILT
		fHilLPProt = fHilLPProt10_48;
# else
		fHilLPProt = fHilLPProt5_48
# endif
		break;
#endif
#if NUM_TAPS_HILB_FILT_96 > 0
	case 96000:
		iNumTapsHilbFilt = NUM_TAPS_HILB_FILT_96;
# ifdef USE_10_KHZ_HILBFILT
		fHilLPProt = fHilLPProt10_96;
# else
		fHilLPProt = fHilLPProt5_96;
# endif
		break;
#endif
#if NUM_TAPS_HILB_FILT_192 > 0
	case 192000:
		iNumTapsHilbFilt = NUM_TAPS_HILB_FILT_192;
# ifdef USE_10_KHZ_HILBFILT
		fHilLPProt = fHilLPProt10_192;
# else
		fHilLPProt = fHilLPProt5_192;
# endif
		break;
#endif
#if NUM_TAPS_HILB_FILT_384 > 0
	case 384000:
		iNumTapsHilbFilt = NUM_TAPS_HILB_FILT_384;
# ifdef USE_10_KHZ_HILBFILT
		fHilLPProt = fHilLPProt10_384;
# else
		fHilLPProt = fHilLPProt5_384;
# endif
		break;
#endif
	}

	/* Init Hilbert filter. Since the frequency offset correction was
	   done in the previous module, the offset for the filter is
	   always "VIRTUAL_INTERMED_FREQ" */
    SetFilterTaps(VIRTUAL_INTERMED_FREQ / CReal(iSampleRate));

	iGuardSize = Parameters.CellMappingTable.iGuardSize;
	iDFTSize = Parameters.CellMappingTable.iFFTSizeN;
	iSymbolBlockSize = Parameters.CellMappingTable.iSymbolBlockSize;

	/* Decimated symbol block size */
	iDecSymBS = iSymbolBlockSize / iGrdcrrDecFact;

	/* Calculate maximum symbol block size (This is Rob. Mode A) */
	iMaxSymbolBlockSize = iRMAFFTSizeN + 
		iRMAFFTSizeN * RMA_ENUM_TG_TU / RMA_DENOM_TG_TU;

	/* We need at least two blocks of data for determining the timing */
	iTotalBufferSize = 2 * iSymbolBlockSize + iMaxSymbolBlockSize;
	iCorrBuffSize = iTotalBufferSize / iGrdcrrDecFact;

#ifdef DREAM_FIXED_TIMESYNC
	vecsQ15TimeSyncInput.Init(2 * iTotalBufferSize);
	veciQ15TimeSyncOutput.Init(2 * ((iTotalBufferSize +
		DREAM_Q15_TIMESYNC_DECIMATION - 1) /
		DREAM_Q15_TIMESYNC_DECIMATION));
#endif

	/* Size for moving average buffer for guard-interval correlation */
	iMovAvBufSize = 
		(int) ((CReal) iGuardSize / iGrdcrrDecFact / STEP_SIZE_GUARD_CORR);

	/* Size of buffer, storing the moving-average results for 
	   maximum detection */
	iMaxDetBufSize = 
		(int) ((CReal) iDecSymBS / STEP_SIZE_GUARD_CORR);

	/* Center of maximum detection buffer */
	iCenterOfMaxDetBuf = (iMaxDetBufSize - 1) / 2;

	/* Start position of this value must be at the end of the observation
       window because we reset it at the beginning of the loop */
	iTimeSyncPos = 2 * iDecSymBS;

	/* Calculate center of buffer */
	iCenterOfBuf = iSymbolBlockSize;

	/* Init rStartIndex only if acquisition was activated */
	if (bTimingAcqu)
		rStartIndex = (CReal) iCenterOfBuf;

	/* Some inits */
	iAveCorr = 0;
	bInitTimingAcqu = true; /* Flag to show that init was done */

	/* Set correction counter so that a non-linear correction is performed right
	   at the beginning */
	iCorrCounter = NUM_SYM_BEFORE_RESET;


	/* History remains live in tracking and therefore belongs to the primary
	   arena. The remaining work vectors are acquisition-only on the MCU. */
	HistoryBuf.Init(iTotalBufferSize, (CReal) 0.0);
#ifdef DREAM_CH32H417
	dream_ch32_acquisition_overlay_begin();
#endif
	/* Init energy calculation after guard-interval correlation. */
	vecrGuardEnMovAv.Init(iMovAvBufSize);
	pMaxDetBuffer.Init(iMaxDetBufSize, (CReal) 0.0);
	iMaxDetWritePos = 0;
	HistoryBufCorr.Init(iCorrBuffSize, (CReal) 0.0);


	/* Inits for averaging the guard-interval correlation */
	vecCorrAvBuf.Init(iMaxDetBufSize, (CReal) 0.0);
	iCorrAvInd = 0;


	/* Set the selected robustness mode index */
	iSelectedMode = GetIndFromRMode(Parameters.GetWaveMode());

	/* Init init count for timing sync (one symbol) */
	iTiSyncInitCnt = iDecSymBS / STEP_SIZE_GUARD_CORR;


	/* Inits for guard-interval correlation and robustness mode detection --- */
	/* Size for robustness mode correlation buffer */
	iRMCorrBufSize = (int) ((CReal) NUM_BLOCKS_FOR_RM_CORR * iDecSymBS
		/ STEP_SIZE_GUARD_CORR);

	/* Init init count for robustness mode detection (do not use the very first
	   block) */
	iRobModInitCnt = NUM_BLOCKS_FOR_RM_CORR + 1;
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
	modeScoreChecks = 0;
#endif

	for (i = 0; i < NUM_ROBUSTNESS_MODES; i++)
	{
		cGuardCorr[i] = (CReal) 0.0;
		cGuardCorrBlock[i] = (CReal) 0.0;
		rGuardPow[i] = (CReal) 0.0;
		rGuardPowBlock[i] = (CReal) 0.0;
		iPosInIntermCResBuf[i] = 0;

		/* Set length of the useful part of the symbol and guard size */
		switch (i)
		{
		case 0:
			iLenUsefPart[i] = iRMAFFTSizeN / iGrdcrrDecFact;
			iLenGuardInt[i] = (int) ((CReal) iRMAFFTSizeN * 
				RMA_ENUM_TG_TU / RMA_DENOM_TG_TU / iGrdcrrDecFact);
			break;

		case 1:
			iLenUsefPart[i] = iRMBFFTSizeN / iGrdcrrDecFact;
			iLenGuardInt[i] = (int) ((CReal) iRMBFFTSizeN * 
				RMB_ENUM_TG_TU / RMB_DENOM_TG_TU / iGrdcrrDecFact);
			break;

		case 2:
			iLenUsefPart[i] = iRMCFFTSizeN / iGrdcrrDecFact;
			iLenGuardInt[i] = (int) ((CReal) iRMCFFTSizeN * 
				RMC_ENUM_TG_TU / RMC_DENOM_TG_TU / iGrdcrrDecFact);
			break;

		case 3:
			iLenUsefPart[i] = iRMDFFTSizeN / iGrdcrrDecFact;
			iLenGuardInt[i] = (int) ((CReal) iRMDFFTSizeN * 
				RMD_ENUM_TG_TU / RMD_DENOM_TG_TU / iGrdcrrDecFact);
			break;
		}

		/* Number of correlation result blocks to be stored in a vector. This is
		   the total length of the guard-interval divided by the step size.
		   Since the guard-size must not be a multiple of "STEP_SIZE_GUARD_CORR",
		   we need to cut-off the fractional part */
		iLengthIntermCRes[i] = (int) ((CReal) iLenGuardInt[i] / 
			STEP_SIZE_GUARD_CORR);

		/* This length is the start point for the "for"-loop */
		iLengthOverlap[i] = iLenGuardInt[i] - 
			STEP_SIZE_GUARD_CORR;

		/* Intermediate correlation results vector (init, zero out) */
		veccIntermCorrRes[i].Init(iLengthIntermCRes[i], (CReal) 0.0);
		vecrIntermPowRes[i].Init(iLengthIntermCRes[i], (CReal) 0.0);

		/* Allocate memory for correlation input buffers */
		vecrRMCorrBuffer[i].Init(iRMCorrBufSize);
		vecrRMCorrBuffer[i] = Zeros(iRMCorrBufSize);
		iRMCorrWritePos[i] = 0;
#ifdef DREAM_CH32_SLIDING_MODE_SCORE
		rRMCorrReal[i] = 0;
		rRMCorrImag[i] = 0;
#endif

		/* Store one oscillator step for the desired symbol-rate bin. The
		   correlation loop generates cosine values with a recurrence instead
		   of streaming a complete table from SRAM. */
		iObservedFreqBin =
			(int) ((CReal) iRMCorrBufSize * STEP_SIZE_GUARD_CORR /
			(iLenUsefPart[i] + iLenGuardInt[i]));
		rArgTemp = (CReal) 2.0 * crPi * iObservedFreqBin / iRMCorrBufSize;
		rRMCorrCosStep[i] = cos(rArgTemp);
		rRMCorrSinStep[i] = sin(rArgTemp);
	}

#ifdef USE_FRQOFFS_TRACK_GUARDCORR
	/* Init vector for averaging the frequency offset estimation */
	cFreqOffAv = CComplex((CReal) 0.0, (CReal) 0.0);

	/* Init time constant for IIR filter for frequency offset estimation */
	rLamFreqOff = IIR1Lam(TICONST_FREQ_OFF_EST_GUCORR,
		(CReal) iSampleRate / Parameters.iSymbolBlockSize);

	/* Nomalization constant for frequency offset estimation */
	rNormConstFOE = (CReal) 1.0 /
		((CReal) 2.0 * crPi * Parameters.iFFTSizeN * iGrdcrrDecFact);
#endif

	/* Define block-sizes for input and output */
	iInputBlockSize = iSymbolBlockSize; /* For the first loop */
	iOutputBlockSize = iDFTSize;

#ifdef DREAM_CH32H417
	bAcquisitionStorageAllocated = true;
	dream_ch32_acquisition_overlay_end_allocations();
#endif

	Parameters.Unlock(); 
}

void CTimeSync::StartAcquisition()
{
#ifdef DREAM_CH32H417
	/* A failed acquisition can restart before either stop hook ran. Drop the
	   old overlay claim now; lazy InitInternal() rebuilds the exact workset. */
	ReleaseAcquisitionStorage();
#endif

// TODO: check which initialization should be done here and which should be
// moved to / from the "InitInternal()" function

	/* The regular acquisition flags */
	bTimingAcqu = true;
	bRobModAcqu = true;

	/* Set the init flag so that the "rStartIndex" can be initialized with the
	   center of the buffer and other important settings can be done */
	SetInitFlag();
	
	/* This second flag is to determine the moment when the acquisition just
	   finished. In this case, the tracking value must be reset */
	bAcqWasActive = true;

	iCorrCounter = NUM_SYM_BEFORE_RESET;

	/* Reset the buffers which are storing data for correlation (for robustness
	   mode detection) */
	//for (int i = 0; i < NUM_ROBUSTNESS_MODES; i++)
	//	vecrRMCorrBuffer[i] = Zeros(iRMCorrBufSize);

	/* Reset lambda for averaging the guard-interval correlation results */
	rLambdaCoAv = (CReal) 1.0;
	iCorrAvInd = 0;
}

void CTimeSync::StopTimingAcqu()
{
	bTimingAcqu = false;
#ifdef DREAM_CH32H417
	if (!bRobModAcqu)
		ReleaseAcquisitionStorage();
#endif
}

void CTimeSync::StopRMDetAcqu()
{
	bRobModAcqu = false;
#ifdef DREAM_CH32H417
	if (!bTimingAcqu)
		ReleaseAcquisitionStorage();
#endif
}

#ifdef DREAM_CH32H417
void CTimeSync::ReleaseRobustnessModeStorage()
{
	for (int i = 0; i < NUM_ROBUSTNESS_MODES; ++i)
	{
		vecrRMCorrBuffer[i].Free();
		if (i != iSelectedMode)
		{
			veccIntermCorrRes[i].Free();
			vecrIntermPowRes[i].Free();
		}
	}
}

void CTimeSync::ReleaseAcquisitionStorage()
{
	if (!bAcquisitionStorageAllocated)
		return;

	HistoryBufCorr.Free();
	pMaxDetBuffer.Free();
	vecrGuardEnMovAv.Free();
	vecCorrAvBuf.Free();
	cvecOutTmpInterm.Free();
	for (int i = 0; i < NUM_ROBUSTNESS_MODES; ++i)
	{
		veccIntermCorrRes[i].Free();
		vecrIntermPowRes[i].Free();
		vecrRMCorrBuffer[i].Free();
	}
#ifdef DREAM_FIXED_TIMESYNC
	vecsQ15TimeSyncInput.Free();
	veciQ15TimeSyncOutput.Free();
#endif
	cvecB.Free();
	cvecZ.Free();
	bAcquisitionStorageAllocated = false;
	dream_ch32_acquisition_overlay_release();
}
#endif

void CTimeSync::SetFilterTaps(CReal rNewOffsetNorm)
{
#ifndef USE_10_KHZ_HILBFILT
	/* The filter should be on the right of the DC carrier in 5 kHz mode */
	rNewOffsetNorm += (CReal) HILB_FILT_BNDWIDTH / 2 / iSampleRate;
#endif

	/* Calculate filter taps for complex Hilbert filter */
	cvecB.Init(iNumTapsHilbFilt);

	for (int i = 0; i < iNumTapsHilbFilt; i++)
		cvecB[i] = CComplex(
			fHilLPProt[i] * Cos((CReal) 2.0 * crPi * rNewOffsetNorm * i),
			fHilLPProt[i] * Sin((CReal) 2.0 * crPi * rNewOffsetNorm * i));

	/* Init state vector for filtering with zeros */
	cvecZ.Init(iNumTapsHilbFilt - 1, (CReal) 0.0);

#ifdef DREAM_FIXED_TIMESYNC
	if (bQ15TimeSyncFir)
		dream_q15_timesync_fir_deinit(&q15TimeSyncFir);
	bQ15TimeSyncFir = false;
	if (iGrdcrrDecFact == DREAM_Q15_TIMESYNC_DECIMATION &&
		iNumTapsHilbFilt <= DREAM_Q15_TIMESYNC_MAX_TAPS)
	{
		float fReal[DREAM_Q15_TIMESYNC_MAX_TAPS] = {0};
		float fImag[DREAM_Q15_TIMESYNC_MAX_TAPS] = {0};
		for (int i = 0; i < iNumTapsHilbFilt; i++)
		{
			fReal[i] = (float) cvecB[i].real();
			fImag[i] = (float) cvecB[i].imag();
		}
		bQ15TimeSyncFir = dream_q15_timesync_fir_init(
			&q15TimeSyncFir, fReal, fImag, iNumTapsHilbFilt) == 0;
	}
#endif
}

CTimeSync::CTimeSync() : iSampleRate(0), iGrdcrrDecFact(0),
	iNumTapsHilbFilt(0), fHilLPProt(nullptr),
	iTimeSyncPos(0), bSyncInput(false), bTimingAcqu(false),
	bRobModAcqu(false), bAcqWasActive(false), rLambdaCoAv((CReal) 1.0),
	iLengthIntermCRes(NUM_ROBUSTNESS_MODES),
	iPosInIntermCResBuf(NUM_ROBUSTNESS_MODES),
	iLengthOverlap(NUM_ROBUSTNESS_MODES), iLenUsefPart(NUM_ROBUSTNESS_MODES),
	iLenGuardInt(NUM_ROBUSTNESS_MODES), cGuardCorr(NUM_ROBUSTNESS_MODES),
	cGuardCorrBlock(NUM_ROBUSTNESS_MODES), rGuardPow(NUM_ROBUSTNESS_MODES),
	rGuardPowBlock(NUM_ROBUSTNESS_MODES), vecrRMCorrBuffer(),
	iRMCorrWritePos(NUM_ROBUSTNESS_MODES)
#ifdef DREAM_CH32H417
	, bAcquisitionStorageAllocated(false)
#endif
#ifdef DREAM_FIXED_TIMESYNC
	, q15TimeSyncFir(), bQ15TimeSyncFir(false)
#endif
{
}

CTimeSync::~CTimeSync()
{
#ifdef DREAM_CH32H417
	ReleaseAcquisitionStorage();
#endif
#ifdef DREAM_FIXED_TIMESYNC
	if (bQ15TimeSyncFir)
		dream_q15_timesync_fir_deinit(&q15TimeSyncFir);
#endif
}

int CTimeSync::GetIndFromRMode(ERobMode eNewMode)
{
	/* Get the robustness mode index. We define:
	   A: 0, B: 1, C: 2, D: 3 */
	switch (eNewMode)
	{
	case RM_ROBUSTNESS_MODE_A:
		return 0;
	case RM_ROBUSTNESS_MODE_B:
		return 1;
	case RM_ROBUSTNESS_MODE_C:
		return 2;
	case RM_ROBUSTNESS_MODE_D:
		return 3;
	default:
		return 0;
	}
}

ERobMode CTimeSync::GetRModeFromInd(int iNewInd)
{
	/* Get the robustness mode index. We define:
	   A: 0, B: 1, C: 2, D: 3 */
	switch (iNewInd)
	{
	case 0:
		return RM_ROBUSTNESS_MODE_A;
	case 1:
		return RM_ROBUSTNESS_MODE_B;
	case 2:
		return RM_ROBUSTNESS_MODE_C;
	case 3:
		return RM_ROBUSTNESS_MODE_D;
	default:
		return RM_ROBUSTNESS_MODE_A;
	}
}
