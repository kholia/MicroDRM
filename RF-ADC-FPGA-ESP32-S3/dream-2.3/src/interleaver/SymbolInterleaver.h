/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	See SymbolInterleaver.cpp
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

#if !defined(CONVINTERLEAVER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
#define CONVINTERLEAVER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../Parameter.h"
#include "../util/Modul.h"
#include "BlockInterleaver.h"


/* Definitions ****************************************************************/
#define D_LENGTH_SHORT_INTERL		1
#define D_LENGTH_LONG_INTERL		5

/* This constant is defined in DRM-standard for MSC Cell Interleaving */
#define SYMB_INTERL_CONST_T_0		5


/* Classes ********************************************************************/
class CSymbInterleaver : public CTransmitterModul<_COMPLEX, _COMPLEX>, 
						 public CBlockInterleaver
{
public:
	CSymbInterleaver() {}
	virtual ~CSymbInterleaver() {}

protected:
	int					iN_MUX;
	CMatrix<_COMPLEX>	matcInterlMemory;
	CVector<int>		veciCurIndex;
	CVector<int>		veciIntTable;
	int					iD;

	virtual void InitInternal(CParameter& TransmParam);
	virtual void ProcessDataInternal(CParameter& TransmParam);
};

class CSymbDeinterleaver : public CReceiverModul<CEquSig, CEquSig>, 
						   public CBlockInterleaver
{
public:
	CSymbDeinterleaver()
#ifdef DREAM_STREAMING_MSC
		: iStreamInput(0), iStreamPending(0), bStreamFrameComplete(false),
		  iDebugStreamCells(0), iDebugStreamFrames(0), iDebugStreamResets(0)
#endif
	{
#ifdef DREAM_CH32_WIDE_DRM
		/* Allocate the largest live block before acquisition fragments the
		 * primary arena. Retain it across mode changes and reacquisition. */
		wideHistory.Init(D_LENGTH_LONG_INTERL * 5464);
#endif
	}
	virtual ~CSymbDeinterleaver() {}
#ifdef DREAM_CH32H417
	/* The oldest interleaver row is already the decoder input. Publish that
	 * row directly instead of copying a complete MSC frame into DeintlBuf. */
	using CReceiverModul<CEquSig, CEquSig>::ProcessData;
	bool ProcessData(CParameter& Parameters, CBuffer<CEquSig>& InputBuffer,
					 CSingleBuffer<CEquSig>& OutputBuffer);
#endif
#ifdef DREAM_STREAMING_MSC
	/* The cell demapper calls this streaming sink while it scans one OFDM
	 * symbol. The tiny inline push is the software form of a ready/valid RTL
	 * input: one compact cell enters, one matrix location is written. */
	bool PrepareStreaming(CParameter& Parameters,
			CSingleBuffer<CEquSig>& OutputBuffer);
	bool PushStreamingCell(const CEquSig& cell) {
		if (bStreamFrameComplete) {
			if (iStreamPending == vecStreamPending.Size())
				return false;
			vecStreamPending[iStreamPending++] = cell;
			return true;
		}
		if (iStreamInput >= iN_MUX)
			return false;
		matcDeinterlMemory[veciCurIndex[iStreamInput % iD]]
			[veciIntTable[iStreamInput]] = cell;
		++iDebugStreamCells;
		if (++iStreamInput == iN_MUX)
		{
			bStreamFrameComplete = true;
			++iDebugStreamFrames;
		}
		return true;
	}
	void FinishStreamingSymbol(CExtendedVecData& metadata,
			CSingleBuffer<CEquSig>& OutputBuffer);
	void ResetStreaming() {
		if (iStreamInput != 0 || iStreamPending != 0 || bStreamFrameComplete)
			++iDebugStreamResets;
		iStreamInput = iStreamPending = 0;
		bStreamFrameComplete = false;
	}
	uint32_t DebugStreamingCells() const { return iDebugStreamCells; }
	uint32_t DebugStreamingFrames() const { return iDebugStreamFrames; }
	uint32_t DebugStreamingResets() const { return iDebugStreamResets; }
	uint32_t DebugStreamingPendingCells() const {
		return static_cast<uint32_t>(iStreamInput + iStreamPending);
	}
	uint32_t DebugStreamingFrameCells() const {
		return static_cast<uint32_t>(iN_MUX);
	}
#endif
#ifdef DREAM_CH32H417
	void ReleaseStorage() {
		matcDeinterlMemory.Init(0, 0);
		veciCurIndex.Free();
		veciIntTable.Free();
		vecStreamPending.Free();
		iN_MUX = iD = iInitCnt = iStreamInput = iStreamPending = 0;
		bStreamFrameComplete = false;
		SetInitFlag();
	}
#endif

protected:
	int					iN_MUX;
	CMatrix<CEquSig>	matcDeinterlMemory;
#ifdef DREAM_CH32_WIDE_DRM
	CVector<CEquSig> wideHistory;
	CVector<CEquSig> wideHistoryRows[D_LENGTH_LONG_INTERL];
#endif
	CVector<int>		veciCurIndex;
#ifdef DREAM_CH32H417
	CVector<uint16_t>	veciIntTable;
#else
	CVector<int>		veciIntTable;
#endif
	int					iD;
	int					iInitCnt;
#ifdef DREAM_STREAMING_MSC
	int					iStreamInput;
	CVector<CEquSig>	vecStreamPending;
	int					iStreamPending;
	bool				bStreamFrameComplete;
	uint32_t			iDebugStreamCells;
	uint32_t			iDebugStreamFrames;
	uint32_t			iDebugStreamResets;
#endif

	virtual void InitInternal(CParameter& Parameters);
	virtual void ProcessDataInternal(CParameter& Parameters);
};


#endif // !defined(CONVINTERLEAVER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
