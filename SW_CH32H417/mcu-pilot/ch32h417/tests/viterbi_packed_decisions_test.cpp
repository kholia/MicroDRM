#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mlc/ViterbiDecoder.h"

namespace {

uint32_t rngState = UINT32_C(0x4d595df4);

uint32_t nextRandom()
{
    uint32_t value = rngState;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    rngState = value;
    return value;
}

uint16_t saturatedAdd(uint16_t left, uint16_t right)
{
    const uint32_t sum = uint32_t(left) + right;
    return static_cast<uint16_t>(sum > UINT16_MAX ? UINT16_MAX : sum);
}

void referenceUpdate(uint8_t decisions[MC_NUM_STATES],
                     uint16_t output[MC_NUM_STATES],
                     const uint16_t oldMetric[MC_NUM_STATES],
                     const uint16_t branch0[MC_NUM_STATES / 2],
                     const uint16_t branch1[MC_NUM_STATES / 2],
                     bool normalize)
{
    for (int state = 0; state < MC_NUM_STATES / 2; ++state)
    {
        const uint16_t first0 = saturatedAdd(oldMetric[state], branch0[state]);
        const uint16_t first1 = saturatedAdd(
            oldMetric[state + MC_NUM_STATES / 2], branch1[state]);
        const uint16_t second0 = saturatedAdd(oldMetric[state], branch1[state]);
        const uint16_t second1 = saturatedAdd(
            oldMetric[state + MC_NUM_STATES / 2], branch0[state]);
        output[2 * state] = first0 < first1 ? first0 : first1;
        decisions[2 * state] = first0 < first1 ? 0 : 1;
        output[2 * state + 1] = second0 < second1 ? second0 : second1;
        decisions[2 * state + 1] = second0 < second1 ? 0 : 1;
    }

    if (normalize)
    {
        uint16_t minimum = output[0];
        for (int state = 1; state < MC_NUM_STATES; ++state)
            if (output[state] < minimum)
                minimum = output[state];
        for (int state = 0; state < MC_NUM_STATES; ++state)
            output[state] = static_cast<uint16_t>(output[state] - minimum);
    }
}

} // namespace

int main()
{
    CViterbiDecoder decoder;

    for (int iteration = 0; iteration < 10000; ++iteration)
    {
        uint16_t oldMetric[MC_NUM_STATES];
        uint16_t branch0[MC_NUM_STATES / 2];
        uint16_t branch1[MC_NUM_STATES / 2];
        uint16_t expectedMetric[MC_NUM_STATES];
        uint16_t packedMetric[MC_NUM_STATES];
        uint8_t expectedDecision[MC_NUM_STATES];
        uint32_t packedDecision[2] = {0, 0};

        for (int state = 0; state < MC_NUM_STATES; ++state)
            oldMetric[state] = static_cast<uint16_t>(nextRandom());
        for (int state = 0; state < MC_NUM_STATES / 2; ++state)
        {
            branch0[state] = static_cast<uint16_t>(nextRandom() & 2047U);
            branch1[state] = static_cast<uint16_t>(nextRandom() & 2047U);
        }

        /* Exercise exact ties and saturated ties as well as ordinary paths. */
        if ((iteration & 3) == 0)
        {
            oldMetric[0] = oldMetric[32] = 1234;
            branch0[0] = branch1[0] = 567;
        }
        if ((iteration & 7) == 0)
        {
            oldMetric[1] = oldMetric[33] = 65530;
            branch0[1] = branch1[1] = 1023;
        }

        const bool normalize = (iteration & 1) != 0;
        referenceUpdate(expectedDecision, expectedMetric, oldMetric, branch0,
                        branch1, normalize);
        decoder.TrellisUpdateFixed(packedDecision, packedMetric, oldMetric,
                                   branch0, branch1, normalize);

        if (std::memcmp(expectedMetric, packedMetric, sizeof(packedMetric)) != 0)
        {
            std::fprintf(stderr, "metric mismatch at iteration %d\n", iteration);
            return 1;
        }
        for (int state = 0; state < MC_NUM_STATES; ++state)
        {
            const unsigned actual =
                (packedDecision[state >> 5] >> (state & 31)) & 1U;
            if (actual != expectedDecision[state])
            {
                std::fprintf(stderr,
                             "decision mismatch at iteration %d state %d\n",
                             iteration, state);
                return 1;
            }
        }
    }

    std::puts("packed Viterbi decision test: PASS");
    return 0;
}
