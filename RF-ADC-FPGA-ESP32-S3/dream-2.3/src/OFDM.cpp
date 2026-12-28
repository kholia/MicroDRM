/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	OFDM modulation;
 *	OFDM demodulation, SNR estimation, PSD estimation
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

#include "OFDM.h"

#ifdef DREAM_SPLIT_OFDM_HOST
#include "ofdm_sender.h"
#endif

#ifdef DREAM_FIXED_OFDM
#include <cmath>
#include <cstdint>

static int16_t QuantizeQ15(const _REAL value)
{
    const long rounded = std::lround(value);
    if (rounded > INT16_MAX)
        return INT16_MAX;
    if (rounded < INT16_MIN)
        return INT16_MIN;
    return static_cast<int16_t>(rounded);
}
#endif


/* Implementation *************************************************************/
/******************************************************************************\
* OFDM-modulation                                                              *
\******************************************************************************/
void COFDMModulation::ProcessDataInternal(CParameter&)
{
    int	i;

    /* Copy input vector in matlib vector and place bins at the correct
       position */
    for (i = iShiftedKmin; i < iEndIndex; i++)
        veccFFTInput[i] = (*pvecInputData)[i - iShiftedKmin];

    /* Calculate inverse fast Fourier transformation */
    veccFFTOutput = Ifft(veccFFTInput, FftPlan);

    /* Copy complex FFT output in output buffer and scale */
    for (i = 0; i < iDFTSize; i++)
        (*pvecOutputData)[i + iGuardSize] = veccFFTOutput[i] * (CReal) iDFTSize;

    /* Copy data from the end to the guard-interval (Add guard-interval) */
    for (i = 0; i < iGuardSize; i++)
        (*pvecOutputData)[i] = (*pvecOutputData)[iDFTSize + i];


    /* Shift spectrum to desired IF ----------------------------------------- */
    /* Only apply shifting if phase is not zero */
    if (cExpStep != _COMPLEX((_REAL) 1.0, (_REAL) 0.0))
    {
        for (i = 0; i < iOutputBlockSize; i++)
        {
            (*pvecOutputData)[i] = (*pvecOutputData)[i] * Conj(cCurExp);

            /* Rotate exp-pointer on step further by complex multiplication
               with precalculated rotation vector cExpStep. This saves us from
               calling sin() and cos() functions all the time (iterative
               calculation of these functions) */
            cCurExp *= cExpStep;
        }
    }
}

void COFDMModulation::InitInternal(CParameter& Parameters)
{
    Parameters.Lock();
    /* Get global parameters */
    iDFTSize = Parameters.CellMappingTable.iFFTSizeN;
    iGuardSize = Parameters.CellMappingTable.iGuardSize;
    iShiftedKmin = Parameters.CellMappingTable.iShiftedKmin;

    /* Last index */
    iEndIndex = Parameters.CellMappingTable.iShiftedKmax + 1;

    /* Normalized offset correction factor for IF shift. Subtract the
       default IF frequency ("VIRTUAL_INTERMED_FREQ") */
    const _REAL rNormCurFreqOffset = (_REAL) -2.0 * crPi *
                                     (rDefCarOffset - VIRTUAL_INTERMED_FREQ) / Parameters.GetSigSampleRate();

    /* Rotation vector for exp() calculation */
    cExpStep = _COMPLEX(cos(rNormCurFreqOffset), sin(rNormCurFreqOffset));

    /* Start with phase null (can be arbitrarily chosen) */
    cCurExp = (_REAL) 1.0;

    /* Init plans for FFT (faster processing of Fft and Ifft commands) */
    FftPlan.Init(iDFTSize, CFftPlans::FP_FFTPlBackw);

    /* Allocate memory for intermediate result of fft. Zero out input vector
       (because only a few bins are used, the rest has to be zero) */
    veccFFTInput.Init(iDFTSize, (CReal) 0.0);
    veccFFTOutput.Init(iDFTSize);

    /* Define block-sizes for input and output */
    iInputBlockSize = Parameters.CellMappingTable.iNumCarrier;
    iOutputBlockSize = Parameters.CellMappingTable.iSymbolBlockSize;
    Parameters.Unlock();
}


