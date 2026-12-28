#include "ch32h417.h"

/* GPIO_IPD_Unused() calls this for its option-byte read and discards the
   result. Keep the two reads from WCH's FLASH_BOOT_GetMode() without pulling
   the full flash programming library (and its C-library dependency) into a
   tiny first-stage image. */
uint32_t FLASH_BOOT_GetMode(void)
{
    volatile uint32_t first_word = *(volatile uint32_t *)0x08000000U;
    uint32_t user_option = FLASH->OBR >> 2;
    (void)first_word;
    return (user_option & ~0xffU) >> 6;
}
