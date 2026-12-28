#ifndef MW_SBR_QMF_M33_H
#define MW_SBR_QMF_M33_H

/* Eight independent filter outputs keep the scalar FPv5 pipeline fed. VMLA
 * rounds the multiply and add separately, as in the original C filter. */
#define MW_QMF_LANES(op)                  \
    op " s0, s8,  s16\n\t"               \
    op " s1, s9,  s17\n\t"               \
    op " s2, s10, s18\n\t"               \
    op " s3, s11, s19\n\t"               \
    op " s4, s12, s20\n\t"               \
    op " s5, s13, s21\n\t"               \
    op " s6, s14, s22\n\t"               \
    op " s7, s15, s23\n\t"

#define MW_QMF_LOAD_TAP                                      \
    "ldr %[samples], [%[taps]], #4\n\t"                        \
    "add %[samples], %[samples], %[lane_offset]\n\t"           \
    "vldmia %[samples], {s8-s15}\n\t"                         \
    "vldmia %[coefficients], {s16-s23}\n\t"

/* Each tap has 32 or 64 contiguous samples and coefficients. The caller has
 * already resolved ring wrapping, including changes to the synthesis rate. */
static FFMPEG_MCU_ITCM av_noinline void mw_qmf_window_m33(
    float *out, const float *const tap_data[10], const float *window, int width)
{
    const unsigned stride = width * sizeof(*window);
    for (unsigned lane_offset = 0; lane_offset < stride; lane_offset += 8 * sizeof(*window)) {
        const float *const *taps = tap_data;
        const float *coefficients = window + lane_offset / sizeof(*window);
        const float *samples;
        __asm__ volatile(
            MW_QMF_LOAD_TAP
            MW_QMF_LANES("vmul.f32")
            ".rept 9\n\t"
            "add %[coefficients], %[coefficients], %[stride]\n\t"
            MW_QMF_LOAD_TAP
            MW_QMF_LANES("vmla.f32")
            ".endr\n\t"
            "vstmia %[out]!, {s0-s7}\n\t"
            : [out] "+&r"(out), [taps] "+&r"(taps), [coefficients] "+&r"(coefficients),
              [samples] "=&r"(samples)
            : [stride] "r"(stride), [lane_offset] "r"(lane_offset)
            : "cc", "memory", "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
              "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15",
              "s16", "s17", "s18", "s19", "s20", "s21", "s22", "s23");
    }
}

/* The analysis ring and the mirrored window are contiguous across each
 * 16-sample phase. Five taps are spaced by 32 floats. */
static FFMPEG_MCU_ITCM av_noinline void mw_qmf_analysis_window_m33(
    float *out, const float *delay, const float *window)
{
    static const float zeros[8] = { 0 };
#pragma GCC unroll 1
    for (int lane = 0; lane < 16; lane += 8) {
        const float *samples = delay + lane;
        const float *coefficients = window + lane;
        unsigned taps;
        __asm__ volatile(
            "vldmia %[zeros], {s0-s7}\n\t"
            "mov %[taps], #5\n\t"
            "1:\n\t"
            "vldmia %[samples], {s8-s15}\n\t"
            "vldmia %[coefficients], {s16-s23}\n\t"
            MW_QMF_LANES("vmla.f32")
            "add %[samples], %[samples], #128\n\t"
            "add %[coefficients], %[coefficients], #128\n\t"
            "subs %[taps], %[taps], #1\n\t"
            "bne 1b\n\t"
            "vstmia %[out]!, {s0-s7}\n\t"
            : [out] "+&r"(out), [samples] "+&r"(samples), [coefficients] "+&r"(coefficients),
              [taps] "=&r"(taps)
            : [zeros] "r"(zeros)
            : "cc", "memory", "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
              "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15",
              "s16", "s17", "s18", "s19", "s20", "s21", "s22", "s23");
    }
}

#undef MW_QMF_LOAD_TAP
#undef MW_QMF_LANES

#endif
