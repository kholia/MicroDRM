#ifndef DREAM_CH32_NATIVE_PROFILE_H
#define DREAM_CH32_NATIVE_PROFILE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Host-only control plane for executing the MCU graph with the same bounded
   Dream, FDK-fast and FDK-bulk arenas used by the linker script. */
void dream_ch32_native_profile_init(void *dream_memory, size_t dream_bytes);
void dream_ch32_native_profile_enable(void);
void dream_ch32_native_profile_disable(void);
int dream_ch32_native_profile_enabled(void);
uintptr_t dream_ch32_native_profile_image_base(void);

#ifdef __cplusplus
}
#endif

#endif
