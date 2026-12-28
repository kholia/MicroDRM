/* The SDK CDC control plane names its OUT packet ring "UART".  Back it with
   RAM only: neither USART4 nor the WCH-LinkE debug UART is used. */
#include "UART.h"

volatile UART_CTL Uart;
#ifdef DREAM_CH32_UART_RING_V3_SPARE
/* CPU-only CDC OUT staging. The live monolithic image uses the otherwise idle
   tail of V3F RAM_CODE, leaving shared SRAM for longer ADC DMA banks. */
__attribute__((section(".cdc_out_ring"), aligned(32)))
#else
__attribute__((aligned(4)))
#endif
uint8_t UART_Tx_Buf[DEF_UARTx_TX_BUF_LEN];

void UART_ParaInit(uint8_t mode)
{
    (void)mode;
    Uart.Tx_LoadNum = 0;
    Uart.Tx_DealNum = 0;
    Uart.Tx_RemainNum = 0;
    Uart.USB_Down_StopFlag = 0;
    Uart.USB_Up_IngFlag = 0;
    Uart.Rx_TimeOutMax = DEF_UARTx_RX_TIMEOUT;
    Uart.Com_Cfg[0] = 0x00;
    Uart.Com_Cfg[1] = 0xC2;
    Uart.Com_Cfg[2] = 0x01;
    Uart.Com_Cfg[3] = 0x00; /* 115200 is a CDC convention, not a UART clock. */
    Uart.Com_Cfg[4] = 0;
    Uart.Com_Cfg[5] = 0;
    Uart.Com_Cfg[6] = 8;
}

void UART_USB_Init(void) { /* SET_LINE_CODING requires no hardware action. */ }
