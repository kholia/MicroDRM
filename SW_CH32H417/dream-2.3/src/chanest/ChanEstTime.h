/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Base class of all channel estimation modules in time diretion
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

#if !defined(CHANESTTIME_H__3B0BA6346234660_CA63_34523457A0D31912__INCLUDED_)
#define CHANESTTIME_H__3B0BA6346234660_CA63_34523457A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../Parameter.h"
#include "../util/Vector.h"
#include "../matlib/Matlib.h"


/* Classes ********************************************************************/
/* Pilot modification class (e.g., rotation of complex std::vector) */
class CPilotModiClass
{
public:
	CPilotModiClass() {}
	virtual ~CPilotModiClass() {}

	void InitRot(CParameter& Parameter);

//protected:
	_COMPLEX Rotate(const _COMPLEX cI, const int iCN, const int iTiDi) const;
	_COMPLEX RotationPhasor(const int iCN, const int iTiDi) const;
	_COMPLEX RotationStep(int spacing, int timeDiff) const;

private:
	int		iKminAbs;
	_REAL	rArgMult;
#ifdef DREAM_CH32_PILOT_GRID_ROTATION
    bool bModeBPhase;
#endif
};

/* A Wiener pilot uses several taps with the same timing correction. Keep
   exact sin/cos results for this carrier, without approximating the phase
   or retaining a carrier-by-time table in scarce MCU RAM. */
class CPilotRotationCache
{
public:
	explicit CPilotRotationCache(const CPilotModiClass& owner) : owner(owner), count(0), carrier(0) {}
	void Reset(int nextCarrier) { count = 0; carrier = nextCarrier; }
	_COMPLEX Rotate(_COMPLEX value, int timeDiff) {
		if (timeDiff == 0) return value;
		for (unsigned i = 0; i < count; ++i)
			if (deltas[i] == timeDiff) return phasors[i] * value;
		const _COMPLEX phase = owner.RotationPhasor(carrier, timeDiff);
		if (count < capacity) {
			deltas[count] = timeDiff;
			phasors[count++] = phase;
		}
		return phase * value;
	}
private:
	static const unsigned capacity = 12; // nine Wiener taps + three correlation taps
	const CPilotModiClass& owner;
	int deltas[capacity];
	_COMPLEX phasors[capacity];
	unsigned count;
	int carrier;
};


#ifdef DREAM_CH32_PILOT_GRID_ROTATION
/* Consecutive scattered pilots use the same carrier spacing. Reuse a phase
   step for each timing correction and re-anchor periodically to bound error. */
class CPilotGridRotation
{
public:
    CPilotGridRotation(const CPilotModiClass& owner, int spacing)
        : owner(owner), spacing(spacing), used(0) {}

    // One tap sees the same timing delta for every carrier on its phase.
    // Resolve its cache entry on first use to keep the phasor sequence intact.
    enum Slot : signed char { Unresolved = -2, Uncached = -1 };

    _COMPLEX Rotate(_COMPLEX value, int carrier, int timeDiff, Slot& slot)
    {
        if (timeDiff == 0)
            return value;

        if (slot == Unresolved)
        {
            unsigned i = 0;
            while (i < used && entries[i].timeDiff != timeDiff)
                ++i;

            if (i == used && used < capacity)
            {
                entries[used++] = {owner.RotationPhasor(carrier, timeDiff),
                                   owner.RotationStep(spacing, timeDiff),
                                   timeDiff, carrier, 0};
            }
            slot = i < used ? static_cast<Slot>(i) : Uncached;
        }
        if (slot == Uncached)
            return Multiply(owner.RotationPhasor(carrier, timeDiff), value);

        Entry& entry = entries[slot];
        const int advance = carrier - entry.carrier;
        if (advance != 0)
        {
            if (advance > 0 && advance <= 4 * spacing &&
                entry.distance + advance <= 16 * spacing)
            {
                for (int remaining = advance; remaining > 0; remaining -= spacing)
                    entry.phase = Multiply(entry.phase, entry.step);
                entry.distance += advance;
            }
            else
            {
                entry.phase = owner.RotationPhasor(carrier, timeDiff);
                entry.distance = 0;
            }
            entry.carrier = carrier;
        }
        return Multiply(entry.phase, value);
    }

private:
    struct Entry {
        _COMPLEX phase;
        _COMPLEX step;
        int timeDiff;
        int carrier;
        int distance;
    };

    static _COMPLEX Multiply(_COMPLEX a, _COMPLEX b)
    {
        return _COMPLEX(a.real() * b.real() - a.imag() * b.imag(),
                        a.real() * b.imag() + a.imag() * b.real());
    }

    static const unsigned capacity = 12;
    const CPilotModiClass& owner;
    int spacing;
    unsigned used;
    Entry entries[capacity];
};
#endif

/* Base class for channel estimation in time direction. Defines the prototypes
   which are common for derived classes */
class CChanEstTime : public CPilotModiClass
{
public:
	CChanEstTime() {}
	virtual ~CChanEstTime() {}

	virtual _REAL Estimate(CVectorEx<_COMPLEX>* pvecInputData, 
						  CComplexVector& veccOutputData, 
						  CVector<CCellMap>& veciMapTab,
						  CVector<CPilotCell>& veccPilotCells, _REAL rSNR) = 0;

	virtual int Init(CParameter& Parameter) = 0;
};


#endif // !defined(CHANESTTIME_H__3B0BA6346234660_CA63_34523457A0D31912__INCLUDED_)
