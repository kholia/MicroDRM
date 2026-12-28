#include "chanest/ChannelEstimation.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <vector>
class Estimator : public CChannelEstimation {
public:
    using CChannelEstimation::FreqOptimalFilterInto;
    using CChannelEstimation::FreqOptimalFilterFactored;
};
static volatile float guard;
int main() {
    Estimator estimator;
    CComplexVector original(13), candidate(13);
    size_t checked = 0;
    for (int length : {6, 11, 13}) for (int spacing : {1, 2, 3, 4})
    for (float snr : {1.0f, 3.0f, 10.0f, 100.0f, 10000.0f})
    for (float width : {0.00001f, 0.01f, 0.1f, 0.5f}) {
        CWienerFactor factor(snr, width, spacing, length);
        for (int phase = 0; phase <= (length - 1) * spacing; ++phase) {
            estimator.FreqOptimalFilterInto(original, spacing, phase, snr, width, -0.03f, length);
            estimator.FreqOptimalFilterFactored(candidate, spacing, phase, width, -0.03f, factor);
            for (int tap = 0; tap < length; ++tap) {
                const auto a = original[tap], b = candidate[tap];
                assert(std::memcmp(&a, &b, sizeof(a)) == 0);
                ++checked;
            }
        }
    }
    std::vector<double> times[2];
    for (int repeat = 0; repeat < 11; ++repeat) for (int which = 0; which < 2; ++which) {
        const auto start = std::chrono::steady_clock::now();
        for (int symbol = 0; symbol < 1000; ++symbol) {
            const float snr = 10 + float(symbol) / 100;
            if (which) {
                CWienerFactor factor(snr, 0.03f, 2, 11);
                for (int phase = 0; phase <= 20; ++phase)
                    estimator.FreqOptimalFilterFactored(candidate, 2, phase, 0.03f, -0.03f, factor);
            } else {
                for (int phase = 0; phase <= 20; ++phase)
                    estimator.FreqOptimalFilterInto(candidate, 2, phase, snr, 0.03f, -0.03f, 11);
            }
            guard = candidate[0].real();
        }
        times[which].push_back(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count());
    }
    for (auto& values : times) std::sort(values.begin(), values.end());
    std::printf("PASS: %zu bit-exact frequency-Wiener coefficients\n", checked);
    std::printf("Frequency coefficient bank median: original %.3f ms, factored %.3f ms (%.2fx)\n",
        times[0][5], times[1][5], times[0][5] / times[1][5]);
}
