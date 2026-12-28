/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001-2006
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Global definitions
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

#ifndef GLOBALDEFINITIONS_H
#define GLOBALDEFINITIONS_H

#include <complex>
#include <string>
#include <cstdio>
#include <limits>
#include <cmath>
#include "tables/TableDRMGlobal.h"
#ifndef M_PI
# define M_PI (3.14159265358979323846)
#endif

/* Definitions ****************************************************************/
/* When you define the following flag, a directory called
   "test" MUST EXIST in the windows directory (or linux directory if you use
   Linux)! */
#define _DEBUG_
#undef _DEBUG_

#ifdef _WIN32 /* For Windows set flags here, otherwise it is set by configure */

# undef NOMINMAX
# define NOMINMAX 1

//# define DLL_EXPORT 1
//# undef DLL_EXPORT 1

#endif /* _WIN32 */

/* set sensible defaults for QT */
#ifdef QT_CORE_LIB
# include <qglobal.h>
# if QT_VERSION < 0x040600
#  error Qt version too old, need at least Qt 4.6
# endif
#else
# define qDebug(...) do {} while (0)
#endif

/* Choose algorithms -------------------------------------------------------- */
/* There are two algorithms available for frequency offset estimation for
   tracking mode: Using frequency pilots or the guard-interval correlation. In
   case of guard-interval correlation (which will be chosen if this macro is
   defined), the Hilbert filter in TimeSync must be used all the time -> more
   CPU usage. Also, the frequency tracking range is smaller */
#undef USE_FRQOFFS_TRACK_GUARDCORR

/* The sample rate offset estimation can be done using the frequency pilots or
   the movement of the estimated impulse response. Defining this macro will
   enable the frequency pilot based estimation. Simulations showed that this
   method is more vulnerable to bad channel situations */
#undef USE_SAMOFFS_TRACK_FRE_PIL

/* Using max-log MAP decoder. A lot more memory and CPU is needed for this
   method. This is just for showing the potential of an improved decoding
   method and should not be activated for the "regular" version of Dream */
#undef USE_MAX_LOG_MAP

/* This method tries to speed up the audio output after a re-synchronization
   when long symbol interleaver is used. We work with erasure symbols to mark
   data which is not yet received. We hope that the channel decoder can still
   decode audio even if not all data is yet received to fill the interleaver
   history */
#define USE_ERASURE_FOR_FASTER_ACQ

/* If the following macro is defined, the Wiener filter for channel estimation
   in time direction will be a Decision-Directed channel estimation ->
   additional to the actual pilot cells, hard decisions about the data cells
   are used as new pilots, too */
#undef USE_DD_WIENER_FILT_TIME

/* CH32 originally introduced the direct MSC demapper-to-deinterleaver path.
 * Keep it as the MCU default, but expose the bit-exact structural optimization
 * independently so platforms such as Android can use it without selecting any
 * CH32-specific numeric DSP backend. */
#if defined(DREAM_CH32H417) && !defined(DREAM_STREAMING_MSC)
# define DREAM_STREAMING_MSC 1
#endif


/* Define the application specific data-types ------------------------------- */
#ifdef DREAM_REAL_FLOAT
typedef	float							_REAL;
#else
typedef	double							_REAL;
#endif
typedef	std::complex<_REAL>				_COMPLEX;
typedef short							_SAMPLE;
typedef unsigned char					_BYTE;

// bool seems not to work with linux TODO: Fix Me!
typedef unsigned char/*bool*/			_BINARY;

#if HAVE_STDINT_H
# include <stdint.h>
#elif HAVE_INTTYPES_H
# include <inttypes.h>
#elif defined(_WIN32)
# ifndef HAVE_INT8_T
#  define HAVE_INT8_T 1
typedef signed char int8_t;
# endif
# ifndef HAVE_INT16_T
#  define HAVE_INT16_T 1
typedef signed __int16 int16_t;
# endif
# ifndef HAVE_INT32_T
#  define HAVE_INT32_T 1
typedef signed __int32 int32_t;
# endif
typedef unsigned char uint8_t;
# ifndef HAVE_U_INT16_T
#  define HAVE_U_INT16_T 1
typedef unsigned __int16 uint16_t;
# endif
# ifndef HAVE_U_INT32_T
#  define HAVE_U_INT32_T 1
typedef unsigned __int32 uint32_t;
# endif
typedef signed __int64 int64_t;
typedef unsigned __int64 uint64_t;
#else
typedef signed char int8_t;
typedef unsigned char uint8_t;
#ifndef _INT16_T
    typedef signed int int16_t;
