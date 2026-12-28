#include <cassert>
#include <cstdio>

#include "mlc/BitInterleaver.h"

class TestInterleaver : public CBitInterleaver
{
public:
    const CVector<CInterleaveIndex>& firstTable() const { return veciIntTable1; }
    const CVector<CInterleaveIndex>& secondTable() const { return veciIntTable2; }
};

class TestDeinterleaver : public CBitDeinterleaver
{
public:
    const CVector<CInterleaveIndex>& firstTable() const { return veciIntTable1; }
    const CVector<CInterleaveIndex>& secondTable() const { return veciIntTable2; }
};

class ReferenceGenerator : public CBlockInterleaver {
public:
    using CBlockInterleaver::MakeTable;
};

int main()
{
    const int cases[][3] = {
        {0, 67, 13}, {31, 97, 13}, {128, 509, 21}, {257, 1021, 21},
        {0, 9348, 13}, {0, 16996, 21}
    };
    for (const auto& test : cases)
    {
        const int first = test[0];
        const int second = test[1];
        const int total = first + second;

        TestInterleaver interleaver;
        interleaver.Init(first, second, test[2]);
        CVector<CInterleaveIndex> firstTable(first), secondTable(second);
        ReferenceGenerator reference;
        if (first) reference.MakeTable(firstTable, first, test[2]);
        reference.MakeTable(secondTable, second, test[2]);
        CVector<_DECISION> bits(total);
        CVector<_DECISION> expectedBits(total);
        for (int i = 0; i < total; ++i)
            bits[i] = static_cast<_DECISION>((i * 73 + 19) & 0xff);
        for (int i = 0; i < first; ++i)
            expectedBits[i] = bits[firstTable[i]];
        for (int i = 0; i < second; ++i)
            expectedBits[first + i] = bits[first + secondTable[i]];
        interleaver.Interleave(bits);
        for (int i = 0; i < total; ++i)
            assert(bits[i] == expectedBits[i]);

        TestDeinterleaver deinterleaver;
        deinterleaver.Init(first, second, test[2]);
        CVector<CDistance> distances(total);
        CVector<CDistance> expectedDistances(total);
        for (int i = 0; i < total; ++i)
        {
            distances[i].rTow0 = static_cast<_REAL>(i * 2 + 1);
            distances[i].rTow1 = static_cast<_REAL>(-i * 3 - 2);
        }
        for (int i = 0; i < first; ++i)
            expectedDistances[firstTable[i]] = distances[i];
        for (int i = 0; i < second; ++i)
            expectedDistances[first + secondTable[i]] =
                distances[first + i];
        deinterleaver.Deinterleave(distances);
        for (int i = 0; i < total; ++i)
        {
            assert(distances[i].rTow0 == expectedDistances[i].rTow0);
            assert(distances[i].rTow1 == expectedDistances[i].rTow1);
        }

        CVector<_DECISION> sharedBits(total);
        for (int i = 0; i < total; ++i)
            sharedBits[i] = static_cast<_DECISION>((i * 73 + 19) & 0xff);
        deinterleaver.Interleave(sharedBits);
        for (int i = 0; i < total; ++i)
            assert(sharedBits[i] == expectedBits[i]);
    }

    std::puts("in-place bit interleaver test: PASS");
    return 0;
}
