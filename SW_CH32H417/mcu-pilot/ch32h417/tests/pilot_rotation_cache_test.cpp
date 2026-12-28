#include "chanest/ChanEstTime.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>
#include <algorithm>

static volatile float guard;
int main() {
    CParameter parameter;
    CPilotModiClass original;
    size_t checked = 0;
    for (int mode = 0; mode < 4; ++mode) {
        parameter.InitCellMapTable(ERobMode(mode), SO_3);
        original.InitRot(parameter);
        CPilotRotationCache cached(original);
        for (int carrier = 0; carrier < parameter.CellMappingTable.iNumCarrier; ++carrier) {
            cached.Reset(carrier);
            for (int delta : {0, 1, 1, -1, -1, 7, 100, -200, 1, 0, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14}) {
                _COMPLEX value(float(carrier - 100) / 7, float(delta + 27) / 17);
                const _COMPLEX a = original.Rotate(value, carrier, delta);
                const _COMPLEX b = cached.Rotate(value, delta);
                assert(std::memcmp(&a, &b, sizeof(a)) == 0);
                ++checked;
            }
        }
    }
    std::vector<double> elapsed[2];
    for (int pass = 0; pass < 17; ++pass) for (int which = 0; which < 2; ++which) {
        CPilotRotationCache cached(original);
        _COMPLEX sum(0, 0);
        const auto begin = std::chrono::steady_clock::now();
        for (int symbol = 0; symbol < 2000; ++symbol) for (int carrier = 0; carrier < 100; ++carrier) {
            cached.Reset(carrier);
            const int deltas[] = {0, 1, 1, 1, -1, -1, -1};
            for (int delta : deltas) {
                const _COMPLEX value(float(carrier) / 1000, float(symbol) / 20000);
                sum += which ? cached.Rotate(value, delta) : original.Rotate(value, carrier, delta);
            }
        }
        guard = sum.real();
        elapsed[which].push_back(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - begin).count());
    }
    for (auto& times : elapsed) std::sort(times.begin(), times.end());
    std::printf("PASS: %zu bit-exact rotations across A-D, zero/repeated/negative deltas and cache overflow\n", checked);
    std::printf("Pilot rotation kernel median: original %.3f ms, cached %.3f ms (%.2fx)\n",
        elapsed[0][8], elapsed[1][8], elapsed[0][8] / elapsed[1][8]);
}
