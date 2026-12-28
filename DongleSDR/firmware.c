#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <xc.h>

#include "ddc.h"

#pragma config FWDT_WDTEN = SW

enum {
#if defined(__dsPIC33AK512MPS506__)
    CPU_HZ = 160000000,
    PLL_SOURCE = 3,        /* POSC */
    PLL_FEEDBACK = 32,     /* 25 MHz × 32 / 5 = 160 MHz */
#else
    CPU_HZ = 128000000,
    PLL_SOURCE = 1,        /* FRC on the dsPIC33AK512MPS512 prototype */
    PLL_FEEDBACK = 80,     /* 8 MHz × 80 / 5 = 128 MHz */
#endif
    PERIPHERAL_HZ = CPU_HZ / 2,
    UART_BAUD = 2000000,
    ADC_DMA_TRIGGER = 0x3b, /* ADC3 channel 0 */
    TX_DMA_TRIGGER = 0x10,  /* UART1 TX */
    ADC_BOUNDARY = _DMA0STAT_HALF_MASK | _DMA0STAT_DONE_MASK,
    DMA_ERRORS = _DMA0STAT_OVERRUN_MASK | _DMA0STAT_ADRERR_MASK |
                 _DMA0STAT_BRERR_MASK | _DMA0STAT_BWERR_MASK
};

typedef struct {
    uint8_t sync[8];
    uint32_t sequence;
    iq16_t iq[IQ_BLOCK];
    uint32_t crc;
} frame_t;

_Static_assert(sizeof(frame_t) == 272 && offsetof(frame_t, crc) == 268,
               "wire format requires a contiguous little-endian frame");
_Static_assert(PERIPHERAL_HZ % ADC_RATE == 0, "exact CCP divider required");
_Static_assert(PERIPHERAL_HZ % UART_BAUD == 0, "exact UART divider required");
_Static_assert((uint64_t)sizeof(frame_t) * 10 * ADC_RATE <
               (uint64_t)UART_BAUD * ADC_BLOCK, "UART must sustain the IQ rate");

static const uint8_t sync_bytes[8] = {0x44, 0x53, 0x44, 0x52, 0x89, 0x49, 0x51, 0x01};
static uint32_t adc_ring[FIR_HISTORY + 2 * ADC_BLOCK];
static frame_t frames[2];
static unsigned tx_slot;
static uint32_t sequence;
static uint32_t next_boundary = _DMA0STAT_HALF_MASK;

/* Inspect in the debugger. A capture fault stops the sample timer until reset. */
static volatile uint32_t capture_fault;
static volatile uint32_t tx_drops;

static void clock_init(void)
{
#if defined(__dsPIC33AK512MPS506__)
    OSCCFGbits.POSCMD = 0; /* External clock on OSCI */
    OSCCTRLbits.POSCEN = 1;
    while (!OSCCTRLbits.POSCRDY) {}
#endif

    PLL1CONbits.ON = 1;
    OSCCTRLbits.PLL1EN = 1;
    PLL1CONbits.NOSC = PLL_SOURCE;
    PLL1DIVbits.PLLPRE = 1;
    PLL1DIVbits.PLLFBDIV = PLL_FEEDBACK;
    PLL1DIVbits.POSTDIV1 = 5;
    PLL1DIVbits.POSTDIV2 = 1;
    PLL1CONbits.PLLSWEN = 1;
    while (PLL1CONbits.PLLSWEN) {}
    PLL1CONbits.FOUTSWEN = 1;
    while (PLL1CONbits.FOUTSWEN) {}
    PLL1CONbits.OSWEN = 1;
    while (PLL1CONbits.OSWEN || !PLL1CONbits.CLKRDY) {}

    CLK1CONbits.NOSC = 5; /* PLL1 output */
    CLK1CONbits.OSWEN = 1;
    while (CLK1CONbits.OSWEN || !CLK1CONbits.CLKRDY) {}
    CLK6CONbits.NOSC = 5; /* ADC clock generator, same PLL */
    CLK6DIVbits.INTDIV = 1; /* PLL / 2, followed by the ADC core's / 4 */
    CLK6CONbits.ON = 1;
    CLK6CONbits.OSWEN = 1;
    while (CLK6CONbits.OSWEN || !CLK6CONbits.CLKRDY) {}
    CLK6CONbits.DIVSWEN = 1;
    while (CLK6CONbits.DIVSWEN) {}
}

