/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Channel estimation in time direction, base class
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

#include "ChanEstTime.h"
#include "../tables/TableDRMGlobal.h"

#ifdef DREAM_CH32_PILOT_GRID_ROTATION
/* Mode B's 1024-bin phase grid gives an exact integer reduction modulo a
 * turn. Fold to the nearest quarter turn before evaluating sin and cos. */
static inline _COMPLEX mode_b_phase(uint32_t index)
{
    index &= 1023u;
    const int quarter = (index + 128u) >> 8;
    const float x = (static_cast<int>(index) - quarter * 256)
                    * (-6.2831853071795864769f / 1024);
    const float x2 = x * x;
    const float re = 1.0f + x2 * (-0.5f + x2 * (1.0f/24 + x2 *
                     (-1.0f/720 + x2 * (1.0f/40320))));
    const float im = x + x * x2 * (-1.0f/6 + x2 * (1.0f/120 + x2 *
                       (-1.0f/5040 + x2 * (1.0f/362880))));
    switch (quarter & 3) {
        case 0: return {re, im};
        case 1: return {im, -re};
        case 2: return {-re, -im};
        default: return {-im, re};
    }
}
#endif


/* Implementation *************************************************************/
void CPilotModiClass::InitRot(CParameter& Parameter) 
{
	/* Inits for timing correction. We need FFT size and start carrier */
	/* Pre calculate the argument of the exp function */
	rArgMult = (_REAL) -2.0 * crPi / Parameter.CellMappingTable.iFFTSizeN;
	
	/* Index of minimum useful carrier */
	iKminAbs = Parameter.CellMappingTable.iShiftedKmin;
#ifdef DREAM_CH32_PILOT_GRID_ROTATION
    bModeBPhase = Parameter.CellMappingTable.iFFTSizeN == RMB_FFT_SIZE_N;
#endif
}

_COMPLEX CPilotModiClass::RotationPhasor(const int iCN, const int iTiDi) const
{
#ifdef DREAM_CH32_PILOT_GRID_ROTATION
    if (bModeBPhase)
        return mode_b_phase(static_cast<uint32_t>(iTiDi) *
                            static_cast<uint32_t>(iKminAbs + iCN));
#endif
	const _REAL rArg = rArgMult * iTiDi * (iKminAbs + iCN);
	return _COMPLEX(cos(rArg), sin(rArg));
}

#ifdef DREAM_CH32_PILOT_GRID_ROTATION
_COMPLEX CPilotModiClass::RotationStep(int spacing, int timeDiff) const
{
    if (bModeBPhase)
        return mode_b_phase(static_cast<uint32_t>(timeDiff) *
                            static_cast<uint32_t>(spacing));
    const _REAL angle = rArgMult * timeDiff * spacing;
    return _COMPLEX(cos(angle), sin(angle));
}
#endif

_COMPLEX CPilotModiClass::Rotate(const _COMPLEX cI, const int iCN,
								 const int iTiDi) const
{
	/* If "iTiDi" equals "0", rArg is also "0", we need no cos or sin
	   function */
	if (iTiDi != 0)
	{
		/* First calculate the argument */

		/* * exp(2 * pi * TimeDiff / norm) */
		return RotationPhasor(iCN, iTiDi) * cI;
	}
	else
		return cI;
}
