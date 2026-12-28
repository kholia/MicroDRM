/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer, Alexander Kurpiers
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

#include "ViterbiDecoder.h"
#ifdef DREAM_CH32H417
#define DREAM_DECISION_ROW(row) DecisionRow(row)
#else
#define DREAM_DECISION_ROW(row) (&vecdecDecisionWords[2 * (row)])
#endif
#ifdef DREAM_CH32_NATIVE_PROFILE
#include <cstdio>
#include <cstdlib>
#endif

#ifdef DREAM_CH32_FEC_TRACE
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifndef DREAM_CH32_NATIVE_PROFILE
extern "C" bool dream_ch32_fixture_fec_trace_enabled();
extern "C" void dream_ch32_fixture_fec_trace(const char *);
#endif
static uint32_t fecTraceIndex;
static uint32_t fecTraceWord(uint32_t hash, uint32_t word)
{
    for (unsigned byte = 0; byte < 4; ++byte) {
        hash = (hash ^ (word & 255U)) * UINT32_C(16777619);
        word >>= 8;
    }
    return hash;
}
#endif

#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
extern "C" {
uint64_t dream_ch32_viterbi_phase_cycles[7];
uint32_t dream_ch32_viterbi_butterfly_calls;
}
static inline uint32_t dream_ch32_viterbi_cycle()
{
    uint32_t cycle;
    __asm__ volatile("csrr %0, cycle" : "=r"(cycle));
    return cycle;
}
#endif

#ifdef DREAM_CH32H417
alignas(16) _VITMETRTYPE CViterbiDecoder::vecTrelMetric1[MC_NUM_STATES];
alignas(16) _VITMETRTYPE CViterbiDecoder::vecTrelMetric2[MC_NUM_STATES];
# ifndef USE_MAX_LOG_MAP
_REAL CViterbiDecoder::vecrMetricSet[MC_NUM_OUTPUT_COMBINATIONS];
# endif
# ifdef DREAM_VITERBI_SIMD
alignas(16) _VITMETRTYPE CViterbiDecoder::chMet1[MC_NUM_STATES / 2];
alignas(16) _VITMETRTYPE CViterbiDecoder::chMet2[MC_NUM_STATES / 2];
# endif
# ifdef DREAM_PACKED_VITERBI_DECISIONS
#  ifndef __APPLE__
__attribute__((section(".viterbi_workspace"), aligned(32)))
#  else
alignas(32)
#  endif
uint32_t CViterbiDecoder::vecdecDecisionWords[2 * kSharedRows];
#if DREAM_CH32_VITERBI_SHARED_ROWS < DREAM_CH32_VITERBI_DECISION_ROWS
alignas(32) uint32_t CViterbiDecoder::decisionSpill[2 * (kDecisionRows - kSharedRows)];
#endif
void* CViterbiDecoder::BorrowScratch(size_t bytes) {
    return bytes <= sizeof(vecdecDecisionWords) ? vecdecDecisionWords : nullptr;
}
# endif
#endif

#if defined(USE_P4_PIE)
# include "esp_log.h"
extern "C" void dream_viterbi_p4_update_u16(const unsigned short* old_metric,
                                              const unsigned short* branch0,
                                              const unsigned short* branch1,
                                              unsigned short* new_metric,
                                              unsigned char* decisions);

namespace {
bool p4PieQualified = false;
bool p4PieQualificationDone = false;

bool QualifyP4PieUpdate()
{
    alignas(16) unsigned short oldMetric[MC_NUM_STATES];
    alignas(16) unsigned short branch0[MC_NUM_STATES / 2];
    alignas(16) unsigned short branch1[MC_NUM_STATES / 2];
    alignas(16) unsigned short newMetric[MC_NUM_STATES] = {};
    alignas(16) unsigned char decisions[MC_NUM_STATES] = {};
    for (int i = 0; i < MC_NUM_STATES; ++i)
        oldMetric[i] = static_cast<unsigned short>(37 + i * 911);
    for (int i = 0; i < MC_NUM_STATES / 2; ++i)
    {
        branch0[i] = static_cast<unsigned short>(3 + i * 37);
        branch1[i] = static_cast<unsigned short>(4091 - i * 41);
    }
    dream_viterbi_p4_update_u16(oldMetric, branch0, branch1, newMetric,
                                decisions);
    const auto satAdd = [](unsigned short left, unsigned short right) {
        const unsigned int sum = left + right;
        return static_cast<unsigned short>(sum > 65535 ? 65535 : sum);
    };
    for (int i = 0; i < MC_NUM_STATES / 2; ++i)
    {
        const unsigned short first0 = satAdd(oldMetric[i], branch0[i]);
        const unsigned short first1 =
            satAdd(oldMetric[i + MC_NUM_STATES / 2], branch1[i]);
        const unsigned short second0 = satAdd(oldMetric[i], branch1[i]);
        const unsigned short second1 =
            satAdd(oldMetric[i + MC_NUM_STATES / 2], branch0[i]);
        if (newMetric[2 * i] != (first0 < first1 ? first0 : first1) ||
            decisions[2 * i] != (first0 < first1 ? 0 : 255) ||
            newMetric[2 * i + 1] !=
                (second0 < second1 ? second0 : second1) ||
            decisions[2 * i + 1] != (second0 < second1 ? 0 : 255))
            return false;
    }
    return true;
}
}
#endif