/******************************************************************************\
* OFDM-demodulation                                                            *
\******************************************************************************/
void COFDMDemodulation::ProcessDataInternal(CParameter& Parameters)
{
    int i;

#ifdef DREAM_SPLIT_OFDM_HOST
    /* Verification tap for the FPGA FFT. It deliberately precedes both the
       scalar/portable FFT and the optional Q15 implementation. */
    dream_split_prefft_host_emit(
        &(*pvecInputData)[0], iInputBlockSize,
        Parameters.GetSigSampleRate(), Parameters.GetWaveMode(),
        Parameters.GetSpectrumOccup(),
        (*pvecInputData).GetExData().iCurTimeCorr);
#endif

#ifdef DREAM_FIXED_OFDM
    if (iDFTSize == q15FFT.fft_size && q15FFT.initialized)
    {
        for (i = 0; i < iInputBlockSize; i++)
        {
            q15FFTData[2 * i] = QuantizeQ15((*pvecInputData)[i].real());
            q15FFTData[2 * i + 1] = QuantizeQ15((*pvecInputData)[i].imag());
        }
        if (dream_q15_fft1152_process(&q15FFT, q15FFTData) == 0)
        {
            if (iShiftedKmin < 0)
            {
                for (i = iShiftedKmin; i < 0; i++)
                {
                    const int bin = iDFTSize + i;
                    (*pvecOutputData)[i - iShiftedKmin] = _COMPLEX(
                        (_REAL)q15FFTData[2 * bin],
                        (_REAL)q15FFTData[2 * bin + 1]);
                }
                for (i = 0; i < iShiftedKmax + 1; i++)
                    (*pvecOutputData)[i - iShiftedKmin] = _COMPLEX(
                        (_REAL)q15FFTData[2 * i],
                        (_REAL)q15FFTData[2 * i + 1]);
            }
            else
            {
                for (i = iShiftedKmin; i < iShiftedKmax + 1; i++)
                    (*pvecOutputData)[i - iShiftedKmin] = _COMPLEX(
                        (_REAL)q15FFTData[2 * i],
                        (_REAL)q15FFTData[2 * i + 1]);
            }
#ifdef DREAM_SPLIT_OFDM_HOST
            dream_split_ofdm_host_emit(
                &(*pvecOutputData)[0], iOutputBlockSize,
                Parameters.GetSigSampleRate(),
                Parameters.GetWaveMode(), Parameters.GetSpectrumOccup(),
                (*pvecInputData).GetExData().iCurTimeCorr);
#endif
#ifndef DREAM_ESP32
            for (i = 0; i < iLenPowSpec; i++)
            {
                const _COMPLEX value(
                    (_REAL)q15FFTData[2 * i] * (_REAL)iDFTSize,
                    (_REAL)q15FFTData[2 * i + 1] * (_REAL)iDFTSize);
                IIR1(vecrPowSpec[i], SqMag(value), rLamPSD);
            }
#endif
            return;
        }
    }
#endif

#ifdef DREAM_PORTABLE_FFT
    /* Feed the module buffer straight into KISS FFT's plan-owned input and
       consume its output in place. This removes two 1152-complex staging
       buffers and four full-memory passes per OFDM symbol. */
    const kiss_fft_cpx* const pRawFFT =
        FftForwardRaw(*pvecInputData, iInputBlockSize, FftPlan);
    const auto FftBin = [pRawFFT](const int iBin) {
        return CComplex(pRawFFT[iBin].r, pRawFFT[iBin].i);
    };
#else
    /* Copy data from CVector in CMatlib vector */
    for (i = 0; i < iInputBlockSize; i++)
        veccFFTInput[i] = (*pvecInputData)[i];

    /* Calculate Fourier transformation (actual OFDM demodulation) */
    veccFFTOutput = Fft(veccFFTInput, FftPlan);
    const auto FftBin = [this](const int iBin) {
        return veccFFTOutput[iBin];
    };
#endif

    /* Use only useful carriers and normalize with the block-size ("N"). Check
       if spectrum can be cut in one step or two steps */
    if (iShiftedKmin < 0)
    {
        /* Spectrum must be cut in two steps since some parts are on the left
           side of the DC frequency */
        for (i = iShiftedKmin; i < 0; i++)
        {
            (*pvecOutputData)[i - iShiftedKmin] =
                FftBin(iDFTSize + i) / (CReal) iDFTSize;
        }

        for (i = 0; i < iShiftedKmax + 1; i++)
        {
            (*pvecOutputData)[i - iShiftedKmin] =
                FftBin(i) / (CReal) iDFTSize;
        }
    }
    else
    {
        /* DRM spectrum is completely on the right side of the DC carrier and
           can be cut in one step */
        for (i = iShiftedKmin; i < iShiftedKmax + 1; i++)
        {
            (*pvecOutputData)[i - iShiftedKmin] =
                FftBin(i) / (CReal) iDFTSize;
        }
    }

#ifdef DREAM_SPLIT_OFDM_HOST
    dream_split_ofdm_host_emit(
        &(*pvecOutputData)[0], iOutputBlockSize,
        Parameters.GetSigSampleRate(),
        Parameters.GetWaveMode(), Parameters.GetSpectrumOccup(),
        (*pvecInputData).GetExData().iCurTimeCorr);
#endif


    /* Save averaged spectrum for plotting ---------------------------------- */
    /* Average power (using power of this tap) (first order IIR filter) */
    for (i = 0; i < iLenPowSpec; i++)
        IIR1(vecrPowSpec[i], SqMag(FftBin(i)), rLamPSD);
}