#endif
#ifndef _UINT16_T
typedef unsigned int uint16_t;
#endif
#ifndef _INT32_T
typedef signed long int32_t;
#endif
#ifndef _UINT32_T
typedef unsigned long uint32_t;
#endif
typedef signed long long int64_t;
typedef unsigned long long uint64_t;
#endif

/* Define type-specific information */
#define SIZEOF__BYTE					8
#define _MAXSHORT						std::numeric_limits<int16_t>::max()
#define _MAXREAL						((_REAL) 3.4e38) /* Max for float */

#ifdef USE_ERASURE_FOR_FASTER_ACQ
/* Use max-value for showing that this is an erasure */
# define ERASURE_TAG_VALUE				_MAXREAL
#endif


/* MAP ---------------------------------------------------------------------- */
#ifdef USE_MAX_LOG_MAP
typedef _REAL							_DECISION;
# define ML_SOFT_INF_MAX_VALUE			((_DECISION) 1e10)
inline _BINARY ExtractBit(_DECISION dD) {
    return dD > 0 ? 1 : 0;
}
inline _DECISION BitToSoft(_BINARY biB) {
    return biB == 0 ? -1.0 : 1.0;
}
#else
typedef _BINARY							_DECISION;
#define ExtractBit(a)					(a)
#define BitToSoft(a)					(a)
#endif


/* Definitions for window message system ------------------------------------ */
typedef unsigned int					_MESSAGE_IDENT;
#define MS_FAC_CRC						1	/* MS: Message */
#define MS_SDC_CRC						2
#define MS_MSC_CRC						3
#define MS_FRAME_SYNC					4
#define MS_TIME_SYNC					5
#define MS_IOINTERFACE					6
#define MS_RESET_ALL					7
#define MS_MOT_OBJ_STAT					8

#define GUI_CONTROL_UPDATE_TIME			500	/* Milliseconds */
#define GUI_CONTROL_UPDATE_TIME_FAST	250	/* Milliseconds */


/* Global enumerations ------------------------------------------------------ */
enum ESpecOcc {SO_0, SO_1, SO_2, SO_3, SO_4, SO_5}; /* SO: Spectrum Occupancy */
enum ERobMode {RM_ROBUSTNESS_MODE_A, RM_ROBUSTNESS_MODE_B,
               RM_ROBUSTNESS_MODE_C, RM_ROBUSTNESS_MODE_D,
               RM_ROBUSTNESS_MODE_E,
               RM_NO_MODE_DETECTED
              }; /* RM: Robustness Mode */


/* Constants ---------------------------------------------------------------- */
const _REAL crPi = M_PI;


#define S9_DBUV 34.0 /* S9 in dBuV for converting HamLib S-meter readings to RSCI format */

/* Define a number for the case: log10(0), which would lead to #inf */
#define RET_VAL_LOG_0					(-200.0)




/* Classes ********************************************************************/
/* For metric */
#ifndef DREAM_CH32_COMPACT_EQUSIG
class CDistance
{
public:
    /* Distance towards 0 or towards 1 */
    _REAL rTow0;
    _REAL rTow1;
};
#endif

/* Viterbi needs information of equalized received signal and channel */
#ifdef DREAM_CH32_COMPACT_EQUSIG
/* Equalized constellation coordinates feed only the QAM distance metric.
 * Signed Q5 covers +/-4 with 1/32 steps: comfortably beyond normalized DRM
 * 64-QAM while cutting every cell FIFO and long-interleaver row in half versus
 * float. Outliers are deliberately saturated instead of wrapping. */
class CCompactComplex
{
public:
    CCompactComplex() : iReal(0), iImag(0) {}
    CCompactComplex(const _COMPLEX& value) { Set(value); }

    CCompactComplex& operator=(const _COMPLEX& value) {
        Set(value);
        return *this;
    }
    operator _COMPLEX() const { return _COMPLEX(real(), imag()); }
    friend _COMPLEX operator/(const _COMPLEX& left,
                              const CCompactComplex& right) {
        return left / static_cast<_COMPLEX>(right);
    }
    friend _COMPLEX operator*(const _COMPLEX& left,
                              const CCompactComplex& right) {
        return left * static_cast<_COMPLEX>(right);
    }
    _REAL real() const { return (_REAL)iReal / (_REAL)32.0; }
    _REAL imag() const { return (_REAL)iImag / (_REAL)32.0; }

public:
    union CFloatBits { float value; uint32_t bits; };

