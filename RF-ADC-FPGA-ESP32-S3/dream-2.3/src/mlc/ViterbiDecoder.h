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

#if !defined(VITERBI_DECODER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
#define VITERBI_DECODER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "../tables/TableMLC.h"
#include "ConvEncoder.h"
#include "ChannelCode.h"


/* Definitions ****************************************************************/
/* The MCU implementation is fixed-point (and disabled if MAP decoding is
   selected). P4 uses its PIE assembly kernel; other MCUs use the same u16
   metric format with a portable saturating C trellis update. */
#ifdef DREAM_FIXED_FEC
# define DREAM_VITERBI_SIMD
# ifdef DREAM_FIXED_FEC_P4
#  define USE_P4_PIE
# else
#  define USE_FIXED_C
# endif
#endif

/* Path-metric precision and traceback representation are independent.  MCU
   builds keep the information-minimal packed traceback even when an FPU is
   used for the path metrics. */
#if defined(DREAM_FIXED_FEC) || defined(DREAM_CH32H417)
# define DREAM_PACKED_VITERBI_DECISIONS
#endif

/* Use MMX or SSE2 */
#define USE_MMX
#undef USE_MMX


/* No MAP implementation for SIMD! */
#ifdef USE_MAX_LOG_MAP
# undef DREAM_VITERBI_SIMD
# undef USE_P4_PIE
# undef USE_FIXED_C
#endif

#ifdef DREAM_VITERBI_SIMD
# if !defined(USE_MMX) && !defined(USE_P4_PIE) && !defined(USE_FIXED_C)
#  define USE_SSE2
# endif
#endif

/* Data type for Viterbi metric */
#ifdef DREAM_VITERBI_SIMD
# if defined(USE_P4_PIE) || defined(USE_FIXED_C)
#  define _VITMETRTYPE				unsigned short
# else
#  define _VITMETRTYPE				unsigned char
# endif
# define _DECISIONTYPE				unsigned char
#else
# define _VITMETRTYPE				float
# define _DECISIONTYPE				_BINARY
#endif

/* We initialize each new block of data all branches-metrics with the following
   value exept of the zero-state. This can be done since we actually KNOW that
   the zero state MUST be the transmitted one. The initialization vaule should
   be fairly high. But we have to be careful choosing this parameter. We
   should not take the largest value possible of the data type of the metric
   variable since in the Viterbi-routine we add something to this value and
   in that case we would force an overrun! */
#ifdef DREAM_VITERBI_SIMD
# if defined(USE_P4_PIE) || defined(USE_FIXED_C)
#  define MC_METRIC_INIT_VALUE		((_VITMETRTYPE) 48000)
# else
#  define MC_METRIC_INIT_VALUE		((_VITMETRTYPE) 60)
# endif
#else
# define MC_METRIC_INIT_VALUE		((_VITMETRTYPE) 1e10)
#endif


/* In case of MAP decoder, all metrics must be stored for the entire input
   std::vector since we need them for the forward and backward direction */
#ifdef USE_MAX_LOG_MAP
# define METRICSET(a)		matrMetricSet[a]
#else
# define METRICSET(a)		vecrMetricSet
#endif


/* Classes ********************************************************************/
class CViterbiDecoder : public CChannelCode
{
public:
    CViterbiDecoder();
    virtual ~CViterbiDecoder() {}

    _REAL	Decode(CVector<CDistance>& vecNewDistance,
                 CVector<_DECISION>& vecOutputBits
#ifdef DREAM_CH32H417
                 , bool* decisionsChanged = nullptr
#endif
                 );
    void	Init(ECodScheme eNewCodingScheme,
              EChanType eNewChannelType, int iN1, int iN2,
              int iNewNumOutBitsPartA, int iNewNumOutBitsPartB,
              int iPunctPatPartA, int iPunctPatPartB, int iLevel);
#ifdef DREAM_CH32H417
    /* De/interleaving and traceback execute serially. Borrow the traceback
       bank before/after Decode rather than retaining permutation tables. */
    static void* BorrowScratch(size_t bytes);
    void ReleaseStorage() {
		veciTablePuncPat.Free();
#ifndef DREAM_PACKED_VITERBI_DECISIONS
		matdecDecisions.Init(0, 0);
#endif
		iNumOutBits = iNumOutBitsWithMemory = 0;
	}
#endif

protected:
    /* Two trellis data std::vectors are needed for current and old state */
#ifdef DREAM_CH32H417
    /* Decode() calls are serialized by the receiver graph. One aligned
       workspace replaces eighteen identical per-instance scratch blocks. */
    alignas(16) static _VITMETRTYPE vecTrelMetric1[MC_NUM_STATES];
    alignas(16) static _VITMETRTYPE vecTrelMetric2[MC_NUM_STATES];
#else
    alignas(16) _VITMETRTYPE		vecTrelMetric1[MC_NUM_STATES];
    alignas(16) _VITMETRTYPE		vecTrelMetric2[MC_NUM_STATES];
#endif

#ifdef USE_MAX_LOG_MAP
    CMatrix<_REAL>			matrAlpha;
    CMatrix<_REAL>			matrMetricSet;
#else
#ifdef DREAM_CH32H417
    static _REAL vecrMetricSet[MC_NUM_OUTPUT_COMBINATIONS];
#else
    _REAL					vecrMetricSet[MC_NUM_OUTPUT_COMBINATIONS];
#endif
#endif

