#include "ch32h417.h"

int main(void) {
  SystemInit();
  SystemAndCoreClockUpdate();
  NVIC_WakeUp_V5F(0x00010000);
  for (;;) {
    __WFI();
  }
}
