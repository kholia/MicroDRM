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

#if !defined(CHANNEL_CODE_H__3B0BA660_CA63345347A0D31912__INCLUDED_)
#define CHANNEL_CODE_H__3B0BA660_CA63345347A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../tables/TableMLC.h"
#include "../util/Vector.h"
#include "../Parameter.h"

#ifdef DREAM_CH32H417
typedef uint8_t CPuncturePattern;
#else
typedef int CPuncturePattern;
#endif

/* Classes ********************************************************************/
class CChannelCode
{
public:
    CChannelCode();
    virtual ~CChannelCode() {}

    inline _BINARY Convolution(const _BYTE byNewStateShiftReg,
                               const int iGenPolyn) const
    {
        /* Mask bits with generator polynomial and get convolution result from
           pre-calculated table (speed optimization). Since we have a AND
           operation on the "byGeneratorMatrix", the index of the convolution
           table cannot exceed the size of the table (although the value in
           "byNewStateShiftReg" can be larger) */
        return vecbiParity[byNewStateShiftReg & byGeneratorMatrix[iGenPolyn]];
    }

    void GenPuncPatTable(CVector<CPuncturePattern>& vecReturn,
                         ECodScheme eNewCodingScheme,
                         EChanType eNewChannelType,
                         int iN1, int iN2,
                         int iNewNumOutBitsPartA,
                         int iNewNumOutBitsPartB,
                         int iPunctPatPartA, int iPunctPatPartB,
                         int iLevel);


protected:
    static inline CPuncturePattern PuncturePatternAt(
            const CVector<CPuncturePattern>& patterns, int index)
    {
#ifdef DREAM_CH32H417
        const CPuncturePattern packed = patterns[index >> 1];
        return static_cast<CPuncturePattern>(
            (packed >> ((index & 1) * 4)) & 0x0f);
#else
        return patterns[index];
#endif
    }

    static inline void SetPuncturePattern(
            CVector<CPuncturePattern>& patterns, int index,
            CPuncturePattern pattern)
    {
#ifdef DREAM_CH32H417
        CPuncturePattern& packed = patterns[index >> 1];
        const unsigned shift = static_cast<unsigned>(index & 1) * 4u;
        packed = static_cast<CPuncturePattern>(
            (packed & ~(0x0fu << shift)) |
            ((static_cast<unsigned>(pattern) & 0x0fu) << shift));
#else
        patterns[index] = pattern;
#endif
    }


private:
#ifdef DREAM_CH32H417
    /* All MLC engines use the same immutable parity truth table. Keeping one
       copy per Viterbi/encoder instance cost over 9 KiB in CDRMReceiver. */
    static _BINARY vecbiParity[1 << SIZEOF__BYTE];
    static bool bParityInitialized;
#else
    _BINARY vecbiParity[1 << SIZEOF__BYTE];
#endif
};


#endif // !defined(CHANNEL_CODE_H__3B0BA660_CA63345347A0D31912__INCLUDED_)
