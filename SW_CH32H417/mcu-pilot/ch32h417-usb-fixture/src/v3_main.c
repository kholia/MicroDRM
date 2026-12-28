#include "ch32h417.h"

volatile uint32_t WFE_MASK;
volatile uint32_t WFE_WkupSource;

/* Keep V3F dormant after launching V5F; this is the SDK's V5-only path. */
int main(void)
{
    SystemInit();
    NVIC_WakeUp_V5F(0x00010000U);
    RCC_HB1PeriphClockCmd(RCC_HB1Periph_PWR, ENABLE);
    for (;;) {
        PWR_EnterSTOPMode(PWR_Regulator_ON, PWR_STOPEntry_WFE);
    }
}
