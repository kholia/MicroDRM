/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Mapping of the symbols on the carriers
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

#include "OFDMCellMapping.h"
#ifdef DREAM_CH32H417
extern "C" {
uint32_t dream_ch32_control_fifo_drops[2] = {};
}
namespace {
CVectorEx<CEquSig>* ControlWriteBuffer(CBuffer<CEquSig>& buffer,
        int incoming, int frameCells, unsigned channel)
{
    CVectorEx<CEquSig>* output = buffer.QueryWriteBuffer();
    /* FEC can defer while RF input catches up. Retain complete, recent
       control frames without ever appending beyond the fixed FIFO. Removing
       only whole frames preserves FAC/SDC cell boundaries. */
    while (output->Size() < incoming && frameCells > 0 &&
           buffer.GetFillLevel() >= frameCells) {
        buffer.Get(frameCells);
        ++dream_ch32_control_fifo_drops[channel];
        output = buffer.QueryWriteBuffer();
    }
    return output;
}
}
#endif
#ifdef DREAM_STREAMING_MSC
#include "../interleaver/SymbolInterleaver.h"
#endif
#ifdef DREAM_CH32H417
#include "dream_ch32_overlay.h"
#endif


/* Implementation *************************************************************/
/******************************************************************************\
* OFDM cells mapping														   *
\******************************************************************************/
void COFDMCellMapping::ProcessDataInternal(CParameter& TransmParam)
{
	const CCellMappingTable& Param = TransmParam.CellMappingTable;

	/* Mapping of the data and pilot cells on the OFDM symbol --------------- */
	/* Set absolute symbol position */
	int iSymbolCounterAbs =
		TransmParam.iFrameIDTransm * iNumSymPerFrame + iSymbolCounter;

	/* Init temporary counter */
	int iDummyCellCounter = 0;
	int iMSCCounter = 0;
	int iFACCounter = 0;
	int iSDCCounter = 0;
	for (int iCar = 0; iCar < iNumCarrier; iCar++)
	{
		/* MSC */
		if (_IsMSC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
			if (iMSCCounter >= Param.veciNumMSCSym[iSymbolCounterAbs])
			{
				/* Insert dummy cells */
				(*pvecOutputData)[iCar] = pcDummyCells[iDummyCellCounter];

				iDummyCellCounter++;
			}
			else
				(*pvecOutputData)[iCar] = (*pvecInputData)[iMSCCounter];
				
			iMSCCounter++;
		}

		/* FAC */
		if (_IsFAC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
			(*pvecOutputData)[iCar] = (*pvecInputData2)[iFACCounter];
				
			iFACCounter++;
		}

		/* SDC */
		if (_IsSDC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
			(*pvecOutputData)[iCar] = (*pvecInputData3)[iSDCCounter];
				
			iSDCCounter++;
		}

		/* Pilots */
		if (_IsPilot(Param.matiMapTab[iSymbolCounterAbs][iCar]))
			(*pvecOutputData)[iCar] = Param.matcPilotCells[iSymbolCounterAbs][iCar];

		/* DC carrier */
		if (_IsDC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
			(*pvecOutputData)[iCar] = _COMPLEX((_REAL) 0.0, (_REAL) 0.0);
	}

	/* Increase symbol-counter and wrap if needed */
	iSymbolCounter++;
	if (iSymbolCounter == iNumSymPerFrame)
	{
		iSymbolCounter = 0;

		/* Increase frame-counter (ID) (Used also in FAC.cpp) */
		TransmParam.iFrameIDTransm++;
		if (TransmParam.iFrameIDTransm == NUM_FRAMES_IN_SUPERFRAME)
			TransmParam.iFrameIDTransm = 0;
	}

	/* Set absolute symbol position (for updated relative positions) */
	iSymbolCounterAbs =
		TransmParam.iFrameIDTransm * iNumSymPerFrame + iSymbolCounter;

	/* Set input block-sizes for next symbol */
	iInputBlockSize = Param.veciNumMSCSym[iSymbolCounterAbs];
	iInputBlockSize2 = Param.veciNumFACSym[iSymbolCounterAbs];
	iInputBlockSize3 = Param.veciNumSDCSym[iSymbolCounterAbs];
}

void COFDMCellMapping::InitInternal(CParameter& TransmParam)
{
	const CCellMappingTable& Param = TransmParam.CellMappingTable;

	iNumSymPerFrame = Param.iNumSymPerFrame;
	iNumCarrier = Param.iNumCarrier;

	/* Init symbol-counter */
	iSymbolCounter = 0;

	/* Init frame ID */
	TransmParam.iFrameIDTransm = 0;

	/* Choose right dummy cells for MSC QAM scheme */
	switch (TransmParam.eMSCCodingScheme)
	{
	case CS_1_SM: /* no 4QAM in MSC */
		break;

	case CS_2_SM:
		pcDummyCells = (_COMPLEX*) &cDummyCells16QAM[0];
		break;

	case CS_3_SM:
	case CS_3_HMSYM:
	case CS_3_HMMIX:
		pcDummyCells = (_COMPLEX*) &cDummyCells64QAM[0];
		break;
	}

	/* Define block-sizes for input and output of the module ---------------- */
	iInputBlockSize = Param.veciNumMSCSym[0]; /* MSC */
	iInputBlockSize2 = Param.veciNumFACSym[0]; /* FAC */
	iInputBlockSize3 = Param.veciNumSDCSym[0]; /* SDC */
	iOutputBlockSize = Param.iNumCarrier; /* Output */
}


/******************************************************************************\
* OFDM cells demapping														   *
\******************************************************************************/
void COFDMCellDemapping::ProcessDataInternal(CParameter& Parameters)
{
	const CCellMappingTable& Param = Parameters.CellMappingTable;
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
	const bool bFACOnly = Parameters.eAcquiState == AS_NO_SIGNAL;
#else
	const bool bFACOnly = false;
#endif

	/* Set absolute symbol position */
	const int iSymbolCounterAbs =
		iCurrentFrameID * iNumSymPerFrame + iSymbolCounter;

	/* Set output block-sizes for this symbol */
	iOutputBlockSize = bPayloadEnabled ?
		Param.veciNumMSCSym[iSymbolCounterAbs] : 0;
	iOutputBlockSize2 = Param.veciNumFACSym[iSymbolCounterAbs];
	iOutputBlockSize3 = bFACOnly ? 0 : Param.veciNumSDCSym[iSymbolCounterAbs];

	/* Demap data from the cells */
	int iMSCCounter = 0;
	int iFACCounter = 0;
	int iSDCCounter = 0;
	for (int iCar = 0; iCar < iNumCarrier; iCar++)
	{
		/* MSC */
		if (bPayloadEnabled && _IsMSC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
			/* Ignore dummy cells */
			if (iMSCCounter < Param.veciNumMSCSym[iSymbolCounterAbs])
			{
#ifdef DREAM_STREAMING_MSC
				if (pStreamingMSC != nullptr)
				{
					if (!pStreamingMSC->PushStreamingCell((*pvecInputData)[iCar]))
					{
						++iDebugResetPush;
						SetBufReset1();
					}
				}
				else if (!bDropStreamingMSC)
#endif
				(*pvecOutputData)[iMSCCounter] = (*pvecInputData)[iCar];

				iMSCCounter++; /* Local counter */
				iMSCCellCounter++; /* Super-frame counter */
			}
		}

		/* FAC */
		if (_IsFAC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
#ifdef DREAM_CH32H417
            if (iFACCounter < pvecOutputData2->Size())
#endif
			(*pvecOutputData2)[iFACCounter] = (*pvecInputData)[iCar];
#ifdef DREAM_CH32H417
            else {
                if (iFACCounter == pvecOutputData2->Size())
                    ++dream_ch32_control_fifo_drops[0];
                SetBufReset2();
            }
#endif

			iFACCounter++; /* Local counter */
			iFACCellCounter++; /* Super-frame counter */
		}

		/* SDC */
		if (!bFACOnly && _IsSDC(Param.matiMapTab[iSymbolCounterAbs][iCar]))
		{
#ifdef DREAM_CH32H417
            if (iSDCCounter < pvecOutputData3->Size())
#endif
			(*pvecOutputData3)[iSDCCounter] = (*pvecInputData)[iCar];
#ifdef DREAM_CH32H417
            else {
                if (iSDCCounter == pvecOutputData3->Size())
                    ++dream_ch32_control_fifo_drops[1];
                SetBufReset3();
            }
#endif

			iSDCCounter++; /* Local counter */
			iSDCCellCounter++; /* Super-frame counter */
		}
	}

	/* Get symbol-counter for next symbol and adjust frame-ID. Use the extended
	   data, shipped with the input vector */
	int iNewSymbolCounter = (*pvecInputData).GetExData().iSymbolID + 1;

	/* Check range (iSymbolCounter must be in {0, ... , iNumSymPerFrame - 1} */
	while (iNewSymbolCounter >= iNumSymPerFrame)
		iNewSymbolCounter -= iNumSymPerFrame;
	while (iNewSymbolCounter < 0)
		iNewSymbolCounter += iNumSymPerFrame;

	/* Increment internal symbol counter and take care of wrap around */
	iSymbolCounter++;
	if (iSymbolCounter == iNumSymPerFrame)
		iSymbolCounter = 0;

	/* Check if symbol counter has changed (e.g. due to frame synchronization
	   unit). Reset all buffers in that case to avoid buffer overflow */
	if (iSymbolCounter != iNewSymbolCounter)
	{
		/* Init symbol counter with new value and reset all output buffers */
		iSymbolCounter = iNewSymbolCounter;

		++iDebugResetSymbolID;
		SetBufReset1();
		SetBufReset2();
		SetBufReset3();
		iMSCCellCounter = 0;
		iFACCellCounter = 0;
		iSDCCellCounter = 0;
	}

	/* If frame bound is reached, update frame ID from FAC stream */
	if (iSymbolCounter == 0)
	{
		/* Check, if number of FAC cells is correct. If not, reset
		   output cyclic-buffer. An incorrect number of FAC cells can be if
		   the "iSymbolCounterAbs" was changed, e.g. by the synchronization
		   units */
		if (iFACCellCounter != NUM_FAC_CELLS)
			SetBufReset2(); /* FAC: buffer number 2 */

		/* Reset FAC cell counter */
		iFACCellCounter = 0;

		/* Frame ID of this FAC block stands for the "current" block. We need
		   the ID of the next block, therefore we have to add "1" */
		int iNewFrameID = Parameters.iFrameIDReceiv + 1;
		if (iNewFrameID == NUM_FRAMES_IN_SUPERFRAME)
			iNewFrameID = 0;

		/* Increment internal frame ID and take care of wrap around */
		iCurrentFrameID++;
		if (iCurrentFrameID == NUM_FRAMES_IN_SUPERFRAME)
			iCurrentFrameID = 0;

		/* Check if frame ID has changed, if yes, reset output buffers to avoid
		   buffer overflows */
		if (iCurrentFrameID != iNewFrameID)
		{
			iCurrentFrameID = iNewFrameID;

			/* Only SDC and MSC depend on frame ID */
			++iDebugResetFrameID;
			SetBufReset1(); /* MSC: buffer number 1 */
			SetBufReset3(); /* SDC: buffer number 3 */
			iMSCCellCounter = 0;
			iSDCCellCounter = 0;
		}

		if (iCurrentFrameID == 0)
		{
			/* Super-frame bound reached, test cell-counters (same as with the
			   FAC cells, see above) */
			if (iMSCCellCounter != iNumUsefMSCCellsPerFrame *
				NUM_FRAMES_IN_SUPERFRAME)
			{
				++iDebugResetCellCount;
				SetBufReset1(); /* MSC: buffer number 1 */
			}
			if (iSDCCellCounter != iNumSDCCellsPerSFrame)
				SetBufReset3(); /* SDC: buffer number 3 */

			/* Reset counters */
			iMSCCellCounter = 0;
			iSDCCellCounter = 0;
		}
	}
}

#ifdef DREAM_STREAMING_MSC
bool COFDMCellDemapping::ProcessData(CParameter& Parameters,
		CBuffer<CEquSig>& InputBuffer,
		CSymbDeinterleaver& MSCOutput,
		CSingleBuffer<CEquSig>& DeinterleavedOutput,
		CBuffer<CEquSig>& FACOutput, CBuffer<CEquSig>& SDCOutput)
{
	if (bDoInit)
	{
		/* MSC is written directly into the deinterleaver. Initialize only the
		 * two accumulating control-channel FIFOs here. */
		iMaxOutputBlockSize2 = iMaxOutputBlockSize3 = 0;
		iOutputBlockSize2 = iOutputBlockSize3 = 0;
		bResetBuf = bResetBuf2 = bResetBuf3 = false;
		Init(Parameters);
		if (iMaxOutputBlockSize2 != 0)
			FACOutput.Init(iMaxOutputBlockSize2);
		else if (iOutputBlockSize2 != 0)
			FACOutput.Init(iOutputBlockSize2);
		if (iMaxOutputBlockSize3 != 0)
			SDCOutput.Init(iMaxOutputBlockSize3);
		else if (iOutputBlockSize3 != 0)
			SDCOutput.Init(iOutputBlockSize3);
		MSCOutput.ResetStreaming();
		DeinterleavedOutput.Clear();
		bDoInit = false;
	}

	if (InputBuffer.GetFillLevel() < iInputBlockSize)
		return false;

	bool streamEnabled = bPayloadEnabled;
#ifdef DREAM_CH32H417
	streamEnabled = streamEnabled && !dream_ch32_acquisition_overlay_active();
#endif
	if (streamEnabled)
	{
		if (!MSCOutput.PrepareStreaming(Parameters, DeinterleavedOutput))
		{
			streamEnabled = false;
			MSCOutput.ResetStreaming();
		}
	}
	else
	{
		MSCOutput.ResetStreaming();
		DeinterleavedOutput.Clear();
	}
	pvecInputData = InputBuffer.Get(iInputBlockSize);
	pStreamingMSC = streamEnabled ? &MSCOutput : nullptr;
	bDropStreamingMSC = bPayloadEnabled && !streamEnabled;
#ifdef DREAM_CH32H417
    const CCellMappingTable& map = Parameters.CellMappingTable;
    const int absoluteSymbol = iCurrentFrameID * iNumSymPerFrame + iSymbolCounter;
    pvecOutputData2 = ControlWriteBuffer(FACOutput,
        map.veciNumFACSym[absoluteSymbol], NUM_FAC_CELLS, 0);
    const int sdcIncoming =
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
        Parameters.eAcquiState == AS_NO_SIGNAL ? 0 :
#endif
        map.veciNumSDCSym[absoluteSymbol];
    pvecOutputData3 = ControlWriteBuffer(SDCOutput,
        sdcIncoming, iNumSDCCellsPerSFrame, 1);
#else
	pvecOutputData2 = FACOutput.QueryWriteBuffer();
	pvecOutputData3 = SDCOutput.QueryWriteBuffer();
#endif
	ProcessDataThreadSave(Parameters);
	pStreamingMSC = nullptr;
	bDropStreamingMSC = false;

	if (bResetBuf)
	{
		bResetBuf = false;
		MSCOutput.ResetStreaming();
		DeinterleavedOutput.Clear();
	}
	else if (streamEnabled)
		MSCOutput.FinishStreamingSymbol(pvecInputData->GetExData(),
				DeinterleavedOutput);

	if (bResetBuf2)
	{
		bResetBuf2 = false;
		FACOutput.Clear();
	}
	else
		FACOutput.Put(iOutputBlockSize2);

	if (bResetBuf3)
	{
		bResetBuf3 = false;
		SDCOutput.Clear();
	}
	else
		SDCOutput.Put(iOutputBlockSize3);

	return true;
}
#endif

void COFDMCellDemapping::InitInternal(CParameter& Parameters)
{
	const CCellMappingTable& Param = Parameters.CellMappingTable;

	iNumSymPerFrame = Param.iNumSymPerFrame;
	iNumCarrier = Param.iNumCarrier;
	iNumUsefMSCCellsPerFrame = Param.iNumUsefMSCCellsPerFrame;
	iNumSDCCellsPerSFrame = Param.iNumSDCCellsPerSFrame;

	/* Init symbol-counter and internal frame counter */
	iSymbolCounter = 0;
	iCurrentFrameID = 0;

	/* Init cell-counter */
	iSDCCellCounter = 0;
	iMSCCellCounter = 0;
	iFACCellCounter = 0;

	/* Define block-sizes for input and output of the module ---------------- */
	/* Input */
	iInputBlockSize = iNumCarrier;

	/* Define space for output cyclic buffers. We must consider enough headroom
	   otherwise the buffers could overrun */
	/* FAC, one block is exactly finished when last symbol with FAC cells is
	   processed */
	iMaxOutputBlockSize2 = NUM_FAC_BITS_PER_BLOCK;
#ifdef DREAM_CH32H417
	/* Live FEC can wait for IQ-ring headroom. Retain a complete FAC block
	   plus the next frame's cells while the foreground drains that backlog. */
	iMaxOutputBlockSize2 *= 2;
#endif
	/* SDC, one block is exactly finished when last symbol with SDC cells is
	   processed */
	iMaxOutputBlockSize3 =
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
		Parameters.eAcquiState == AS_NO_SIGNAL ? 0 :
#endif
		Param.iNumSDCCellsPerSFrame;
	/* MSC, since the MSC logical frames must not end at the end of one symbol
	   (could be somewhere in the middle of the symbol), the output buffer must
	   accept more cells than one logical MSC frame is long. The worst case is
	   that the block ends right at the beginning of one symbol; in this case we
	   have an overhang of approximately one symbol of MSC cells */
	iMaxOutputBlockSize = bPayloadEnabled ?
		Param.iNumUsefMSCCellsPerFrame + Param.iMaxNumMSCSym : 0;
}
