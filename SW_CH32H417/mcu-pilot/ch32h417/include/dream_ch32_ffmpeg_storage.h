#ifndef DREAM_CH32_FFMPEG_STORAGE_H
#define DREAM_CH32_FFMPEG_STORAGE_H

/* RV32 scalar mono ABI. ffmpeg_mcu_layout_test.c checks these against the
   external codec sources before linking firmware. Allocation routing relies
   on the exact object sizes; a rebase must not silently bypass these arenas. */
#define DREAM_CH32_FFMPEG_CONTEXT_BYTES 33280U
#define DREAM_CH32_FFMPEG_CHANNEL_BYTES 60320U
#if defined(DREAM_CH32_CODEC_ITCM)
#define DREAM_CH32_FFMPEG_SBR_BYTES 132496U
#else
#define DREAM_CH32_FFMPEG_SBR_BYTES 168336U
#endif

#endif