    static uint16_t FloatToHalf(float value) {
        CFloatBits source;
        source.value = value;
        const uint32_t sign = (source.bits >> 16) & 0x8000U;
        uint32_t magnitude = source.bits & 0x7fffffffU;

        if (magnitude >= 0x7f800000U) {
            const uint16_t payload = (magnitude & 0x007fffffU) ? 0x0200U : 0U;
            return static_cast<uint16_t>(sign | 0x7c00U | payload);
        }
        if (magnitude > 0x477fefffU)
            return static_cast<uint16_t>(sign | 0x7c00U);
        if (magnitude < 0x33000001U)
            return static_cast<uint16_t>(sign);

        if (magnitude < 0x38800000U) {
            const uint32_t exponent = magnitude >> 23;
            const uint32_t mantissa = (magnitude & 0x007fffffU) | 0x00800000U;
            const uint32_t shift = 113U - exponent;
            const uint32_t rounded = mantissa + ((1U << (shift + 12U)) - 1U) +
                                     ((mantissa >> (shift + 13U)) & 1U);
            return static_cast<uint16_t>(sign | (rounded >> (shift + 13U)));
        }

        magnitude += 0x00000fffU + ((magnitude >> 13) & 1U);
        return static_cast<uint16_t>(sign | ((magnitude - 0x38000000U) >> 13));
    }

    static float HalfToFloat(uint16_t value) {
        const uint32_t sign = static_cast<uint32_t>(value & 0x8000U) << 16;
        uint32_t exponent = (value >> 10) & 0x1fU;
        uint32_t mantissa = value & 0x03ffU;
        CFloatBits result;

        if (exponent == 0) {
            if (mantissa == 0) {
                result.bits = sign;
                return result.value;
            }
            exponent = 113U;
            while ((mantissa & 0x0400U) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x03ffU;
            result.bits = sign | (exponent << 23) | (mantissa << 13);
        } else if (exponent == 31) {
            result.bits = sign | 0x7f800000U | (mantissa << 13);
        } else {
            result.bits = sign | ((exponent + 112U) << 23) | (mantissa << 13);
        }
        return result.value;
    }

private:
    static int8_t Quantize(_REAL value) {
        /* Acquisition can briefly produce 0/0 while a channel estimate is
         * empty.  A float-to-int conversion of NaN/Inf is undefined; map NaN
         * to the neutral constellation point and clamp before converting. */
        if (!(value == value))
            return 0;
        if (value >= (_REAL)(126.5 / 32.0))
            return 127;
        if (value <= (_REAL)(-127.5 / 32.0))
            return -128;
        int scaled = (int)(value * (_REAL)32.0 +
                           (value >= (_REAL)0.0 ? (_REAL)0.5 : (_REAL)-0.5));
        return (int8_t)scaled;
    }
    void Set(const _COMPLEX& value) {
        iReal = Quantize(value.real());
        iImag = Quantize(value.imag());
    }

    int8_t iReal;
    int8_t iImag;
};

/* Pilot symbols are bounded by the DRM tables (including boosted pilots).
 * Signed Q5 retains roughly 1% Cartesian precision while halving the large,
 * mostly read-only pilot matrix again relative to binary16 coordinates. */
class CCompactPilot
{
public:
    CCompactPilot() : iReal(0), iImag(0) {}
    CCompactPilot(const _COMPLEX& value) { Set(value); }

    CCompactPilot& operator=(const _COMPLEX& value) {
        Set(value);
        return *this;
    }
    operator _COMPLEX() const { return _COMPLEX(real(), imag()); }
    friend _COMPLEX operator/(const _COMPLEX& left,
                              const CCompactPilot& right) {
        return left / static_cast<_COMPLEX>(right);
    }
    friend _COMPLEX operator*(const _COMPLEX& left,
                              const CCompactPilot& right) {
        return left * static_cast<_COMPLEX>(right);
    }
    _REAL real() const { return (_REAL)iReal / (_REAL)32.0; }
    _REAL imag() const { return (_REAL)iImag / (_REAL)32.0; }

private:
    static int8_t Quantize(_REAL value) {
        if (!(value == value))
            return 0;
        if (value >= (_REAL)(126.5 / 32.0))
            return 127;
        if (value <= (_REAL)(-127.5 / 32.0))
            return -128;
        int scaled = (int)(value * (_REAL)32.0 +
                           (value >= (_REAL)0.0 ? (_REAL)0.5 : (_REAL)-0.5));
        return (int8_t)scaled;
    }
    void Set(const _COMPLEX& value) {
        iReal = Quantize(value.real());
        iImag = Quantize(value.imag());
    }

