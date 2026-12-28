/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	See DataDecoder.cpp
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

#if !defined(DATADECODER_H__3B0BA660_CA3452363E7A0D31912__INCLUDED_)
#define DATADECODER_H__3B0BA660_CA3452363E7A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../Parameter.h"
#include "../util/Modul.h"
#include "../util/CRC.h"
#include "../util/Vector.h"
#include "DABMOT.h"
#include "MOTSlideShow.h"

class CExperiment;
class CJournaline;
class CNews;

/* Definitions ****************************************************************/
/* Maximum number of packets per stream */
#define MAX_NUM_PACK_PER_STREAM					4

/* Define for application types */
#define DAB_AT_DREAM_EXPERIMENTAL 1
#define DAB_AT_MOTSLIDESHOW 2
#define DAB_AT_BROADCASTWEBSITE 3
#define DAB_AT_TPEG 4
#define DAB_AT_DGPS 5
#define DAB_AT_TMC 	6
#define DAB_AT_EPG 	7
#define DAB_AT_JAVA 	8
#define DAB_AT_DMB 	9
#define DAB_AT_IPDC 	0xa
#define DAB_AT_VOICE 	0xb
#define DAB_AT_MIDDLEWARE 	0xc
#define DAB_AT_JOURNALINE 0x44A

#ifdef DREAM_EMBEDDED_JOURNALINE_ONLY
/* MSC data groups carry byte-oriented Journaline payloads.  Keeping each
 * wire bit in a std::vector byte costs 8x the payload and geometric growth
 * transiently needs both old and new buffers.  The Journaline file ingest
 * path already uses 8192 bytes as its maximum data-group size. */
# ifndef DREAM_EMBEDDED_JOURNALINE_DATA_UNIT_BYTES
#  define DREAM_EMBEDDED_JOURNALINE_DATA_UNIT_BYTES 8192
# endif
#endif

class CDataDecoder:public CReceiverModul < _BINARY, _BINARY >
{
  public:
    CDataDecoder ();
    virtual ~CDataDecoder ();

    enum EAppType
    { AT_NOT_SUP, AT_MOTSLIDESHOW, AT_JOURNALINE,
	AT_BROADCASTWEBSITE, AT_TPEG, AT_DGPS, AT_TMC, AT_EPG,
	    AT_JAVA, AT_EXPERIMENTAL, AT_DMB, AT_VOICE, AT_MIDDLEWARE, AT_IPDC
    };

    bool GetMOTObject (CMOTObject & NewPic, const EAppType eAppTypeReq);
    bool GetMOTDirectory (CMOTDirectory & MOTDirectoryOut, const EAppType eAppTypeReq);
	CMOTDABDec *getApplication(int iPacketID) {
#ifdef DREAM_EMBEDDED_JOURNALINE_ONLY
		(void)iPacketID;
		return nullptr;
#else
		return (iPacketID>=0 && iPacketID<3)?&MOTObject[iPacketID]:nullptr;
#endif
	}
    void GetNews (const int iObjID, CNews & News);
    EAppType GetAppType ()
    {
		return eAppType[iServPacketID];
    }

  protected:
    class CDataUnit
    {
      public:
#ifndef DREAM_EMBEDDED_JOURNALINE_ONLY
	CVector < _BINARY > vecbiData;
#endif
	bool bOK;
	bool bReady;

	void Reset ()
	{
#ifndef DREAM_EMBEDDED_JOURNALINE_ONLY
	    vecbiData.Init (0);
#endif
	    bOK = false;
	    bReady = false;
	}
    };

    int iTotalPacketSize;
    int iNumDataPackets;
    int iMaxPacketDataSize;
    int iServPacketID;
    CVector < int >veciCRCOk;

    bool DoNotProcessData;

    int iContInd[MAX_NUM_PACK_PER_STREAM];
    CDataUnit DataUnit[MAX_NUM_PACK_PER_STREAM];
#ifdef DREAM_EMBEDDED_JOURNALINE_ONLY
    _BYTE journalineDataUnit[DREAM_EMBEDDED_JOURNALINE_DATA_UNIT_BYTES];
    size_t journalineDataUnitBytes;
#endif
#ifndef DREAM_EMBEDDED_JOURNALINE_ONLY
    CMOTDABDec MOTObject[MAX_NUM_PACK_PER_STREAM];
#endif
    CJournaline& Journaline;
#ifndef DREAM_EMBEDDED_JOURNALINE_ONLY
    CExperiment& Experiment;
#endif
    uint32_t iOldJournalineServiceID;

    EAppType eAppType[MAX_NUM_PACK_PER_STREAM];

    virtual void InitInternal (CParameter & Parameters);
    virtual void ProcessDataInternal (CParameter & Parameters);

#ifndef DREAM_EMBEDDED_JOURNALINE_ONLY
    int iEPGService;
    int iEPGPacketID;
    void DecodeEPG(const CParameter& Parameters);
#endif
	EAppType GetAppType(const CDataParam&);

};


#endif // !defined(DATADECODER_H__3B0BA660_CA3452363E7A0D31912__INCLUDED_)