    CVector<CPuncturePattern>	veciTablePuncPat;

    int						iNumOutBits;
    int						iNumOutBitsWithMemory;

#ifdef DREAM_PACKED_VITERBI_DECISIONS
    /* One bit per state in two RV32-native words. */
# ifdef DREAM_CH32H417
    /* Default MW storage covers A / 10 kHz. The opt-in 18 kHz profile keeps
       that shared bank and puts its additional rows in reclaimed audio ITCM.
       Calls are serialized across FAC, SDC and all MSC levels. */
#ifndef DREAM_CH32_VITERBI_DECISION_ROWS
#define DREAM_CH32_VITERBI_DECISION_ROWS 4608
#endif
    static constexpr int kDecisionRows = DREAM_CH32_VITERBI_DECISION_ROWS;
#ifndef DREAM_CH32_VITERBI_SHARED_ROWS
#define DREAM_CH32_VITERBI_SHARED_ROWS DREAM_CH32_VITERBI_DECISION_ROWS
#endif
    static constexpr int kSharedRows = DREAM_CH32_VITERBI_SHARED_ROWS;
    static_assert(kSharedRows <= kDecisionRows, "invalid traceback bank sizes");
    static uint32_t vecdecDecisionWords[2 * kSharedRows];
#if DREAM_CH32_VITERBI_SHARED_ROWS < DREAM_CH32_VITERBI_DECISION_ROWS
    static uint32_t decisionSpill[2 * (kDecisionRows - kSharedRows)];
#endif
    static uint32_t* DecisionRow(int row) {
#if DREAM_CH32_VITERBI_SHARED_ROWS < DREAM_CH32_VITERBI_DECISION_ROWS
        if (row >= kSharedRows) return &decisionSpill[2 * (row - kSharedRows)];
#endif
        return &vecdecDecisionWords[2 * row];
    }
# else
    CVector<uint32_t>		vecdecDecisionWords;
# endif
#else
    CMatrix<_DECISIONTYPE>	matdecDecisions;
#endif

#ifdef DREAM_VITERBI_SIMD
    /* Fields for storing the reodered metrics for MMX trellis */
#ifdef DREAM_CH32H417
    alignas(16) static _VITMETRTYPE chMet1[MC_NUM_STATES / 2];
    alignas(16) static _VITMETRTYPE chMet2[MC_NUM_STATES / 2];
#else
    alignas(16) _VITMETRTYPE chMet1[MC_NUM_STATES / 2];
    alignas(16) _VITMETRTYPE chMet2[MC_NUM_STATES / 2];
#endif

#if defined(USE_P4_PIE) || defined(USE_FIXED_C)
#ifdef DREAM_VITERBI_TEST
public:
#endif
    void TrellisUpdateFixed(uint32_t* pCurDecWords,
                            _VITMETRTYPE* pCurTrelMetric,
                            const _VITMETRTYPE* pOldTrelMetric,
                            const _VITMETRTYPE* pchMet1,
                            const _VITMETRTYPE* pchMet2, bool normalize);
#else
#ifdef USE_MMX
    void TrellisUpdateMMX(
#endif
#ifdef USE_SSE2
        void TrellisUpdateSSE2(
#endif
            const _DECISIONTYPE* pCurDec,
            const _VITMETRTYPE* pCurTrelMetric, const _VITMETRTYPE* pOldTrelMetric,
            const _VITMETRTYPE* pchMet1, const _VITMETRTYPE* pchMet2);
#endif
#endif
    };


#endif // !defined(VITERBI_DECODER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
