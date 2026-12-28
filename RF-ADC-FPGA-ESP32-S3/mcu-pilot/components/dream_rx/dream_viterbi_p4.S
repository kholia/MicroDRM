#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32P4
    .section .text.dream_viterbi_p4_update_u16,"ax",@progbits
    .align 4
    .global dream_viterbi_p4_update_u16
    .type dream_viterbi_p4_update_u16,@function

/* Update all 64 Viterbi states and emit their survivor decisions.

   a0: 64 uint16_t old metrics (low predecessors, then high predecessors)
   a1: 32 uint16_t branch metric 0
   a2: 32 uint16_t branch metric 1
   a3: 64 uint16_t new metrics
   a4: 64 uint8_t decisions (0x00 selects low, 0xff selects high)

   Each iteration handles eight butterflies / 16 successor states. VZIP.16
   interleaves even/odd successor metrics. VZIP.16 followed by VUNZIP.8
   removes the duplicate bytes from 16-bit compare masks, producing exactly
   16 byte decisions without a scalar packing loop. */
dream_viterbi_p4_update_u16:
    addi    a5, a0, 64
    li      t0, 4
.Lviterbi_update_loop:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a5, 16
    esp.vld.128.ip q2, a1, 16
    esp.vld.128.ip q3, a2, 16

    esp.vadd.u16 q4, q0, q2
    esp.vadd.u16 q5, q1, q3
    esp.vadd.u16 q6, q0, q3
    esp.vadd.u16 q7, q1, q2

    /* A set decision means candidate 1 wins, including the required tie. */
    esp.vcmp.lt.u16 q0, q4, q5
    esp.vcmp.lt.u16 q1, q6, q7
    esp.notq q0, q0
    esp.notq q1, q1

    esp.vmin.u16 q4, q4, q5
    esp.vmin.u16 q6, q6, q7
    esp.vzip.16 q4, q6
    esp.orq q5, q6, q6
    esp.vst.128.ip q4, a3, 16
    esp.vst.128.ip q5, a3, 16

    esp.vzip.16 q0, q1
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a4, 16

    addi    t0, t0, -1
    bnez    t0, .Lviterbi_update_loop
    ret

    .size dream_viterbi_p4_update_u16, .-dream_viterbi_p4_update_u16
#endif
