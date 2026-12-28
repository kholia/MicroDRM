/* Compile only: include the implementation to inspect its private channel
   wrapper using exactly the firmware's compiler, flags and FFmpeg config. */
#include "dream_ch32_ffmpeg_storage.h"
#include "libavcodec/aacsbr.c"

_Static_assert(sizeof(AACDecContext) == DREAM_CH32_FFMPEG_CONTEXT_BYTES,
               "AAC context changed: update the dedicated RAM contract");
_Static_assert(sizeof(ExtChannelElement) == DREAM_CH32_FFMPEG_CHANNEL_BYTES,
               "AAC channel changed: update the dedicated RAM contract");
_Static_assert(sizeof(SpectralBandReplication) == DREAM_CH32_FFMPEG_SBR_BYTES,
               "AAC SBR changed: update the acquisition/codec overlay");