    int8_t iReal;
    int8_t iImag;
};

class CCompactFloat
{
public:
    CCompactFloat() : iValue(0) {}
    CCompactFloat(_REAL value) :
        iValue(CCompactComplex::FloatToHalf(value)) {}
    CCompactFloat& operator=(_REAL value) {
        iValue = CCompactComplex::FloatToHalf(value);
        return *this;
    }
    CCompactFloat& operator*=(_REAL value) {
        return *this = static_cast<_REAL>(*this) * value;
    }
    CCompactFloat& operator/=(_REAL value) {
        return *this = static_cast<_REAL>(*this) / value;
    }
    operator _REAL() const { return CCompactComplex::HalfToFloat(iValue); }

private:
    uint16_t iValue;
};

/* Channel reliability is positive and is used only as a relative branch-
 * metric weight. An unsigned E5M3 value preserves binary16's dynamic range
 * while spending one byte per delayed cell instead of two. */
class CCompactChannel
{
public:
    CCompactChannel() : iValue(0) {}
    CCompactChannel(_REAL value) { Set(value); }
    inline __attribute__((always_inline)) CCompactChannel& operator=(_REAL value) {
        Set(value);
        return *this;
    }
    CCompactChannel& operator*=(_REAL value) {
        return *this = static_cast<_REAL>(*this) * value;
    }
    CCompactChannel& operator/=(_REAL value) {
        return *this = static_cast<_REAL>(*this) / value;
    }
    /* The stored value is an unsigned E5M3 number obtained by dropping the
     * low seven mantissa bits of binary16.  Expanding it through the generic
     * half converter was surprisingly expensive in the MLC metric loop: the
     * size-oriented V5F build emitted an out-of-line call for every use, and
     * each constellation cell uses the same reliability several times.
     *
     * Valid stored values stop at 0xf7, so normal values need only an IEEE-754
     * exponent rebias and mantissa shift.  Codes 1..7 are binary16
     * subnormals and equal code * 2^-17 exactly.  This is bit-identical to
     * HalfToFloat(iValue << 7), but has no lookup-table bandwidth and is small
     * enough to stay in the caller. */
    static inline _REAL DecodeRaw(uint8_t value) {
        const uint32_t exponent = value >> 3;
        if (exponent == 0)
            return (_REAL)value * (_REAL)0x1p-17f;
        CCompactComplex::CFloatBits result;
        result.bits = ((exponent + 112U) << 23) |
                      ((uint32_t)(value & 7U) << 20);
        return result.value;
    }
    /* Encode directly to E5M3.  Keeping this out of line gives the large MLC
     * switch one shared conversion body; inlining Set() around it removes the
     * old Set -> FloatToHalf nested-call sequence from every metric store. */
    static __attribute__((noinline)) uint8_t EncodeRaw(_REAL value) {
        if (!(value > (_REAL)0.0))
            return 0;

        CCompactComplex::CFloatBits source;
        source.value = value;
        uint32_t magnitude = source.bits & 0x7fffffffU;
        uint16_t half;
        if (magnitude >= 0x7f800000U) {
            const uint16_t payload =
                (magnitude & 0x007fffffU) ? 0x0200U : 0U;
            half = (uint16_t)(0x7c00U | payload);
        } else if (magnitude > 0x477fefffU) {
            half = 0x7c00U;
        } else if (magnitude < 0x33000001U) {
            half = 0;
        } else if (magnitude < 0x38800000U) {
            const uint32_t exponent = magnitude >> 23;
            const uint32_t mantissa =
                (magnitude & 0x007fffffU) | 0x00800000U;
            const uint32_t shift = 113U - exponent;
            const uint32_t rounded =
                mantissa + ((1U << (shift + 12U)) - 1U) +
                ((mantissa >> (shift + 13U)) & 1U);
            half = (uint16_t)(rounded >> (shift + 13U));
        } else {
            magnitude += 0x00000fffU + ((magnitude >> 13) & 1U);
            half = (uint16_t)((magnitude - 0x38000000U) >> 13);
        }

        uint16_t compact = (uint16_t)((half + 0x0040U) >> 7);
        if (compact > 0x00f7U)
            compact = 0x00f7U;
        return (uint8_t)compact;
    }
    operator _REAL() const {
        return DecodeRaw(iValue);
    }

private:
    inline __attribute__((always_inline)) void Set(_REAL value) {
        iValue = EncodeRaw(value);
    }

