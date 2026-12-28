#ifndef DREAM_WIENER_FACTOR_H
#define DREAM_WIENER_FACTOR_H
#include "../matlib/Matlib.h"

/* All interpolation phases share one autocorrelation Toeplitz matrix.
 * Factor it once per symbol; only the right-hand side varies by phase.
 * Keep the original Levinson operation order and full floating precision. */
struct CWienerFactor {
    static const int capacity = 13;
    CReal rpp[capacity];
    CReal a[capacity][capacity];
    CReal error[capacity];
    int length;
    CWienerFactor(CReal snr, const CReal* correlation, int spacing, int size)
        : length(size) {
        if (size <= 0 || size > capacity) return;
        for (int i = 0; i < size; ++i)
            rpp[i] = correlation[i * spacing];
        rpp[0] += CReal(1) / snr;
        a[0][0] = CReal(1);
        error[0] = rpp[0];
        for (int next = 1; next < size; ++next) {
            CReal gamma = rpp[next];
            for (int i = 1; i < next; ++i)
                gamma += a[next - 1][i] * rpp[next - i];
            const CReal reflection = -gamma / error[next - 1];
            a[next][0] = CReal(1);
            a[next][next] = reflection;
            for (int i = 1; i < next; ++i)
                a[next][i] = a[next - 1][i] + reflection * a[next - 1][next - i];
            error[next] = error[next - 1] * (CReal(1) - reflection * reflection);
        }
    }
    void Solve(const CReal* rhs, CReal* output) const {
        output[0] = rhs[0] / rpp[0];
        for (int next = 1; next < length; ++next) {
            CReal delta = CReal(0);
            for (int i = 0; i < next; ++i)
                delta += output[i] * rpp[next - i];
            const CReal q = (rhs[next] - delta) / error[next];
            output[next] = q;
            for (int i = 0; i < next; ++i)
                output[i] += q * a[next][next - i];
        }
    }
};
#endif