static void peripherals_init(void)
{
    _TRISA5 = 1;
    _ANSELA5 = 1; /* RA5 = AD3AN0 */
    AD3CH0CON1 = 0;
    AD3CH0CON1bits.SAMC = 7; /* 14.5 TAD, nominally 725 ns on the dongle */
    AD3CH0CON1bits.IRQSEL = 1; /* Trigger DMA when CH0DATA is ready */
    AD3CH0CON1bits.TRG1SRC = 32; /* SCCP1 time-base event */
    AD3CONbits.ON = 1;
    while (!AD3CONbits.ADRDY) {}

    CCP1CON1 = 0;
    CCP1CON1bits.T32 = 1;
    CCP1TMR = 0;
    CCP1PR = PERIPHERAL_HZ / ADC_RATE - 1;

    _ANSELB6 = 0;
    _LATB6 = 1;
    _RP23R = _RPOUT_U1TX; /* RB6 = RP23 */
    _TRISB6 = 0;
    U1CON = 0;
    U1CONbits.CLKMOD = 1; /* Fractional BRG, standard peripheral clock */
    U1BRG = PERIPHERAL_HZ / UART_BAUD;
    U1STATbits.TXWM = 0; /* Request when TX FIFO empties */
    U1CONbits.ON = 1;
    U1CONbits.TXEN = 1;
}

static void dma_init(void)
{
    DMALOW = (uintptr_t)adc_ring < (uintptr_t)frames ?
             (uintptr_t)adc_ring : (uintptr_t)frames;
    uintptr_t adc_end = (uintptr_t)adc_ring + sizeof(adc_ring);
    uintptr_t tx_end = (uintptr_t)frames + sizeof(frames);
    DMAHIGH = (adc_end > tx_end ? adc_end : tx_end) - 1;
    DMACONbits.ON = 1;

    DMA0SRC = (uintptr_t)&AD3CH0DATA;
    DMA0DST = (uintptr_t)(adc_ring + FIR_HISTORY);
    DMA0CNT = 2 * ADC_BLOCK;
    DMA0SELbits.CHSEL = ADC_DMA_TRIGGER;
    DMA0CHbits.SIZE = 2;
    DMA0CHbits.DAMODE = 1;
    DMA0CHbits.TRMODE = 1; /* Repeat one word per trigger, with circular destination */
    DMA0CHbits.RELOADD = 1;
    DMA0CHbits.HALFEN = 1;
    DMA0CHbits.DONEEN = 1;

    DMA1DST = (uintptr_t)&U1TXB;
    DMA1SELbits.CHSEL = TX_DMA_TRIGGER;
    DMA1CHbits.SAMODE = 1; /* One-shot, byte width, fixed UART destination */

    _DMA0IF = 0;
    _DMA0IP = 4;
    _DMA0IE = 1;
    DMA0CHbits.CHEN = 1;
}

static void stop_capture(uint32_t reason)
{
    CCP1CON1bits.ON = 0;
    DMA0CHbits.CHEN = 0;
    _DMA0IE = 0;
    capture_fault = reason;
}

void __attribute__((interrupt)) _DMA0Interrupt(void)
{
    _DMA0IF = 0;
    uint32_t status = DMA0STAT;
    if ((status & (ADC_BOUNDARY | DMA_ERRORS)) != next_boundary) {
        stop_capture(status | 0x10000);
        return;
    }
    DMA0STAT = 0;

    uint32_t *input = adc_ring + FIR_HISTORY;
    if (next_boundary == _DMA0STAT_HALF_MASK) {
        /* The previous second half supplies filter history at the wrap. */
        memcpy(adc_ring, adc_ring + 2 * ADC_BLOCK, FIR_HISTORY * sizeof(*input));
        next_boundary = _DMA0STAT_DONE_MASK;
    } else {
        input += ADC_BLOCK;
        next_boundary = _DMA0STAT_HALF_MASK;
    }

    frame_t *frame = &frames[tx_slot];
    frame->sequence = sequence++;
    ddc_block(input, frame->iq);
    frame->crc = stream_crc32(&frame->sequence, offsetof(frame_t, crc) -
                                              offsetof(frame_t, sequence));

    /* If the next block completed, DMA may have started overwriting this one. */
    status = DMA0STAT;
    if (status & (ADC_BOUNDARY | DMA_ERRORS)) {
        stop_capture(status | 0x20000);
        return;
    }

    if (DMA1STAT & DMA_ERRORS) {
        stop_capture(DMA1STAT | 0x30000);
        return;
    }
    if (DMA1CHbits.CHEN || !U1STATbits.TXMTIF) {
        ++tx_drops;
        return;
    }
    DMA1STAT = 0;
    DMA1SRC = (uintptr_t)frame;
    DMA1CNT = sizeof(*frame);
    _U1TXIF = 0;
    DMA1CHbits.CHEN = 1;
    DMA1CHbits.CHREQ = 1; /* Prime an empty FIFO; UART paces the remaining bytes. */
    tx_slot ^= 1;
}

int main(void)
{
    /* Seed history so the first block starts with a zero input in the FIR. */
    for (unsigned i = 0; i < sizeof(adc_ring) / sizeof(adc_ring[0]); ++i)
        adc_ring[i] = ADC_MID;
    for (unsigned i = 0; i < 2; ++i)
        memcpy(frames[i].sync, sync_bytes, sizeof(sync_bytes));

    clock_init();
    peripherals_init();
    dma_init();
    __builtin_enable_interrupts();
    CCP1CON1bits.ON = 1;
    for (;;)
        __builtin_pwrsav(1);
}