    uint8_t iValue;
};

class CDistance
{
public:
    /* ML branch distances are non-negative. E5M3 is sufficient because the
       Viterbi front end normalizes the complete block before quantizing it. */
    CCompactChannel rTow0;
    CCompactChannel rTow1;
};
#endif

class CEquSig
{
public:
    CEquSig() : cSig(_COMPLEX((_REAL) 0.0, (_REAL) 0.0)), rChan((_REAL) 0.0) {}
    CEquSig(const _COMPLEX cNS, const _REAL rNC) : cSig(cNS), rChan(rNC) {}

#ifdef DREAM_CH32_COMPACT_EQUSIG
    CCompactComplex cSig; /* Binary16 real and imaginary constellation */
#else
    _COMPLEX	cSig; /* Actual signal */
#endif
#ifdef DREAM_CH32_COMPACT_EQUSIG
    CCompactChannel rChan; /* Unsigned E5M3 channel metric */
#else
    _REAL		rChan; /* Channel power at this cell */
#endif
};

#ifdef DREAM_CH32_COMPACT_EQUSIG
static_assert(sizeof(CEquSig) == 3,
              "compact CEquSig must be Q5 I/Q plus E5M3 reliability");
static_assert(sizeof(CDistance) == 2,
              "compact branch metric must be two unsigned float8 values");
static_assert(sizeof(CCompactPilot) == 2, "compact pilot must be two Q5 bytes");
typedef uint8_t CCellMap;
typedef CCompactPilot CPilotCell;
#else
typedef int CCellMap;
typedef _COMPLEX CPilotCell;
#endif


#ifdef QT_CORE_LIB
# include <QMutex>
# include <QWaitCondition>

/* Mutex object to access data safely from different threads */

class CMutex
{
public:
    void Lock() {
        Mutex.lock();
    }
    void Unlock() {
        Mutex.unlock();
    }
protected:
    QMutex Mutex;
friend class CWaitCondition;
};

class CWaitCondition
{
public:
    void WakeOne() {
        WaitCond.wakeOne();
    }
    bool Wait(CMutex* mutex, unsigned long time) {
        return WaitCond.wait(&mutex->Mutex, time);
    }
protected:
    QWaitCondition WaitCond;
};

#else
/* No GUI and no threads, we do not need mutex in this case */

class CMutex
{
public:
    void Lock() {}
    void Unlock() {}
};

class CWaitCondition
{
public:
    void WakeOne() {}
    bool Wait(CMutex*, unsigned long) {return true;}
};

#endif

class CGenErr
{
public:
    CGenErr(std::string strNE) : strError(strNE) {}
    std::string strError;
};


// FIXME something nicer than using "MAX_NUM_TAPS_DRM_CHAN"
/* For simulation, data from channel simulation */
#define MAX_NUM_TAPS_DRM_CHAN			4
template<class T> class CChanSimData
{
public:
    T					tIn; /* Channel input data */
    T					tOut; /* Output of the channel (with noise) */
    T					tRef; /* Channel reference signal (without noise) */
    _COMPLEX			veccTap[MAX_NUM_TAPS_DRM_CHAN]; /* Tap gains */
    _COMPLEX			veccTapBackw[MAX_NUM_TAPS_DRM_CHAN];
};
typedef CChanSimData<_REAL>		CChanSimDataMod; /* OFDM modulated signals */
typedef CChanSimData<_COMPLEX>	CChanSimDataDemod; /* Demodulated signals */

/* Global functions ***********************************************************/
/* Converting _REAL to _SAMPLE */
inline _SAMPLE Real2Sample(const _REAL rInput)
{
    /* Lower bound */
    if (rInput < -_MAXSHORT)
        return -_MAXSHORT;

    /* Upper bound */
    if (rInput > _MAXSHORT)
        return _MAXSHORT;

    return (_SAMPLE) rInput;
}


#endif // !defined(DEF_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
