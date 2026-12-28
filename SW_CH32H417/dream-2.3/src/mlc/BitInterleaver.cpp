/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *
 * The two parts with different protection levels shall not overlap in the
 * interleaving process. Therefore the interleaved lower protected part shall
 * be appended to the interleaved higher protected part.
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

#include "BitInterleaver.h"
#ifdef DREAM_CH32H417
#include "ViterbiDecoder.h"
#endif

#ifdef DREAM_CH32H417
namespace {

constexpr unsigned kVisited = unsigned(1) <<
    (sizeof(CInterleaveIndex) * 8 - 1);
constexpr unsigned kIndexMask = kVisited - 1;
class PermutationGenerator : public CBlockInterleaver {
public:
    using CBlockInterleaver::MakeTable;
};

void PreparePermutation(CVector<CInterleaveIndex>& table, int length, int base)
{
    void* storage = CViterbiDecoder::BorrowScratch(size_t(length) * sizeof(CInterleaveIndex));
    if (storage == nullptr)
        __builtin_trap();
    table.Attach(static_cast<CInterleaveIndex*>(storage), length);
    PermutationGenerator generator;
    // Regenerate every entry, including any visited bits from the last pass.
    generator.MakeTable(table, length, base);
}

/* Apply output[p[i]] = input[i], marking visited cycles in the existing
   permutation table. */
template<class T>
void ScatterPermutationInPlace(CVector<T>& data,
                               CVector<CInterleaveIndex>& table,
                               int offset, int length)
{
    for (int start = 0; start < length; ++start)
    {
        if (unsigned(table[start]) & kVisited)
            continue;
        T carried = data[offset + start];
        int current = start;
        do
        {
            const int destination = int(unsigned(table[current]) & kIndexMask);
            table[current] = static_cast<CInterleaveIndex>(
                unsigned(table[current]) | kVisited);
            const T displaced = data[offset + destination];
            data[offset + destination] = carried;
            carried = displaced;
            current = destination;
        }
        while (current != start);
    }
}

/* Apply output[i] = input[p[i]]. */
template<class T>
void GatherPermutationInPlace(CVector<T>& data,
                              CVector<CInterleaveIndex>& table,
                              int offset, int length)
{
    for (int start = 0; start < length; ++start)
    {
        if (unsigned(table[start]) & kVisited)
            continue;
        const T carried = data[offset + start];
        int current = start;
        for (;;)
        {
            const int source = int(unsigned(table[current]) & kIndexMask);
            table[current] = static_cast<CInterleaveIndex>(
                unsigned(table[current]) | kVisited);
            if (source == start)
            {
                data[offset + current] = carried;
                break;
            }
            data[offset + current] = data[offset + source];
            current = source;
        }
    }
}

} // namespace
#endif


/* Implementation *************************************************************/
/******************************************************************************\
* Bit interleaver															   *
\******************************************************************************/
void CBitInterleaver::Interleave(CVector<_DECISION>& InputData)
{
#ifdef DREAM_CH32H417
    CVector<CInterleaveIndex> table;
    if (ix_in1 > 0) {
        PreparePermutation(table, ix_in1, permutationBase);
        GatherPermutationInPlace(InputData, table, 0, ix_in1);
    }
    PreparePermutation(table, ix_in2, permutationBase);
    GatherPermutationInPlace(InputData, table, ix_in1, ix_in2);
#else
    int i;

    /* Block 1 -------------------------------------------------------------- */
    /* Interleave data according the interleaver table */
    for (i = 0; i < ix_in1; i++)
        vecInterlMemory1[i] = InputData[veciIntTable1[i]];

    /* Copy result in input-vector */
    for (i = 0; i < ix_in1; i++)
        InputData[i] = vecInterlMemory1[i];

    /* Block 2 -------------------------------------------------------------- */
    /* Interleave data according the interleaver table */
    for (i = 0; i < ix_in2; i++)
        vecInterlMemory2[i] = InputData[veciIntTable2[i] + ix_in1];

    /* Copy result in input-vector */
    for (i = 0; i < ix_in2; i++)
        InputData[i + ix_in1] = vecInterlMemory2[i];
#endif
}