void COFDMDemodulation::InitInternal(CParameter& Parameters)
{
    Parameters.Lock();
    iSampleRate = Parameters.GetSigSampleRate();
    iDFTSize = Parameters.CellMappingTable.iFFTSizeN;
    iGuardSize = Parameters.CellMappingTable.iGuardSize;
    iShiftedKmin = Parameters.CellMappingTable.iShiftedKmin;
    iShiftedKmax = Parameters.CellMappingTable.iShiftedKmax;

    /* Init plans for FFT (faster processing of Fft and Ifft commands) */
    FftPlan.Init(iDFTSize, CFftPlans::FP_FFTPlForw);

#ifndef DREAM_PORTABLE_FFT
    /* Allocate memory for intermediate result of fftw */
    veccFFTInput.Init(iDFTSize);
    veccFFTOutput.Init(iDFTSize);
#endif

    /* Vector for power density spectrum of input signal */
    iLenPowSpec = iDFTSize / 2;
    vecrPowSpec.Init(iLenPowSpec, (_REAL) 0.0);
    rLamPSD = IIR1Lam(TICONST_PSD_EST_OFDM, (CReal) iSampleRate /
                      Parameters.CellMappingTable.iSymbolBlockSize); /* Lambda for IIR filter */

#ifdef DREAM_FIXED_OFDM
    if (q15FFT.initialized)
        dream_q15_fft1152_deinit(&q15FFT);
    if (iDFTSize == DREAM_Q15_MODE_A_FFT_24K)
        (void)dream_q15_fft576_init(&q15FFT);
    else if (iDFTSize == DREAM_Q15_MODE_A_FFT)
        (void)dream_q15_fft1152_init(&q15FFT);
#endif


    /* Define block-sizes for input and output */
    iInputBlockSize = iDFTSize;
    iOutputBlockSize = Parameters.CellMappingTable.iNumCarrier;
    Parameters.Unlock();
}

