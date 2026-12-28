#ifndef DREAM_CH32_OVERLAY_H
#define DREAM_CH32_OVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Fatal-on-violation phase handoff for the shared DREAM-acquisition / FDK
   bulk SRAM. begin/release are reference-counted so independent acquisition
   engines can retain disjoint blocks; end_allocations merely routes following
   allocations back to the primary arena. */
void dream_ch32_acquisition_overlay_begin(void);
void dream_ch32_acquisition_overlay_end_allocations(void);
void dream_ch32_acquisition_overlay_release(void);
int dream_ch32_acquisition_overlay_active(void);

#ifdef __cplusplus
}
#endif

#endif
