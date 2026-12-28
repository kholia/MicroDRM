/* Upstream GCC ignores WCH's fast-interrupt attribute. Compile the SDK
   handler as an ordinary function and call it from a machine-mode ISR. */
#include "ch32h417_usbfs_device.h"
#include "UART.h"

extern volatile uint32_t usb_diag[16];
volatile uint32_t usb_zbb_probe_armed;
volatile uint32_t usb_zbb_probe_trapped;
void USBFS_IRQHandler_impl(void);
void dream_ch32_live_usb_in_complete(void) __attribute__((weak));
void dream_ch32_profile_external_irq(void) __attribute__((weak));

#ifdef DREAM_CH32_USB_ITCM
__attribute__((section(".load.usb.irq")))
#endif
void USBFS_IRQHandler(void) __attribute__((interrupt("machine")));
void USBFS_IRQHandler(void)
{
    if (dream_ch32_profile_external_irq)
        dream_ch32_profile_external_irq();
    const uint8_t flags = USBFSD->INT_FG;
    const uint8_t state = USBFSD->INT_ST;
    ++usb_diag[10];
    usb_diag[11] = flags | ((uint32_t)state << 8);
    if (flags & USBFS_UIF_TRANSFER) {
        if ((state & USBFS_UIS_TOKEN_MASK) == USBFS_UIS_TOKEN_SETUP)
            ++usb_diag[12];
    } else if (flags & USBFS_UIF_BUS_RST) {
        ++usb_diag[13];
    } else if (flags & USBFS_UIF_SUSPEND) {
        ++usb_diag[14];
    } else {
        ++usb_diag[15];
    }
    /* Audio bulk IN dominates the IRQ rate. Handle the same EP3 ACK as the
       SDK without entering its control-transfer dispatch on every fragment. */
    const uint8_t irq_flags = flags & (USBFS_UIF_FIFO_OV | USBFS_UIF_HST_SOF |
        USBFS_UIF_SUSPEND | USBFS_UIF_TRANSFER | USBFS_UIF_BUS_RST);
    if (dream_ch32_live_usb_in_complete && irq_flags == USBFS_UIF_TRANSFER &&
        (state & (USBFS_UIS_IS_NAK | USBFS_UIS_TOKEN_MASK | USBFS_UIS_ENDP_MASK)) ==
        (USBFS_UIS_TOKEN_IN | DEF_UEP3)) {
        USBFSD->UEP3_TX_CTRL ^= USBFS_UEP_T_TOG;
        USBFSD->UEP3_TX_CTRL = (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) |
                               USBFS_UEP_T_RES_NAK;
        Uart.USB_Up_IngFlag = 0;
        USBFSD->INT_FG = USBFS_UIF_TRANSFER;
        dream_ch32_live_usb_in_complete();
        return;
    }
    USBFS_IRQHandler_impl();
    if (dream_ch32_live_usb_in_complete && (flags & USBFS_UIF_TRANSFER) &&
        (state & (USBFS_UIS_TOKEN_MASK | USBFS_UIS_ENDP_MASK)) ==
        (USBFS_UIS_TOKEN_IN | DEF_UEP3))
        dream_ch32_live_usb_in_complete();
}

/* Capture the first V5 trap in RAM; WCH's default vectors otherwise all
   spin at the same address, indistinguishable from a slow decoder. */
static void record_trap(uint32_t kind)
{
    uint32_t cause, epc, value;
    __asm__ volatile("csrr %0, mcause" : "=r"(cause));
    __asm__ volatile("csrr %0, mepc" : "=r"(epc));
    __asm__ volatile("csrr %0, mtval" : "=r"(value));
    /* The fixture's one-instruction Zbb probe deliberately traps on V5F
       revisions without Zbb. It is emitted as a 32-bit instruction, so skip
       exactly that opcode and let the USB report say unsupported. Keep all
       other traps fatal and diagnosable as before. */
    if (kind == 1 && cause == 2 && usb_zbb_probe_armed) {
        __asm__ volatile("csrw mepc, %0" : : "r"(epc + 4u) : "memory");
        usb_zbb_probe_trapped = 1;
        usb_zbb_probe_armed = 0;
        return;
    }
    usb_diag[3] = kind;
    usb_diag[4] = cause;
    usb_diag[5] = epc;
    usb_diag[6] = value;
    for (;;) __asm__ volatile("wfi");
}

void HardFault_Handler(void) __attribute__((interrupt("machine")));
void HardFault_Handler(void) { record_trap(1); }
void Break_Point_Handler(void) __attribute__((interrupt("machine")));
void Break_Point_Handler(void) { record_trap(2); }
void Ecall_U_Mode_Handler(void) __attribute__((interrupt("machine")));
void Ecall_U_Mode_Handler(void) { record_trap(3); }