/* Implementation *************************************************************/
_REAL CViterbiDecoder::Decode(CVector<CDistance>& vecNewDistance,
                              CVector<_DECISION>& vecOutputBits
#ifdef DREAM_CH32H417
                              , bool* decisionsChanged
#endif
                              )
{
#ifdef DREAM_CH32H417
    if (iNumOutBitsWithMemory == 0) {
        for (int bit = 0; bit < vecOutputBits.Size(); ++bit)
            vecOutputBits[bit] = 0;
        if (decisionsChanged)
            *decisionsChanged = true;
        return 0;
    }
#endif

#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t phase_start = dream_ch32_viterbi_cycle();
#endif
    int				i;
    int				iDistCnt;
    int				iCurDecState;
    _VITMETRTYPE*	pCurTrelMetric;
    _VITMETRTYPE*	pOldTrelMetric;

#ifdef DREAM_VITERBI_SIMD
    /* -------------------------------------------------------------------------
       Since the metric is 8-bit fixed-point type, we need to scale the input
       metrics to avoid overflows */
    /* Diagnostic-only fingerprints bracket float scaling, integer branch
       quantization, and traceback; normal live builds compile none of this. */
#ifdef DREAM_CH32_FEC_TRACE
#ifdef DREAM_CH32_NATIVE_PROFILE
    const bool traceFec = std::getenv("IQ_FEC_TRACE") != nullptr;
#else
    const bool traceFec = dream_ch32_fixture_fec_trace_enabled();
#endif
    const uint32_t traceIndex = fecTraceIndex++;
    uint32_t inputHash = UINT32_C(2166136261);
    uint32_t branchHash = UINT32_C(2166136261);
    if (traceFec) {
        for (int row = 0; row < iNumOutBitsWithMemory; ++row) {
            uint32_t word;
            std::memcpy(&word, &vecNewDistance[row].rTow0, sizeof(word));
            inputHash = fecTraceWord(inputHash, word);
            std::memcpy(&word, &vecNewDistance[row].rTow1, sizeof(word));
            inputHash = fecTraceWord(inputHash, word);
        }
    }
#endif
    /* Calculate average value of input metrics */
    _REAL rAverage = (_REAL) 0.0;
    for (i = 0; i < iNumOutBitsWithMemory; i++)
    {
        rAverage += vecNewDistance[i].rTow0;
        rAverage += vecNewDistance[i].rTow1;
    }
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t phase_average = dream_ch32_viterbi_cycle();
#endif

    /* Scale input metrics */
    const _REAL rAmp = rAverage / (2 * iNumOutBitsWithMemory) / 10;
    for (i = 0; i < iNumOutBitsWithMemory; i++)
    {
        vecNewDistance[i].rTow0 /= rAmp;
        vecNewDistance[i].rTow1 /= rAmp;
    }
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t phase_scale = dream_ch32_viterbi_cycle();
#endif
#ifdef DREAM_FIXED_FEC
    const auto quantizeMetric = [](_REAL value) -> _VITMETRTYPE {
        if (value <= (_REAL) 0.0)
            return 0;
        if (value >= (_REAL) 1023.0)
            return 1023;
        return static_cast<_VITMETRTYPE>(value);
    };
# define DREAM_QUANTIZE_METRIC(value) quantizeMetric(value)
#else
# define DREAM_QUANTIZE_METRIC(value) ((_VITMETRTYPE) (value))
#endif
#endif

    /* Init pointers for old and new trellis state */
    pCurTrelMetric = vecTrelMetric1;
    pOldTrelMetric = vecTrelMetric2;

    /* Reset all metrics in the trellis. We initialize all states exept of
       the zero state with a high metric, because we KNOW that the state "0"
       is the transmitted state */
    pOldTrelMetric[0] = (_VITMETRTYPE) 0;
    for (i = 1; i < MC_NUM_STATES; i++)
        pOldTrelMetric[i] = MC_METRIC_INIT_VALUE;

    /* Reset counter for puncturing and distance (from metric) */
    iDistCnt = 0;


    /* Main loop over all bits ---------------------------------------------- */
    for (i = 0; i < iNumOutBitsWithMemory; i++)
    {
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
        const uint32_t bit_start = dream_ch32_viterbi_cycle();
#endif
        const CPuncturePattern puncturePattern =
            PuncturePatternAt(veciTablePuncPat, i);
        /* Calculate all possible metrics ----------------------------------- */
        /* There are only a small set of possible puncturing patterns used for
           DRM: 0001, 0101, 0011, 0111, 1111. These need different numbers of
           input bits (increment of "iDistCnt" is dependent on pattern!). To
           optimize the calculation of the metrics, a "subset" of bits are first
           calculated which are used to get the final result. In this case,
           redundancy can be avoided.
           Note, that not all possible bit-combinations are used in the coder,
           only a subset of numbers: 0, 2, 4, 6, 9, 11, 13, 15 (compare numbers
           in the BUTTERFLY() calls) */

        /* Get first position in input vector (is needed for all cases) */
        const int iPos0 = iDistCnt;
        iDistCnt++;

        if (puncturePattern == PP_TYPE_0001)
        {
            /* Pattern 0001 */
            METRICSET(i)[ 0] = vecNewDistance[iPos0].rTow0;
            METRICSET(i)[ 2] = vecNewDistance[iPos0].rTow0;
            METRICSET(i)[ 4] = vecNewDistance[iPos0].rTow0;
            METRICSET(i)[ 6] = vecNewDistance[iPos0].rTow0;
            METRICSET(i)[ 9] = vecNewDistance[iPos0].rTow1;
            METRICSET(i)[11] = vecNewDistance[iPos0].rTow1;
            METRICSET(i)[13] = vecNewDistance[iPos0].rTow1;
            METRICSET(i)[15] = vecNewDistance[iPos0].rTow1;
        }
        else
        {
            /* The following patterns need one more bit */
            const int iPos1 = iDistCnt;
            iDistCnt++;

            /* Calculate "subsets" of bit-combinations. "rIRxx00" means that
               the fist two bits are used, others are x-ed. "IR" stands for
               "intermediate result" */
            const _REAL rIRxx00 =
                vecNewDistance[iPos1].rTow0 + vecNewDistance[iPos0].rTow0;
            const _REAL rIRxx10 =
                vecNewDistance[iPos1].rTow1 + vecNewDistance[iPos0].rTow0;
            const _REAL rIRxx01 =
                vecNewDistance[iPos1].rTow0 + vecNewDistance[iPos0].rTow1;
            const _REAL rIRxx11 =
                vecNewDistance[iPos1].rTow1 + vecNewDistance[iPos0].rTow1;

            if (puncturePattern == PP_TYPE_0101)
            {
                /* Pattern 0101 */
                METRICSET(i)[ 0] = rIRxx00;
                METRICSET(i)[ 2] = rIRxx00;
                METRICSET(i)[ 4] = rIRxx10;
                METRICSET(i)[ 6] = rIRxx10;
                METRICSET(i)[ 9] = rIRxx01;
                METRICSET(i)[11] = rIRxx01;
                METRICSET(i)[13] = rIRxx11;
                METRICSET(i)[15] = rIRxx11;
            }
            else if (puncturePattern == PP_TYPE_0011)
            {
                /* Pattern 0011 */
                METRICSET(i)[ 0] = rIRxx00;
                METRICSET(i)[ 2] = rIRxx10;
                METRICSET(i)[ 4] = rIRxx00;
                METRICSET(i)[ 6] = rIRxx10;
                METRICSET(i)[ 9] = rIRxx01;
                METRICSET(i)[11] = rIRxx11;
                METRICSET(i)[13] = rIRxx01;
                METRICSET(i)[15] = rIRxx11;
            }
            else
            {
                /* The following patterns need one more bit */
                const int iPos2 = iDistCnt;
                iDistCnt++;

                if (puncturePattern == PP_TYPE_0111)
                {
                    /* Pattern 0111 */
                    METRICSET(i)[ 0] = vecNewDistance[iPos2].rTow0 + rIRxx00;
                    METRICSET(i)[ 2] = vecNewDistance[iPos2].rTow0 + rIRxx10;
                    METRICSET(i)[ 4] = vecNewDistance[iPos2].rTow1 + rIRxx00;
                    METRICSET(i)[ 6] = vecNewDistance[iPos2].rTow1 + rIRxx10;
                    METRICSET(i)[ 9] = vecNewDistance[iPos2].rTow0 + rIRxx01;
                    METRICSET(i)[11] = vecNewDistance[iPos2].rTow0 + rIRxx11;
                    METRICSET(i)[13] = vecNewDistance[iPos2].rTow1 + rIRxx01;
                    METRICSET(i)[15] = vecNewDistance[iPos2].rTow1 + rIRxx11;
                }
                else
                {
                    /* Pattern 1111 */
                    /* This pattern needs all four bits */
                    const int iPos3 = iDistCnt;
                    iDistCnt++;

                    /* Calculate "subsets" of bit-combinations. "rIRxx00" means
                       that the last two bits are used, others are x-ed.
                       "IR" stands for "intermediate result" */
                    const _REAL rIR00xx = vecNewDistance[iPos3].rTow0 +
                                          vecNewDistance[iPos2].rTow0;
                    const _REAL rIR10xx = vecNewDistance[iPos3].rTow1 +
                                          vecNewDistance[iPos2].rTow0;
                    const _REAL rIR01xx = vecNewDistance[iPos3].rTow0 +
                                          vecNewDistance[iPos2].rTow1;
                    const _REAL rIR11xx = vecNewDistance[iPos3].rTow1 +
                                          vecNewDistance[iPos2].rTow1;

                    METRICSET(i)[ 0] = rIR00xx + rIRxx00; /* 0 */
                    METRICSET(i)[ 2] = rIR00xx + rIRxx10; /* 2 */
                    METRICSET(i)[ 4] = rIR01xx + rIRxx00; /* 4 */
                    METRICSET(i)[ 6] = rIR01xx + rIRxx10; /* 6 */
                    METRICSET(i)[ 9] = rIR10xx + rIRxx01; /* 9 */
                    METRICSET(i)[11] = rIR10xx + rIRxx11; /* 11 */
                    METRICSET(i)[13] = rIR11xx + rIRxx01; /* 13 */
                    METRICSET(i)[15] = rIR11xx + rIRxx11; /* 15 */
                }
            }
        }

#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
        const uint32_t bit_metrics_ready = dream_ch32_viterbi_cycle();
#endif

#if defined(DREAM_FIXED_FEC) && defined(DREAM_VITERBI_SIMD)
        /* Only eight branch metrics occur in the 32 unrolled butterflies.
           Quantize each once, before writing chMet1/chMet2: repeated loads
           and float-to-integer conversions are expensive on the V5F. */
        _VITMETRTYPE quantizedMetrics[MC_NUM_OUTPUT_COMBINATIONS];
        quantizedMetrics[0] = DREAM_QUANTIZE_METRIC(METRICSET(i)[0]);
        quantizedMetrics[2] = DREAM_QUANTIZE_METRIC(METRICSET(i)[2]);
        quantizedMetrics[4] = DREAM_QUANTIZE_METRIC(METRICSET(i)[4]);
        quantizedMetrics[6] = DREAM_QUANTIZE_METRIC(METRICSET(i)[6]);
        quantizedMetrics[9] = DREAM_QUANTIZE_METRIC(METRICSET(i)[9]);
        quantizedMetrics[11] = DREAM_QUANTIZE_METRIC(METRICSET(i)[11]);
        quantizedMetrics[13] = DREAM_QUANTIZE_METRIC(METRICSET(i)[13]);
        quantizedMetrics[15] = DREAM_QUANTIZE_METRIC(METRICSET(i)[15]);
#ifdef DREAM_CH32_FEC_TRACE
        if (traceFec) {
            const unsigned used[] = {0, 2, 4, 6, 9, 11, 13, 15};
            for (unsigned slot : used)
                branchHash = fecTraceWord(branchHash, quantizedMetrics[slot]);
        }
#endif
# define DREAM_BUTTERFLY_METRIC(index) quantizedMetrics[index]
#else
# define DREAM_BUTTERFLY_METRIC(index) DREAM_QUANTIZE_METRIC(METRICSET(i)[index])
#endif

        /* Update trellis --------------------------------------------------- */
#ifdef DREAM_VITERBI_SIMD
        /* Use the butterfly unroll for reordering the metrics for SIMD
           trellis */
#define BUTTERFLY(cur, next, prev0, prev1, met0, met1) \
		{ \
			/* At this point we convert from float to char! No overflow-check
        is done here */ \
        chMet1[prev0] = DREAM_BUTTERFLY_METRIC(met0); \
        chMet2[prev0] = DREAM_BUTTERFLY_METRIC(met1); \
    }
#else
        /* c++ version of trellis update */
#ifdef DREAM_PACKED_VITERBI_DECISIONS
        DREAM_DECISION_ROW(i)[0] = 0;
        DREAM_DECISION_ROW(i)[1] = 0;
# define DREAM_DECISION_ZERO(state) ((void) 0)
# define DREAM_DECISION_ONE(state) \
        (DREAM_DECISION_ROW(i)[(state) >> 5] |= \
         UINT32_C(1) << ((state) & 31))
#else
# define DREAM_DECISION_ZERO(state) (matdecDecisions[i][state] = 0)
# define DREAM_DECISION_ONE(state) (matdecDecisions[i][state] = 1)
#endif
#define BUTTERFLY(cur, next, prev0, prev1, met0, met1) \
		{ \
			/* First state in this set ------------------------------------ */ \
			/* Calculate metrics from the two previous states, use the old
        metric from the previous states plus the "transition-metric" */ \
        const _VITMETRTYPE rFiStAccMetricPrev0 = \
                pOldTrelMetric[prev0] + METRICSET(i)[met0]; \
        const _VITMETRTYPE  rFiStAccMetricPrev1 = \
                pOldTrelMetric[prev1] + METRICSET(i)[met1]; \
        \
        /* Take path with smallest metric */ \
        if (rFiStAccMetricPrev0 < rFiStAccMetricPrev1) \
            { \
              /* Save minimum metric for this state and store decision */ \
              pCurTrelMetric[cur] = rFiStAccMetricPrev0; \
              DREAM_DECISION_ZERO(cur); \
            } \
            else \
                { \
                    /* Save minimum metric for this state and store decision */ \
                    pCurTrelMetric[cur] = rFiStAccMetricPrev1; \
                    DREAM_DECISION_ONE(cur); \
                } \
                \
                /* Second state in this set ----------------------------------- */ \
                /* The only difference is that we swapped the matric sets */ \
                const _VITMETRTYPE rSecStAccMetricPrev0 = \
                        pOldTrelMetric[prev0] + METRICSET(i)[met1]; \
        const _VITMETRTYPE  rSecStAccMetricPrev1 = \
                pOldTrelMetric[prev1] + METRICSET(i)[met0]; \
        \
        /* Take path with smallest metric */ \
        if (rSecStAccMetricPrev0 < rSecStAccMetricPrev1) \
            { \
              /* Save minimum metric for this state and store decision */ \
              pCurTrelMetric[next] = rSecStAccMetricPrev0; \
              DREAM_DECISION_ZERO(next); \
            } \
            else \
                { \
                    /* Save minimum metric for this state and store decision */ \
                    pCurTrelMetric[next] = rSecStAccMetricPrev1; \
                    DREAM_DECISION_ONE(next); \
                } \
            }
#endif

    /* Unroll butterflys to avoid loop overhead. For c++ version, the
       actual calculation of the trellis update is done here, for MMX
       version, only the reordering of the new metrics is done here */
    BUTTERFLY( 0,  1,  0, 32,  0, 15)
    BUTTERFLY( 2,  3,  1, 33,  6,  9)
    BUTTERFLY( 4,  5,  2, 34, 11,  4)
    BUTTERFLY( 6,  7,  3, 35, 13,  2)
    BUTTERFLY( 8,  9,  4, 36, 11,  4)
    BUTTERFLY(10, 11,  5, 37, 13,  2)
    BUTTERFLY(12, 13,  6, 38,  0, 15)
    BUTTERFLY(14, 15,  7, 39,  6,  9)
    BUTTERFLY(16, 17,  8, 40,  4, 11)
    BUTTERFLY(18, 19,  9, 41,  2, 13)
    BUTTERFLY(20, 21, 10, 42, 15,  0)
    BUTTERFLY(22, 23, 11, 43,  9,  6)
    BUTTERFLY(24, 25, 12, 44, 15,  0)
    BUTTERFLY(26, 27, 13, 45,  9,  6)
    BUTTERFLY(28, 29, 14, 46,  4, 11)
    BUTTERFLY(30, 31, 15, 47,  2, 13)
    BUTTERFLY(32, 33, 16, 48,  9,  6)
    BUTTERFLY(34, 35, 17, 49, 15,  0)
    BUTTERFLY(36, 37, 18, 50,  2, 13)
    BUTTERFLY(38, 39, 19, 51,  4, 11)
    BUTTERFLY(40, 41, 20, 52,  2, 13)
    BUTTERFLY(42, 43, 21, 53,  4, 11)
    BUTTERFLY(44, 45, 22, 54,  9,  6)
    BUTTERFLY(46, 47, 23, 55, 15,  0)
    BUTTERFLY(48, 49, 24, 56, 13,  2)
    BUTTERFLY(50, 51, 25, 57, 11,  4)
    BUTTERFLY(52, 53, 26, 58,  6,  9)
    BUTTERFLY(54, 55, 27, 59,  0, 15)
    BUTTERFLY(56, 57, 28, 60,  6,  9)
    BUTTERFLY(58, 59, 29, 61,  0, 15)
    BUTTERFLY(60, 61, 30, 62, 13,  2)
    BUTTERFLY(62, 63, 31, 63, 11,  4)


#undef BUTTERFLY
#undef DREAM_BUTTERFLY_METRIC
#ifndef DREAM_VITERBI_SIMD
# undef DREAM_DECISION_ZERO
# undef DREAM_DECISION_ONE
#endif

#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t bit_quantized = dream_ch32_viterbi_cycle();
    dream_ch32_viterbi_phase_cycles[5] += bit_metrics_ready - bit_start;
    dream_ch32_viterbi_phase_cycles[6] += bit_quantized - bit_metrics_ready;
#endif
#ifdef DREAM_VITERBI_SIMD
    /* Do actual trellis update in separate file (assembler implementation) */
#ifdef DREAM_PACKED_VITERBI_DECISIONS
    TrellisUpdateFixed(DREAM_DECISION_ROW(i), pCurTrelMetric,
                       pOldTrelMetric, chMet1, chMet2, (i & 15) == 15);
#else
#ifdef USE_MMX
    TrellisUpdateMMX(
#endif
#ifdef USE_SSE2
        TrellisUpdateSSE2(
#endif
            &matdecDecisions[i][0], pCurTrelMetric, pOldTrelMetric,
            chMet1, chMet2);
#endif
#endif

#ifdef USE_MAX_LOG_MAP
        /* Store accumulated metrics for backward Viterbi */
        for (int j = 0; j < MC_NUM_STATES; j++)
        matrAlpha[i][j] = pOldTrelMetric[j];
#endif

        /* Swap trellis data pointers (old -> new, new -> old) */
        _VITMETRTYPE* pTMPTrelMetric = pCurTrelMetric;
        pCurTrelMetric = pOldTrelMetric;
        pOldTrelMetric = pTMPTrelMetric;
    }

#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t phase_trellis = dream_ch32_viterbi_cycle();
#endif


#ifdef USE_MAX_LOG_MAP
    /* MAX-LOG MAP implementation ------------------------------------------- */
    /* Reset all metrics in the trellis. We initialize all states exept of
       the zero state with a high metric, because we KNOW that the state "0"
       is the transmitted state */
    pOldTrelMetric[0] = (_VITMETRTYPE) 0;
for (i = 1; i < MC_NUM_STATES; i++)
    pOldTrelMetric[i] = MC_METRIC_INIT_VALUE;

/* Backward direction */
for (i = iNumOutBitsWithMemory - 1; i >= 0; i--)
{
    /* Variables storing the likelihood of 0 and 1 bit */
    _VITMETRTYPE rL0 = MC_METRIC_INIT_VALUE;
    _VITMETRTYPE rL1 = MC_METRIC_INIT_VALUE;


    /* Update trellis --------------------------------------------------- */
#define BUTTERFLY(cur, prev0, prev1, met0, met1) \
		{ \
			/* Calculate metrics from the two previous states, use the old
    metric from the previous states plus the "transition-metric" */
    \
    const _VITMETRTYPE rFiStAccMetricPrev0 = \
            pOldTrelMetric[prev0] + METRICSET(i)[met0];
    \
    const _VITMETRTYPE  rFiStAccMetricPrev1 = \
            pOldTrelMetric[prev1] + METRICSET(i)[met1];
    \
    \
    /* Take path with smallest metric */ \
    if (rFiStAccMetricPrev0 < rFiStAccMetricPrev1) \
        { \
          /* Save minimum metric for this state */ \
          pCurTrelMetric[cur] = rFiStAccMetricPrev0;
          \
          \
          /* Likelihood for 0 bit: max(alpha + beta) */ \
          const _VITMETRTYPE rL0tmp = \
                                      rFiStAccMetricPrev0 + matrAlpha[i][cur];
          \
          if (rL0tmp < rL0) \
          rL0 = rL0tmp;
          \
        } \
        else \
            {
                \
                /* Save minimum metric for this state */ \
                pCurTrelMetric[cur] = rFiStAccMetricPrev1;
                \
                \
                /* Likelihood for 1 bit: max(alpha + beta) */ \
                const _VITMETRTYPE rL1tmp = \
                                            rFiStAccMetricPrev1 + matrAlpha[i][cur];
                \
                if (rL1tmp < rL1) \
                    rL1 = rL1tmp;
                    \
                } \
            }

/* Unroll butterflys with backwards direction parameters */
BUTTERFLY( 0,  0,  1,  0, 15)
BUTTERFLY( 1,  2,  3,  6,  9)
BUTTERFLY( 2,  4,  5, 11,  4)
BUTTERFLY( 3,  6,  7, 13,  2)
BUTTERFLY( 4,  8,  9, 11,  4)
BUTTERFLY( 5, 10, 11, 13,  2)
BUTTERFLY( 6, 12, 13,  0, 15)
BUTTERFLY( 7, 14, 15,  6,  9)
BUTTERFLY( 8, 16, 17,  4, 11)
BUTTERFLY( 9, 18, 19,  2, 13)
BUTTERFLY(10, 20, 21, 15,  0)
BUTTERFLY(11, 22, 23,  9,  6)
BUTTERFLY(12, 24, 25, 15,  0)
BUTTERFLY(13, 26, 27,  9,  6)
BUTTERFLY(14, 28, 29,  4, 11)
BUTTERFLY(15, 30, 31,  2, 13)
BUTTERFLY(16, 32, 33,  9,  6)
BUTTERFLY(17, 34, 35, 15,  0)
BUTTERFLY(18, 36, 37,  2, 13)
BUTTERFLY(19, 38, 39,  4, 11)
BUTTERFLY(20, 40, 41,  2, 13)
BUTTERFLY(21, 42, 43,  4, 11)
BUTTERFLY(22, 44, 45,  9,  6)
BUTTERFLY(23, 46, 47, 15,  0)
BUTTERFLY(24, 48, 49, 13,  2)
BUTTERFLY(25, 50, 51, 11,  4)
BUTTERFLY(26, 52, 53,  6,  9)
BUTTERFLY(27, 54, 55,  0, 15)
BUTTERFLY(28, 56, 57,  6,  9)
BUTTERFLY(29, 58, 59,  0, 15)
BUTTERFLY(30, 60, 61, 13,  2)
BUTTERFLY(31, 62, 63, 11,  4)
BUTTERFLY(32,  0,  1, 15,  0)
BUTTERFLY(33,  2,  3,  9,  6)
BUTTERFLY(34,  4,  5,  4, 11)
BUTTERFLY(35,  6,  7,  2, 13)
BUTTERFLY(36,  8,  9,  4, 11)
BUTTERFLY(37, 10, 11,  2, 13)
BUTTERFLY(38, 12, 13, 15,  0)
BUTTERFLY(39, 14, 15,  9,  6)
BUTTERFLY(40, 16, 17, 11,  4)
BUTTERFLY(41, 18, 19, 13,  2)
BUTTERFLY(42, 20, 21,  0, 15)
BUTTERFLY(43, 22, 23,  6,  9)
BUTTERFLY(44, 24, 25,  0, 15)
BUTTERFLY(45, 26, 27,  6,  9)
BUTTERFLY(46, 28, 29, 11,  4)
BUTTERFLY(47, 30, 31, 13,  2)
BUTTERFLY(48, 32, 33,  6,  9)
BUTTERFLY(49, 34, 35,  0, 15)
BUTTERFLY(50, 36, 37, 13,  2)
BUTTERFLY(51, 38, 39, 11,  4)
BUTTERFLY(52, 40, 41, 13,  2)
BUTTERFLY(53, 42, 43, 11,  4)
BUTTERFLY(54, 44, 45,  6,  9)
BUTTERFLY(55, 46, 47,  0, 15)
BUTTERFLY(56, 48, 49,  2, 13)
BUTTERFLY(57, 50, 51,  4, 11)
BUTTERFLY(58, 52, 53,  9,  6)
BUTTERFLY(59, 54, 55, 15,  0)
BUTTERFLY(60, 56, 57,  9,  6)
BUTTERFLY(61, 58, 59, 15,  0)
BUTTERFLY(62, 60, 61,  2, 13)
BUTTERFLY(63, 62, 63,  4, 11)

#undef BUTTERFLY


/* Calculate final soft out value */
if (i < iNumOutBits)
    vecOutputBits[i] = rL0 - rL1;

/* Swap trellis data pointers (old -> new, new -> old) */
_VITMETRTYPE* pTMPTrelMetric = pCurTrelMetric;
pCurTrelMetric = pOldTrelMetric;
pOldTrelMetric = pTMPTrelMetric;
}
#endif


#ifndef USE_MAX_LOG_MAP
/* Chainback the decoded bits from trellis (only for MLSE) -------------- */
/* The end-state is defined by the DRM standard as all-zeros (shift register
   in the encoder is padded with zeros at the end */
iCurDecState = 0;
#ifdef DREAM_CH32H417
const bool compare = decisionsChanged != nullptr;
unsigned differences = 0;
#endif

for (i = 0; i < iNumOutBits; i++)
{
    /* Read out decisions "backwards". Mask only first bit, because in MMX
       implementation, all 8 bits of a "char" are set to the decision */
#ifdef DREAM_PACKED_VITERBI_DECISIONS
    const int decisionRow = iNumOutBitsWithMemory - i - 1;
    const _DECISIONTYPE decCurBit = static_cast<_DECISIONTYPE>(
        (DREAM_DECISION_ROW(decisionRow)[iCurDecState >> 5] >>
         (iCurDecState & 31)) & 1U);
#else
    const _DECISIONTYPE decCurBit =
        matdecDecisions[iNumOutBitsWithMemory - i - 1][iCurDecState] & 1;
#endif

    /* Calculate next state from previous decoded bit -> shift old data
       and add new bit */
    iCurDecState = (iCurDecState >> 1) | (decCurBit << 5);

    /* Set decisions "backwards" in actual result vector */
    _DECISION& output = vecOutputBits[iNumOutBits - i - 1];
#ifdef DREAM_CH32H417
    if (compare)
        differences |= static_cast<unsigned>(output != decCurBit);
#endif
    output = (_BINARY) decCurBit;
}
#ifdef DREAM_CH32H417
if (compare)
    *decisionsChanged = differences != 0;
#endif
#endif

#ifdef DREAM_VITERBI_SIMD
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
const uint32_t phase_trace = dream_ch32_viterbi_cycle();
dream_ch32_viterbi_phase_cycles[0] += phase_average - phase_start;
dream_ch32_viterbi_phase_cycles[1] += phase_scale - phase_average;
dream_ch32_viterbi_phase_cycles[2] += phase_trellis - phase_scale;
dream_ch32_viterbi_phase_cycles[3] += phase_trace - phase_trellis;
#endif
/* No accumulated metric available because of normalizing the metric because
   of fixed-point implementation */
#ifdef DREAM_CH32_FEC_TRACE
if (traceFec) {
    uint32_t outputHash = UINT32_C(2166136261);
    for (int bit = 0; bit < iNumOutBits; ++bit)
        outputHash = fecTraceWord(outputHash, vecOutputBits[bit]);
    char line[160];
    std::snprintf(line, sizeof(line), "FEC_TRACE index=%lu rows=%d bits=%d input=%08lx branch=%08lx output=%08lx\n",
        (unsigned long)traceIndex, iNumOutBitsWithMemory, iNumOutBits,
        (unsigned long)inputHash, (unsigned long)branchHash, (unsigned long)outputHash);
#ifdef DREAM_CH32_NATIVE_PROFILE
    std::fputs(line, stdout);
#else
    dream_ch32_fixture_fec_trace(line);
#endif
}
#endif
return (_REAL) 1.0;
#else
/* Return normalized accumulated minimum metric */
return pOldTrelMetric[0] / iDistCnt;
#endif
}

#ifdef DREAM_FIXED_FEC
void CViterbiDecoder::TrellisUpdateFixed(
    uint32_t* pCurDecWords, _VITMETRTYPE* pCurTrelMetric,
    const _VITMETRTYPE* pOldTrelMetric, const _VITMETRTYPE* pchMet1,
    const _VITMETRTYPE* pchMet2, bool normalize)
{
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    const uint32_t butterfly_start = dream_ch32_viterbi_cycle();
#endif
#ifdef USE_P4_PIE
    if (!p4PieQualificationDone)
    {
        p4PieQualified = QualifyP4PieUpdate();
        p4PieQualificationDone = true;
        ESP_LOGI("dream-fec", "P4 PIE Viterbi update kernel selftest=%s",
                 p4PieQualified ? "passed" : "FAILED; fixed-C fallback");
    }

    if (p4PieQualified)
    {
        _DECISIONTYPE decisions[MC_NUM_STATES];
        dream_viterbi_p4_update_u16(pOldTrelMetric, pchMet1, pchMet2,
                                    pCurTrelMetric, decisions);
        uint32_t low = 0;
        uint32_t high = 0;
        for (int state = 0; state < MC_NUM_STATES / 2; ++state)
        {
            low |= uint32_t(decisions[state] & 1) << state;
            high |= uint32_t(decisions[state + MC_NUM_STATES / 2] & 1)
                    << state;
        }
        pCurDecWords[0] = low;
        pCurDecWords[1] = high;
    }
    else
#endif
    {
        const auto satAdd = [](_VITMETRTYPE left, _VITMETRTYPE right) {
            const unsigned int sum = left + right;
            if (__builtin_expect(sum > 65535, 0))
                return static_cast<_VITMETRTYPE>(65535);
            return static_cast<_VITMETRTYPE>(sum);
        };
        uint32_t low = 0;
        uint32_t high = 0;
        for (int state = 0; state < MC_NUM_STATES / 2; ++state)
        {
            const _VITMETRTYPE first0 =
                satAdd(pOldTrelMetric[state], pchMet1[state]);
            const _VITMETRTYPE first1 = satAdd(
                pOldTrelMetric[state + MC_NUM_STATES / 2], pchMet2[state]);
            const _VITMETRTYPE second0 =
                satAdd(pOldTrelMetric[state], pchMet2[state]);
            const _VITMETRTYPE second1 = satAdd(
                pOldTrelMetric[state + MC_NUM_STATES / 2], pchMet1[state]);
            pCurTrelMetric[2 * state] = first0 < first1 ? first0 : first1;
            const unsigned firstDecision = first0 < first1 ? 0U : 1U;
            pCurTrelMetric[2 * state + 1] =
                second0 < second1 ? second0 : second1;
            const unsigned secondDecision = second0 < second1 ? 0U : 1U;
            const uint32_t packedPair = firstDecision | (secondDecision << 1);
            const unsigned packedShift = 2 * (state & 15);
            if (state < 16)
                low |= packedPair << packedShift;
            else
                high |= packedPair << packedShift;
        }
        pCurDecWords[0] = low;
        pCurDecWords[1] = high;
    }

    if (normalize)
    {
        _VITMETRTYPE minimum = pCurTrelMetric[0];
        for (int state = 1; state < MC_NUM_STATES; ++state)
            if (pCurTrelMetric[state] < minimum)
                minimum = pCurTrelMetric[state];
        for (int state = 0; state < MC_NUM_STATES; ++state)
            pCurTrelMetric[state] -= minimum;
    }
#if defined(DREAM_CH32H417) && defined(__riscv) && defined(DREAM_CH32_VITERBI_PROFILE)
    dream_ch32_viterbi_phase_cycles[4] +=
        dream_ch32_viterbi_cycle() - butterfly_start;
    ++dream_ch32_viterbi_butterfly_calls;
#endif
}
#endif

#ifdef DREAM_VITERBI_SIMD
# undef DREAM_QUANTIZE_METRIC
#endif

void CViterbiDecoder::Init(ECodScheme eNewCodingScheme,
                           EChanType eNewChannelType, int iN1,
                           int iN2, int iNewNumOutBitsPartA,
                           int iNewNumOutBitsPartB, int iPunctPatPartA,
                           int iPunctPatPartB, int iLevel)
{
    /* Number of bits out is the sum of all protection levels */
    iNumOutBits = iNewNumOutBitsPartA + iNewNumOutBitsPartB;

    /* Number of out bits including the state memory */
    iNumOutBitsWithMemory = iNumOutBits + MC_CONSTRAINT_LENGTH - 1;
#ifdef DREAM_CH32_NATIVE_PROFILE
    if (std::getenv("IQ_CONFIG_TRACE"))
        std::fprintf(stderr, "IQ_TRELLIS channel=%d level=%d rows=%d\n",
                     int(eNewChannelType), iLevel, iNumOutBitsWithMemory);
#endif

#ifdef DREAM_CH32H417
    if (iNumOutBitsWithMemory > kDecisionRows) {
        /* An unsupported code rate must not stop RF sampling or USB. */
        iNumOutBits = iNumOutBitsWithMemory = 0;
        veciTablePuncPat.Free();
        return;
    }
#endif
    /* Init vector, storing table for puncturing pattern and generate pattern */
    GenPuncPatTable(veciTablePuncPat, eNewCodingScheme, eNewChannelType,
                    iN1, iN2, iNewNumOutBitsPartA, iNewNumOutBitsPartB,
                    iPunctPatPartA, iPunctPatPartB, iLevel);

    /* Init vector for storing the decided bits */
#ifdef DREAM_PACKED_VITERBI_DECISIONS
# ifdef DREAM_CH32H417
    /* Capacity was checked before allocating the puncture pattern. */
# else
    vecdecDecisionWords.Init(2 * iNumOutBitsWithMemory, UINT32_C(0));
# endif
#else
    matdecDecisions.Init(iNumOutBitsWithMemory, MC_NUM_STATES);
#endif

#ifdef USE_MAX_LOG_MAP
    /* Matrix is needed for storing the metrics since we use forward and
       backward Viterbi algorithm */
    matrMetricSet.Init(iNumOutBitsWithMemory, MC_NUM_OUTPUT_COMBINATIONS);

    /* Init matrix for storing the accumulated metrics of forward Viterbi */
    matrAlpha.Init(iNumOutBitsWithMemory, MC_NUM_STATES);
#endif
}

CViterbiDecoder::CViterbiDecoder()
{
#if 0
    /* Create trellis *********************************************************/
    /* Activate this code to generate the table needed for the butterfly calls
       in the processing routine */

    /* We need to analyze 2^(MC_CONSTRAINT_LENGTH - 1) states in the trellis */
    int	i;
    int	iPrev0IndexForw[MC_NUM_STATES];
    int	iPrev1IndexForw[MC_NUM_STATES];
    int	iMetricPrev0Forw[MC_NUM_STATES];
    int	iMetricPrev1Forw[MC_NUM_STATES];
    int	iPrev0IndexBackw[MC_NUM_STATES];
    int	iPrev1IndexBackw[MC_NUM_STATES];
    int	iMetricPrev0Backw[MC_NUM_STATES];
    int	iMetricPrev1Backw[MC_NUM_STATES];

    for (i = 0; i < MC_NUM_STATES; i++)
    {
        /* Define previous states ------------------------------------------- */
        /* We define in this trellis that we shift the bits from right to
           the left. We use the transition-bits which "fall" out of the
           shift-register (forward case) */
        iPrev0IndexForw[i] = (i >> 1);			/* Old state, Leading "0"
												   (automatically inserted by
												   shifting */
        iPrev1IndexForw[i] = (i >> 1)			 /* Old state */
                             | (1 << (MC_CONSTRAINT_LENGTH - 2)); /* New "1", must be on position
													MC_CONSTRAINT_LENGTH - 1 */

        /* We define in this trellis that we shift the bits from left to
           the right. We use the transition-bits which get in the
           shift-register (backward case) */
        /* Mask operator for length of state register of this code
           [... 0, 0, 1, 1, 1, 1, 1, 1] */
        const int iStRegMask = /* "MC_CONSTRAINT_LENGTH - 1" number of ones */
            1 | (1 << 1) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 5);

        iPrev0IndexBackw[i] = (i << 1) & iStRegMask; /* Old state, Beginning "0"
												        (automatically inserted
														by shifting. Mask result
														to have length of state
														register */
        iPrev1IndexBackw[i] = ((i << 1) & iStRegMask) | 1;	/* New "1", must on
															   first position */


        /* Assign metrics to the transitions from both paths ---------------- */
        /* We define with the metrics the order: [b_3, b_2, b_1, b_0] */
        iMetricPrev0Forw[i] = 0;
        iMetricPrev1Forw[i] = 0;
        iMetricPrev0Backw[i] = 0;
        iMetricPrev1Backw[i] = 0;
        for (int j = 0; j < MC_NUM_OUTPUT_BITS_PER_STEP; j++)
        {
            /* Calculate respective metrics from convolution of state and
               transition bit */
            /* forwards */
            /* "0" */
            iMetricPrev0Forw[i] |= Convolution(
                                       /* Set all states in the shift-register for encoder. Use
                                          current state with a leading "0" (which is automatically
                                          there) */
                                       i
                                       /* Use generator-polynomial j */
                                       , j)
                                   /* Shift generated bit to the correct position */
                                   << j;

            /* "1" */
            iMetricPrev1Forw[i] |= Convolution(
                                       /* Set all states in the shift-register for encoder. Use
                                          current state with a leading "1". The position of this
                                          bit is "MC_CONSTRAINT_LENGTH" (shifting from position 1:
                                          "MC_CONSTRAINT_LENGTH - 1") */
                                       i | (1 << (MC_CONSTRAINT_LENGTH - 1))
                                       /* Use generator-polynomial j */
                                       , j)
                                   /* Shift generated bit to the correct position */
                                   << j;

            /* backwards */
            /* "0" */
            iMetricPrev0Backw[i] |= Convolution(
                                        /* Set all states in the shift-register for encoder. Use
                                           current state with a "0" at beginning (which is automatically
                                           there) */
                                        (i << 1),
                                        /* Use generator-polynomial j */
                                        j)
                                    /* Shift generated bit to the correct position */
                                    << j;

            /* "1" */
            iMetricPrev1Backw[i] |= Convolution(
                                        /* Set all states in the shift-register for encoder. Use
                                           current state with a "1" at beginning */
                                        (i << 1) | 1,
                                        /* Use generator-polynomial j */
                                        j)
                                    /* Shift generated bit to the correct position */
                                    << j;
        }
    }

    /* Save trellis in file (for substituting in the code) */
    static FILE* pFile = fopen("test/trellis.dat", "w");

    /* forwards */
    fprintf(pFile, "/* forwards */\n");
    for (i = 0; i < MC_NUM_STATES; i += 2)
        fprintf(pFile, "BUTTERFLY(%2d, %2d, %2d, %2d, %2d, %2d)\n", i, i + 1,
                iPrev0IndexForw[i], iPrev1IndexForw[i],
                iMetricPrev0Forw[i], iMetricPrev1Forw[i]);

    /* backwards */
    fprintf(pFile, "\n\n\n/* backwards */\n");
    for (i = 0; i < MC_NUM_STATES; i++)
        fprintf(pFile, "BUTTERFLY(%2d, %2d, %2d, %2d, %2d)\n", i,
                iPrev0IndexBackw[i], iPrev1IndexBackw[i],
                iMetricPrev0Backw[i], iMetricPrev1Backw[i]);

    fprintf(pFile, "\n");
    fflush(pFile);
    exit(1);
#endif
}