void CBitInterleaver::Init(int iNewx_in1, int iNewx_in2, int it_0)
{
    /* Set internal parameters */
    ix_in1 = iNewx_in1;
    ix_in2 = iNewx_in2;
#ifdef DREAM_CH32H417
    permutationBase = it_0;
    veciIntTable1.Free();
    veciIntTable2.Free();
    return;
#endif

    /* ix_in1 can be 0 but ix_in2 is always greater than "0" */
    if (ix_in1 > 0)
    {
        /* Allocate memory for table */
        veciIntTable1.Init(ix_in1);

        /* Make interleaver table */
        MakeTable(veciIntTable1, ix_in1, it_0);

#ifndef DREAM_CH32H417
        /* Allocate memory for interleaver */
        vecInterlMemory1.Init(ix_in1);
#endif
    }
#ifdef DREAM_CH32H417
    else
        veciIntTable1.Free();
#endif

    /* Allocate memory for table */
    veciIntTable2.Init(ix_in2);

    /* Make interleaver table */
    MakeTable(veciIntTable2, ix_in2, it_0);

#ifndef DREAM_CH32H417
    /* Allocate memory for interleaver */
    vecInterlMemory2.Init(ix_in2);
#endif
}


/******************************************************************************\
* Bit deinterleaver															   *
\******************************************************************************/
void CBitDeinterleaver::Deinterleave(CVector<CDistance>& vecInput)
{
#ifdef DREAM_CH32H417
    CVector<CInterleaveIndex> table;
    if (ix_in1 > 0) {
        PreparePermutation(table, ix_in1, permutationBase);
        ScatterPermutationInPlace(vecInput, table, 0, ix_in1);
    }
    PreparePermutation(table, ix_in2, permutationBase);
    ScatterPermutationInPlace(vecInput, table, ix_in1, ix_in2);
#else
    int i;

    /* Block 1 -------------------------------------------------------------- */
    /* Deinterleave data according the deinterleaver table */
    for (i = 0; i < ix_in1; i++)
        vecDeinterlMemory1[veciIntTable1[i]] = vecInput[i];

    /* Copy result in input-vector */
    for (i = 0; i < ix_in1; i++)
        vecInput[i] = vecDeinterlMemory1[i];

    /* Block 2 -------------------------------------------------------------- */
    /* Deinterleave data according the deinterleaver table */
    for (i = 0; i < ix_in2; i++)
        vecDeinterlMemory2[veciIntTable2[i]] = vecInput[i + ix_in1];

    /* Copy result in input-vector */
    for (i = 0; i < ix_in2; i++)
        vecInput[i + ix_in1] = vecDeinterlMemory2[i];
#endif
}

#ifdef DREAM_CH32H417
void CBitDeinterleaver::Interleave(CVector<_DECISION>& vecInput)
{
    CVector<CInterleaveIndex> table;
    if (ix_in1 > 0) {
        PreparePermutation(table, ix_in1, permutationBase);
        GatherPermutationInPlace(vecInput, table, 0, ix_in1);
    }
    PreparePermutation(table, ix_in2, permutationBase);
    GatherPermutationInPlace(vecInput, table, ix_in1, ix_in2);
}
#endif

void CBitDeinterleaver::Init(int iNewx_in1, int iNewx_in2, int it_0)
{
    /* Set internal parameters */
    ix_in1 = iNewx_in1;
    ix_in2 = iNewx_in2;
#ifdef DREAM_CH32H417
    permutationBase = it_0;
    veciIntTable1.Free();
    veciIntTable2.Free();
    return;
#endif

    /* ix_in1 can be 0 but ix_in2 is always greater than "0" */
    if (ix_in1 > 0)
    {
        /* Allocate memory for table */
        veciIntTable1.Init(ix_in1);

        /* Make interleaver table */
        MakeTable(veciIntTable1, ix_in1, it_0);

#ifndef DREAM_CH32H417
        /* Allocate memory for interleaver */
        vecDeinterlMemory1.Init(ix_in1);
#endif
    }
#ifdef DREAM_CH32H417
    else
        veciIntTable1.Free();
#endif

    /* Allocate memory for table */
    veciIntTable2.Init(ix_in2);

    /* Make interleaver table */
    MakeTable(veciIntTable2, ix_in2, it_0);

#ifndef DREAM_CH32H417
    /* Allocate memory for interleaver */
    vecDeinterlMemory2.Init(ix_in2);
#endif
}
