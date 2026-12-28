#ifndef CH32_MAIN_TEST_DEBUG_H
#define CH32_MAIN_TEST_DEBUG_H
#include <stdint.h>
enum { RESET = 0, RCC_FLAG_IWDGRST = 1 };
void SystemAndCoreClockUpdate();
int RCC_GetFlagStatus(int flag);
void RCC_ClearFlag();
void ch32_test_idle();
void IWDG_ReloadCounter();
void Delay_Ms(uint32_t n);
#define __WFI() ch32_test_idle()
#endif
