#ifndef DREAM_CH32_LIVE_USB_H
#define DREAM_CH32_LIVE_USB_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Native PA11/PA12 USBFS CDC diagnostic port. Poll never waits for a host or
   endpoint; the decoder keeps running with the cable disconnected. */
void dream_ch32_live_usb_init(void);
void dream_ch32_live_usb_poll(void);
void dream_ch32_live_usb_decoder_started(void);
void dream_ch32_live_usb_stopped(int result);
/* Snapshot stage timings and queue PROFILE console lines. Foreground only:
   usable at a decoder restart or through the guarded ~p console command. */
void dream_ch32_live_usb_request_profile_dump(void);
/* Mirror pre-DAC stereo PCM when host capture is enabled. Bounded by RF
   runway; transport gaps are explicit in the sample-position headers. */
void dream_ch32_live_usb_audio(const int16_t *samples, size_t count,
                               uint32_t rate, uint32_t channels);

#ifdef __cplusplus
}
#endif

#endif
