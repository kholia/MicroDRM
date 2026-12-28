/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	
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

#if !defined(OFDMCELLMAPPING_H__3B0BA660_CA63_4344_BB2BE7A0D31912__INCLUDED_)
#define OFDMCELLMAPPING_H__3B0BA660_CA63_4344_BB2BE7A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../Parameter.h"
#include "../util/Modul.h"
#include "../tables/TableCarMap.h"
#include "../tables/TableFAC.h"

class CSymbDeinterleaver;

/* Classes ********************************************************************/
class COFDMCellMapping : public CTransmitterModul<_COMPLEX, _COMPLEX>
{
public:
	COFDMCellMapping() {}
	virtual ~COFDMCellMapping() {}

protected:
	int			iNumSymPerFrame;
	int			iNumCarrier;
	int			iSymbolCounter;
	_COMPLEX*	pcDummyCells;

	virtual void InitInternal(CParameter& TransmParam);
	virtual void ProcessDataInternal(CParameter& TransmParam);
};

class COFDMCellDemapping : public CReceiverModul<CEquSig, CEquSig>
{
public:
	COFDMCellDemapping() :
#ifdef DREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK
		  bPayloadEnabled(false),
#else
		  /* Host/desktop receivers do not run the CH32 acquisition overlay,
		     so nothing later promotes this gate after SDC lock. */
		  bPayloadEnabled(true),
#endif
		  iDebugResetPush(0), iDebugResetSymbolID(0),
		  iDebugResetFrameID(0), iDebugResetCellCount(0)
#ifdef DREAM_STREAMING_MSC
		, pStreamingMSC(nullptr), bDropStreamingMSC(false)
#endif
	{}
	virtual ~COFDMCellDemapping() {}
	void SetPayloadEnabled(bool enabled) {
		if (bPayloadEnabled != enabled) {
			bPayloadEnabled = enabled;
			SetInitFlag();
		}
	}
	bool PayloadEnabled() const { return bPayloadEnabled; }
	uint32_t DebugResetPush() const { return iDebugResetPush; }
	uint32_t DebugResetSymbolID() const { return iDebugResetSymbolID; }
	uint32_t DebugResetFrameID() const { return iDebugResetFrameID; }
	uint32_t DebugResetCellCount() const { return iDebugResetCellCount; }
#ifdef DREAM_STREAMING_MSC
	using CReceiverModul<CEquSig, CEquSig>::ProcessData;
	/* Scatter MSC cells directly into the symbol-deinterleaver matrix while
	 * demapping FAC/SDC. This removes the full-frame MSC transfer FIFO and its
	 * complete write/read pass. */
	bool ProcessData(CParameter& Parameters, CBuffer<CEquSig>& InputBuffer,
			 CSymbDeinterleaver& MSCOutput,
			 CSingleBuffer<CEquSig>& DeinterleavedOutput,
			 CBuffer<CEquSig>& FACOutput, CBuffer<CEquSig>& SDCOutput);
#endif

protected:
	int		iNumSymPerFrame;
	int		iNumCarrier;
	int		iNumUsefMSCCellsPerFrame;
	int		iNumSDCCellsPerSFrame;

	int		iSymbolCounter;
	int		iCurrentFrameID;

	int		iSDCCellCounter;
	int		iMSCCellCounter;
	int		iFACCellCounter;
	bool	bPayloadEnabled;
	uint32_t iDebugResetPush;
	uint32_t iDebugResetSymbolID;
	uint32_t iDebugResetFrameID;
	uint32_t iDebugResetCellCount;
#ifdef DREAM_STREAMING_MSC
	CSymbDeinterleaver*	pStreamingMSC;
	bool	bDropStreamingMSC;
#endif

	virtual void InitInternal(CParameter& Parameters);
	virtual void ProcessDataInternal(CParameter& Parameters);
};


#endif // !defined(OFDMCELLMAPPING_H__3B0BA660_CA63_4344_BB2BE7A0D31912__INCLUDED_)