void COFDMDemodulation::GetPowDenSpec(CVector<_REAL>& vecrData,
                                      CVector<_REAL>& vecrScale)
{
    /* Init output vectors */
    vecrData.Init(iLenPowSpec, (_REAL) 0.0);
    vecrScale.Init(iLenPowSpec, (_REAL) 0.0);

    /* Do copying of data only if vector is of non-zero length which means that
       the module was already initialized */
    if (iLenPowSpec != 0)
    {
        /* Lock resources */
        Lock();

        /* Init the constants for scale and normalization */
        const _REAL rNormData =
            (_REAL) iDFTSize * iDFTSize * _MAXSHORT * _MAXSHORT;

        const _REAL rFactorScale = _REAL(iSampleRate) / iLenPowSpec / 2000;

        /* Apply the normalization (due to the FFT) */
        for (int i = 0; i < iLenPowSpec; i++)
        {
            const _REAL rNormPowSpec = vecrPowSpec[i] / rNormData;

            if (rNormPowSpec > 0)
                vecrData[i] = (_REAL) 10.0 * log10(rNormPowSpec);
            else
                vecrData[i] = RET_VAL_LOG_0;

            vecrScale[i] = (_REAL) i * rFactorScale;
        }

        /* Release resources */
        Unlock();
    }
}


/******************************************************************************\
* OFDM-demodulation only for simulation purposes, with guard interval removal  *
\******************************************************************************/
void COFDMDemodSimulation::ProcessDataInternal(CParameter&)
{
    int i, j;
    int iEndPointGuardRemov;

    /* Guard-interval removal parameter */
    iEndPointGuardRemov = iSymbolBlockSize - iGuardSize + iStartPointGuardRemov;


    /* Regular signal *********************************************************/
    /* Convert input vector in fft-vector type and cut out the guard-interval */
    for (i = iStartPointGuardRemov; i < iEndPointGuardRemov; i++)
        veccFFTInput[i - iStartPointGuardRemov] = (*pvecInputData)[i].tOut;

    /* Actual OFDM demodulation */
    /* Calculate Fourier transformation (actual OFDM demodulation) */
    veccFFTOutput = Fft(veccFFTInput, FftPlan);

    /* Use only useful carriers and normalize with the block-size ("N") */
    for (i = iShiftedKmin; i < iShiftedKmax + 1; i++)
    {
        (*pvecOutputData2)[i - iShiftedKmin].tOut =
            veccFFTOutput[i] / (CReal) iDFTSize;
    }

    /* We need the same information for channel estimation evaluation, too */
    for (i = 0; i < iNumCarrier; i++)
        (*pvecOutputData)[i] = (*pvecOutputData2)[i].tOut;


    /* Channel-in signal ******************************************************/
    /* Convert input vector in fft-vector type and cut out the guard-interval
       We have to cut out the FFT window at the correct position, because the
       channel estimation has information only about the original pilots
       which are not phase shifted due to a timing-offset. To be able to
       compare reference signal and channel estimation output we have to use
       the synchronous reference signal for input */
    for (i = iGuardSize; i < iSymbolBlockSize; i++)
        veccFFTInput[i - iGuardSize] = (*pvecInputData)[i].tIn;

    /* Actual OFDM demodulation */
    /* Calculate Fourier transformation (actual OFDM demodulation) */
    veccFFTOutput = Fft(veccFFTInput, FftPlan);

    /* Use only useful carriers and normalize with the block-size ("N") */
    for (i = iShiftedKmin; i < iShiftedKmax + 1; i++)
    {
        (*pvecOutputData2)[i - iShiftedKmin].tIn =
            veccFFTOutput[i] / (CReal) iDFTSize;
    }


    /* Reference signal *******************************************************/
    /* Convert input vector in fft-vector type and cut out the guard-interval */
    for (i = iStartPointGuardRemov; i < iEndPointGuardRemov; i++)
        veccFFTInput[i - iStartPointGuardRemov] = (*pvecInputData)[i].tRef;

    /* Actual OFDM demodulation */
    /* Calculate Fourier transformation (actual OFDM demodulation) */
    veccFFTOutput = Fft(veccFFTInput, FftPlan);

    /* Use only useful carriers and normalize with the block-size ("N") */
    for (i = iShiftedKmin; i < iShiftedKmax + 1; i++)
    {
        (*pvecOutputData2)[i - iShiftedKmin].tRef =
            veccFFTOutput[i] / (CReal) iDFTSize;
    }


    /* Channel tap gains ******************************************************/
    /* Loop over all taps */
    for (j = 0; j < iNumTapsChan; j++)
    {
        /* Convert input vector in fft-vector type and cut out the
           guard-interval */
        for (i = iStartPointGuardRemov; i < iEndPointGuardRemov; i++)
            veccFFTInput[i - iStartPointGuardRemov] =
                (*pvecInputData)[i].veccTap[j];

        /* Actual OFDM demodulation */
        /* Calculate Fourier transformation (actual OFDM demodulation) */
        veccFFTOutput = Fft(veccFFTInput, FftPlan);

        /* Use only useful carriers and normalize with the block-size ("N") */
        for (i = 0; i < iNumCarrier; i++)
        {
            (*pvecOutputData2)[i].veccTap[j] =
                veccFFTOutput[i] / (CReal) iDFTSize;
        }

        /* Store the end of the vector, too */
        for (i = 0; i < iNumCarrier; i++)
        {
            (*pvecOutputData2)[i].veccTapBackw[j] =
                veccFFTOutput[iDFTSize - i - 1] / (CReal) iDFTSize;
        }
    }


    /* Take care of symbol IDs ---------------------------------------------- */
    iSymbolCounterTiSy++;
    if (iSymbolCounterTiSy == iNumSymPerFrame)
        iSymbolCounterTiSy = 0;

    /* Set current symbol ID in extended data of output vector */
    (*pvecOutputData).GetExData().iSymbolID = iSymbolCounterTiSy;
    (*pvecOutputData2).GetExData().iSymbolID = iSymbolCounterTiSy;

    /* No timing corrections, timing is constant in this case */
    (*pvecOutputData).GetExData().iCurTimeCorr = 0;
    (*pvecOutputData2).GetExData().iCurTimeCorr = 0;

    /* Symbol ID index is always ok */
    (*pvecOutputData).GetExData().bSymbolIDHasChanged = false;
    (*pvecOutputData2).GetExData().bSymbolIDHasChanged = false;
}

