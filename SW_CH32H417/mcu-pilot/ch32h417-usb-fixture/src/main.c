#include "ch32h417_usbfs_device.h"
#include "UART.h"

volatile uint32_t usb_diag[16];

/* Return each received USB-CDC packet unchanged.  A host binary round-trip
   proves that P1 USB-C and its endpoint DMA work before adding Dream. */
int main(void)
{
    SystemAndCoreClockUpdate();
    Delay_Init();
    UART_ParaInit(1);
    /* H417QEU board P1's D+/D- are USBFS on PA11/PA12. */
    RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | RCC_HB2Periph_GPIOA,
                          ENABLE);
    RCC_HBPeriphClockCmd(RCC_HBPeriph_DMA1, ENABLE);
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    for (;;) {
        ++usb_diag[0];
        usb_diag[1] |= USBFSD->INT_FG;
        usb_diag[2] = USBFSD->INT_EN;
        usb_diag[3] = USBFSD->INT_ST;
        usb_diag[4] = USBFS_DevEnumStatus;
        usb_diag[5] = ((volatile uint32_t *)USBFS_EP0_Buf)[0];
        usb_diag[6] = ((volatile uint32_t *)USBFS_EP0_Buf)[1];
        usb_diag[7] = USBFSD->UDEV_CTRL;
        usb_diag[8] = NVIC_GetStatusIRQ(USBFS_IRQn);
        /* V5F runs in U-mode after the SDK startup's mret: reading mstatus
           here would itself trap before USB enumeration. */
        if (!USBFS_DevEnumStatus || !Uart.Tx_RemainNum ||
            Uart.USB_Up_IngFlag)
            continue;

        NVIC_DisableIRQ(USBFS_IRQn);
        if (Uart.Tx_RemainNum && !Uart.USB_Up_IngFlag) {
            const uint16_t slot = Uart.Tx_DealNum;
            const uint16_t length = Uart.Tx_PackLen[slot];
            if (length <= DEF_USBD_ENDP3_SIZE) {
                memcpy(USBFS_EP3_Buf,
                       &UART_Tx_Buf[slot * DEF_USB_FS_PACK_LEN], length);
                Uart.USB_Up_IngFlag = 1;
                USBFSD->UEP3_TX_LEN = length;
                USBFSD->UEP3_TX_CTRL =
                    (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) |
                    USBFS_UEP_T_RES_ACK;
            }
            Uart.Tx_DealNum = (slot + 1) % DEF_UARTx_TX_BUF_NUM_MAX;
            --Uart.Tx_RemainNum;
            if (Uart.USB_Down_StopFlag &&
                Uart.Tx_RemainNum < DEF_UARTx_TX_BUF_NUM_MAX - 2) {
                USBFSD->UEP2_RX_CTRL =
                    (USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
                    USBFS_UEP_R_RES_ACK;
                Uart.USB_Down_StopFlag = 0;
            }
        }
        NVIC_EnableIRQ(USBFS_IRQn);
    }
}