void COFDMDemodSimulation::InitInternal(CParameter& Parameters)
{
    Parameters.Lock();
    /* Set internal parameters */
    iDFTSize = Parameters.CellMappingTable.iFFTSizeN;
    iGuardSize = Parameters.CellMappingTable.iGuardSize;
    iNumCarrier = Parameters.CellMappingTable.iNumCarrier;
    iShiftedKmin = Parameters.CellMappingTable.iShiftedKmin;
    iShiftedKmax = Parameters.CellMappingTable.iShiftedKmax;
    iSymbolBlockSize = Parameters.CellMappingTable.iSymbolBlockSize;
    iNumSymPerFrame = Parameters.CellMappingTable.iNumSymPerFrame;

    iNumTapsChan = Parameters.iNumTaps;

    /* Init plans for FFT (faster processing of Fft and Ifft commands) */
    FftPlan.Init(iDFTSize, CFftPlans::FP_FFTPlForw);

    /* Allocate memory for intermediate result of fftw, init input signal with
       zeros because imaginary part is not written */
    veccFFTInput.Init(iDFTSize, (CReal) 0.0);
    veccFFTOutput.Init(iDFTSize);

    /* Init internal counter for symbol number. Set it to this value to get
       a "0" for the first time */
    iSymbolCounterTiSy = iNumSymPerFrame - 1;

    /* Set guard-interval removal start index. Adapt this parameter to the
       channel which was chosen. Place the delay spread centered in the
       middle of the guard-interval */
    iStartPointGuardRemov =
        (iGuardSize + Parameters.iPathDelay[iNumTapsChan - 1]) / 2;

    /* Check the case if impulse response is longer than guard-interval */
    if (iStartPointGuardRemov > iGuardSize)
        iStartPointGuardRemov = iGuardSize;

    /* Set start point of useful part extraction in global struct */
    Parameters.iOffUsfExtr = iGuardSize - iStartPointGuardRemov;

    /* Define block-sizes for input and output */
    iInputBlockSize = iSymbolBlockSize;
    iOutputBlockSize = iNumCarrier;
    iOutputBlockSize2 = iNumCarrier;

    /* We need to store as many symbols in output buffer as long the channel
       estimation delay is */
    iMaxOutputBlockSize2 = iNumCarrier * Parameters.iChanEstDelay;
    Parameters.Unlock();
}
