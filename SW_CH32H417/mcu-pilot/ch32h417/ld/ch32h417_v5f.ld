ENTRY(_start)

FDK_FAST_BYTES = DEFINED(DREAM_CH32_FFMPEG_LINK) ? 0 : 9K;
FDK_BULK_BYTES = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
                  DEFINED(DREAM_CH32_FFMPEG_LINK)) ? 0 : 190K;
/* The streamed mono QMF bank removes 35 KiB of persistent SBR scratch.
   Move 24 KiB of PCM transfer storage to DTCM to free ITCM for codec code.
   The async DAC profile uses another 12 KiB for PCM runway. */
CODEC_ITCM = DEFINED(DREAM_CH32_CODEC_ITCM_LINK);
DAC_ITCM = DEFINED(DREAM_CH32_DAC_ITCM_LINK);
USB_ITCM = DEFINED(DREAM_CH32_USB_ITCM_LINK);
FFMPEG_SBR_BYTES = CODEC_ITCM ? 132496 : 168336;
FDK_BULK_FIXTURE_BYTES = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
                          DEFINED(DREAM_CH32_FFMPEG_LINK)) ?
    (DEFINED(DREAM_CH32_V3F_DDC_LINK) ? 168336 :
      ((DEFINED(DREAM_CH32_FFMPEG_LINK) && !DEFINED(DREAM_CH32_IQ_FIXTURE_LINK)) ?
       (DAC_ITCM ? 138K : (USB_ITCM ? 142K : (CODEC_ITCM ? 150K : 174K))) : (CODEC_ITCM ? 166K : 190K))) : 0;
/* MW cell/pilot tables have fixed linker-owned workspaces, allowing the
   bounded Dream heap to shrink by their 34 KiB worst-case footprint. Dedicate
   DTCM to this latency-sensitive arena; static state, FDK-fast and the stack
   fit in ITCM. */
DREAM_HEAP_BYTES = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
                    DEFINED(DREAM_CH32_FFMPEG_LINK)) ? 0 : 180K;
/* The offline IQ proof does not need ADC/I2S buffers. On RV32, FFmpeg's
   avcodec_open2() fragmented the 268/284 KiB arenas and failed 8/4 KiB
   requests; the 296 KiB shared arena completed the short hardware proof. */
IQ_FIXTURE_HEAP_BYTES = DEFINED(DREAM_CH32_FFMPEG_LINK) ? 296K :
                        (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ? 272K : 0);
/* Never fund the secondary core by shrinking the qualified receiver heap.
   Split mode uses the V3F RAM_CODE bank and the already excluded DMA prefix. */
/* Static -fstack-usage audit caps every frame at 6 KiB (currently 5,248 B).
   The measured xHE concealment and Journaline rendering chains stay below
   12 KiB; reserve another 4 KiB for callers and bounded interrupt nesting. */
STACK_BYTES = DEFINED(DREAM_CH32_FFMPEG_LINK) ? 24K : 16K;

MEMORY {
  /* V3F boot/front-end owns the first 64 KiB of the 960 KiB flash. */
  FLASH  (rx)  : ORIGIN = 0x00010000, LENGTH = 896K
  ITCM   (xrw) : ORIGIN = 0x200A0000, LENGTH = 128K
  /* The SDK V5F bank ends at 0x20100000. Skip the first 1 KiB and retain
     the final 512 bytes before V3F RAM_CODE. The other 512 guard bytes hold
     the 2 KiB sine lookup needed to keep the live NCO out of slow flash. */
  DTCM   (xrw) : ORIGIN = 0x200C0400, LENGTH = 254K + 512
  /* The V3F boot image uses 0x20100000..0x20100948 of its 64 KiB
     RAM_CODE bank (verified against the V3F map at build time). The rest
     survives STOP and is shared with V5F. Do not use this for DMA. */
  V3_SPARE (xrw) : ORIGIN = DEFINED(DREAM_CH32_V3F_DDC_LINK) ? 0x20107E00 : 0x20101000,
                    LENGTH = DEFINED(DREAM_CH32_V3F_DDC_LINK) ? 33280 : 60K
  V3_CODEC_PLAN (xrw) : ORIGIN = 0x20106600,
                    LENGTH = DEFINED(DREAM_CH32_V3F_DDC_LINK) ? 4K : 0
  /* V3F boots V5F from highcode/vector at 0x20100000, keeps state around
     0x20110100, and has a 2 KiB stack at the end of this bank. None of
     those bytes belong to V5F, even when V3F enters STOP. */
  SHARED (xrw) : ORIGIN = 0x20111000, LENGTH = 0x6E800
}

/* The V5F has a 32 KiB instruction cache; its PMP cacheable region spans
   this image's flash partition, allowing normal replacement across code. */
PROVIDE(_cache_beg = ORIGIN(FLASH));
PROVIDE(_cache_end = ORIGIN(FLASH) + LENGTH(FLASH));

SECTIONS {
  .init : { KEEP(*(SORT_NONE(.init))) } > FLASH
  .text : ALIGN(1024) {
    KEEP(*(.vector))
    *(.text .text.*)
    *(.gnu.linkonce.t.*)
    KEEP(*(SORT_NONE(.fini)))
  } > FLASH
  .rodata : {
    *(.rodata .rodata.*)
    *(.srodata .srodata.*)
    *(.gnu.linkonce.r.*)
  } > FLASH
  .preinit_array (READONLY) : {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } > FLASH
  .init_array (READONLY) : {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    PROVIDE_HIDDEN(__init_array_end = .);
  } > FLASH
  .fini_array (READONLY) : {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
    KEEP(*(.fini_array))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } > FLASH
  .loadcode_symbols : {
    PROVIDE(_highcode_lma = .);
    PROVIDE(_highcode_vma_start = .);
    PROVIDE(_highcode_vma_end = .);
    PROVIDE(_highcode_lma1 = .);
    PROVIDE(_highcode_vma_start1 = .);
    PROVIDE(_highcode_vma_end1 = .);
  } > FLASH
  /* handle_reset copies this reset continuation into ITCM before calling
     _load_base. WCH's ICache example configures PMP/cache from this RAM code. */
  .load : ALIGN(4) {
    PROVIDE(_loadcode_vma_start = .);
    *(.load .load.*)
    . = ALIGN(4);
    PROVIDE(_loadcode_vma_end = .);
  } > ITCM AT > FLASH
  PROVIDE(_loadcode_lma = LOADADDR(.load));
  .data : ALIGN(8) {
    PROVIDE(_data_vma = .);
    *(.data .data.*)
    *(.sdata .sdata.*)
    *(.gnu.linkonce.d.*)
    . = ALIGN(8);
    PROVIDE(__global_pointer$ = . + 0x800);
    PROVIDE(_edata = .);
  } > ITCM AT > FLASH
  PROVIDE(_data_lma = LOADADDR(.data));
  /* ADC/I2S and the large UART staging buffer live in shared SRAM. USBFS
     endpoint DMA works with local V5F SRAM in the standalone fixture. Keep
     the 192 endpoint bytes there too; the location was not isolated as the
     cause of earlier live CDC stalls. */
  .dma_buffers (NOLOAD) : ALIGN(32) {
    PROVIDE(__dma_buffers_start = .);
    KEEP(*(.dma_buffers .dma_buffers.*))
    KEEP(*(.bss.UART_Tx_Buf))
    . = ALIGN(32);
    PROVIDE(__dma_buffers_end = .);
  } > SHARED
  .usb_endpoint_buffers (NOLOAD) : ALIGN(32) {
    KEEP(*(.bss.USBFS_EP0_Buf .bss.USBFS_EP1_Buf))
    KEEP(*(.bss.USBFS_EP3_Buf))
    . = ALIGN(32);
  } > ITCM
  /* Read-mostly transform tables plus the copied xHE QMF synthesis windows.
     Generated tables are cleared on decoder open; the QMF coefficient copy
     is populated from flash on first synthesis use. */
  .ffmpeg_itcm_tables (NOLOAD) : ALIGN(32) {
    PROVIDE(__ffmpeg_itcm_tables_start = .);
    *libavcodec.a:*(.bss.ff_aac_kbd_long_1024)
    KEEP(*(.ffmpeg_itcm_qmf_window))
    . = ALIGN(32);
    PROVIDE(__ffmpeg_itcm_tables_end = .);
  } > ITCM
  /* Generated VLC/window/QMF tables are initialized only on decoder open.
     They are persistent and cannot share the acquisition/codec DTCM bank. */
  .ffmpeg_bss (NOLOAD) : ALIGN(32) {
    PROVIDE(__ffmpeg_bss_start = .);
    *libavcodec.a:*(.bss .bss.* COMMON)
    *libavutil.a:*(.bss .bss.* COMMON)
    . = ALIGN(32);
    PROVIDE(__ffmpeg_bss_end = .);
  } > SHARED
  .bss (NOLOAD) : ALIGN(8) {
    PROVIDE(_sbss = .);
    /* The transfer ring is a zero-initialized audio buffer, not ROM data.
       Keep it in ITCM so the shared bank remains contiguous for FFmpeg. */
    KEEP(*(.ffmpeg_audio_workspace))
    *(.sbss .sbss.*)
    *(.bss .bss.*)
    *(COMMON)
    . = ALIGN(8);
    PROVIDE(_ebss = .);
  } > ITCM
  .fdk_fast (NOLOAD) : ALIGN(8) {
    PROVIDE(__fdk_fast_start = .);
    . += FDK_FAST_BYTES;
    PROVIDE(__fdk_fast_end = .);
  } > ITCM
  .viterbi_workspace (NOLOAD) : ALIGN(32) {
    PROVIDE(__viterbi_workspace_start = .);
    KEEP(*(.viterbi_workspace .viterbi_workspace.*))
    . = ALIGN(32);
    PROVIDE(__viterbi_workspace_end = .);
  } > SHARED
  .ffmpeg_sbr_context (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_sbr_context))
  } > V3_SPARE
  .cdc_out_ring (NOLOAD) : ALIGN(32) {
    KEEP(*(.cdc_out_ring))
  } > V3_SPARE
  .ffmpeg_codec_context_v3_spare (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_codec_context_v3_spare))
  } > V3_SPARE
  .ffmpeg_codec_plan (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_codec_plan))
  } > V3_CODEC_PLAN
  ASSERT(!DEFINED(DREAM_CH32_V3F_DDC_LINK) || SIZEOF(.ffmpeg_codec_plan) == 4096,
         "split codec plan buffer changed size")
  .ffmpeg_sbr_context_dtcm (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_sbr_context_dtcm))
  } > DTCM
  .ffmpeg_frame_spare (NOLOAD) : ALIGN(32) {
    KEEP(*(.cpu_buffers))
  } > DTCM
  .ffmpeg_pcm_limiter (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_pcm_limiter))
  } > DTCM
  .fdk_bulk (NOLOAD) : ALIGN(16) {
    . += FDK_BULK_BYTES;
  } > SHARED
  /* Fixture-only: use otherwise idle DTCM for FDK's bulk arena so the
     contiguous Dream heap and V3F's protected highcode both fit. */
  .fdk_bulk_fixture (NOLOAD) : ALIGN(16) {
    . += FDK_BULK_FIXTURE_BYTES;
  } > DTCM
  .ffmpeg_audio_workspace_dtcm (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_audio_workspace_dtcm))
    KEEP(*(.ffmpeg_pcm_prefix_dtcm))
  } > DTCM
  /* The banked IQ runway is separate from codec and acquisition storage.
     Acquisition may spill into the unchanged 296 KiB primary heap. */
  .iq_spill (NOLOAD) : ALIGN(32) {
    KEEP(*(.iq_spill))
  } > DTCM
  ASSERT(!DEFINED(DREAM_CH32_FFMPEG_LINK) ||
         SIZEOF(.fdk_bulk_fixture) >= FFMPEG_SBR_BYTES,
         "FFmpeg SBR state exceeds acquisition/codec overlay")
  ASSERT(!CODEC_ITCM ||
         (DEFINED(DREAM_CH32_FFMPEG_LINK) &&
          !DEFINED(DREAM_CH32_V3F_DDC_LINK) &&
          SIZEOF(.ffmpeg_audio_workspace_dtcm) == (DAC_ITCM ? 36K : (USB_ITCM ? 32K : 24K))),
         "ITCM codec requires the monolithic FFmpeg memory layout")
  .ffmpeg_codec_context (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_codec_context))
  } > DTCM
  .ffmpeg_pcm_output (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_pcm_queue_dtcm_tail))
  } > DTCM
  .ffmpeg_codec_plan_dtcm (NOLOAD) : ALIGN(32) {
    KEEP(*(.ffmpeg_codec_plan_dtcm))
  } > DTCM
  PROVIDE(__fdk_bulk_start = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
          DEFINED(DREAM_CH32_FFMPEG_LINK)) ?
          ADDR(.fdk_bulk_fixture) : ADDR(.fdk_bulk));
  PROVIDE(__fdk_bulk_end = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
          DEFINED(DREAM_CH32_FFMPEG_LINK)) ?
          ADDR(.fdk_bulk_fixture) + SIZEOF(.fdk_bulk_fixture) :
          ADDR(.fdk_bulk) + SIZEOF(.fdk_bulk));
  .audio_workspace (NOLOAD) : ALIGN(32) {
    PROVIDE(__audio_workspace_start = .);
    KEEP(*(.audio_workspace .audio_workspace.*))
    . = ALIGN(32);
    PROVIDE(__audio_workspace_end = .);
  } > SHARED

  .dream_heap_fixture (NOLOAD) : ALIGN(16) {
    . += IQ_FIXTURE_HEAP_BYTES;
  } > SHARED

  /* The polyphase FIR is read on every output IQ pair. FFmpeg's DTCM bank
     has room for the RF-rate NCO and channel FIRs, but not this 1,872-byte
     table; shared SRAM is still much faster than flash data reads. */
  .rf_ddc_shared_tables (NOLOAD) : ALIGN(32) {
    KEEP(*(.rf_ddc_shared_tables))
  } > SHARED

  .rf_ddc_split_tables (NOLOAD) : ALIGN(32) {
    KEEP(*(.rf_ddc_split_tables))
  } > SHARED
  ASSERT(ADDR(.rf_ddc_split_tables) + SIZEOF(.rf_ddc_split_tables) <=
         ORIGIN(SHARED) + LENGTH(SHARED), "split RF tables overflow shared RAM")
  ASSERT(!DEFINED(DREAM_CH32_V3F_DDC_LINK) ||
         SIZEOF(.dream_heap_fixture) == 296K,
         "split DDC must preserve the 296 KiB FFmpeg receiver heap")
  ASSERT(!DEFINED(DREAM_CH32_V3F_DDC_LINK) ||
         (SIZEOF(.ffmpeg_sbr_context_dtcm) == 60320 &&
          SIZEOF(.ffmpeg_codec_context_v3_spare) == 33280 &&
          SIZEOF(.fdk_bulk_fixture) >= 168336),
         "split DDC decoder storage contract changed")

  /* All non-FDK dynamic storage is explicit and measurable. Newlib receives
     no fallback heap, so exceeding this arena is a deterministic failure. */
  .dream_heap (NOLOAD) : ALIGN(16) {
    . += DREAM_HEAP_BYTES;
  } > DTCM

  /* Keep after .dream_heap so the non-FFmpeg image retains its dedicated
     arena starting at the DTCM origin. Initialized once from flash by DDC. */
  .rf_ddc_dtcm_tables (NOLOAD) : ALIGN(32) {
    KEEP(*(.rf_ddc_dtcm_tables))
  } > DTCM

  PROVIDE(__dream_heap_start = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
          DEFINED(DREAM_CH32_FFMPEG_LINK)) ?
          ADDR(.dream_heap_fixture) : ADDR(.dream_heap));
  PROVIDE(__dream_heap_end = (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
          DEFINED(DREAM_CH32_FFMPEG_LINK)) ?
          ADDR(.dream_heap_fixture) + SIZEOF(.dream_heap_fixture) :
          ADDR(.dream_heap) + SIZEOF(.dream_heap));

  PROVIDE(_end = ADDR(.dream_heap) + SIZEOF(.dream_heap));
  PROVIDE(end = _end);
  PROVIDE(_heap_end = _end);
  .stack ORIGIN(ITCM) + LENGTH(ITCM) - STACK_BYTES (NOLOAD) : {
    PROVIDE(_susrstack = .);
    . += STACK_BYTES;
    PROVIDE(_eusrstack = .);
  } > ITCM
  ASSERT(SIZEOF(.text) + SIZEOF(.rodata) <= LENGTH(FLASH),
         "V5F Dream + FDK exceeds its 896 KiB flash partition")
  ASSERT(DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
         DEFINED(DREAM_CH32_FFMPEG_LINK) ||
         ADDR(.dream_heap) == ORIGIN(DTCM),
         "V5F DTCM must be dedicated to the Dream arena")
  ASSERT(_end <= ORIGIN(DTCM) + LENGTH(DTCM),
         "V5F DTCM overflow: Dream arena exceeds its bank")
  ASSERT(ADDR(.rf_ddc_dtcm_tables) + SIZEOF(.rf_ddc_dtcm_tables) <=
         ORIGIN(DTCM) + LENGTH(DTCM),
         "V5F DTCM overflow: RF DDC fast tables exceed the bank")
  ASSERT(ADDR(.fdk_fast) + SIZEOF(.fdk_fast) <= ADDR(.stack),
         "V5F ITCM overflow: static/FDK-fast storage overlaps the stack")
  ASSERT(SIZEOF(.data) + SIZEOF(.bss) + SIZEOF(.fdk_fast) +
         SIZEOF(.viterbi_workspace) + SIZEOF(.fdk_bulk) +
         SIZEOF(.fdk_bulk_fixture) + SIZEOF(.ffmpeg_audio_workspace_dtcm) +
         SIZEOF(.dma_buffers) + SIZEOF(.iq_spill) + SIZEOF(.ffmpeg_itcm_tables) +
         SIZEOF(.ffmpeg_bss) +
         SIZEOF(.ffmpeg_sbr_context) + SIZEOF(.ffmpeg_sbr_context_dtcm) +
         SIZEOF(.cdc_out_ring) +
         SIZEOF(.ffmpeg_codec_context_v3_spare) + SIZEOF(.ffmpeg_codec_plan) + SIZEOF(.ffmpeg_frame_spare) +
         SIZEOF(.ffmpeg_pcm_limiter) + SIZEOF(.ffmpeg_codec_context) +
         SIZEOF(.ffmpeg_pcm_output) + SIZEOF(.ffmpeg_codec_plan_dtcm) + SIZEOF(.audio_workspace) +
         SIZEOF(.dream_heap) + SIZEOF(.dream_heap_fixture) +
         SIZEOF(.rf_ddc_dtcm_tables) + SIZEOF(.rf_ddc_shared_tables) +
         SIZEOF(.rf_ddc_split_tables) +
         SIZEOF(.stack) <= (DEFINED(DREAM_CH32_FFMPEG_LINK) ?
                           (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ? 870K : 891K) :
                           (DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ? 640K : 600K)),
         "V5F SRAM budget exceeds image-specific limit")
  /* The standalone spectrum image replaces the live rings with 32 KiB of
     frozen raw samples plus the 1 KiB CDC OUT ring. */
  ASSERT(SIZEOF(.dma_buffers) <= (DEFINED(DREAM_CH32_SPECTRUM_LINK) ? 33K : 32K),
         "RF ADC/IQ/I2S runway exceeds its 32 KiB budget")
  ASSERT(SIZEOF(.ffmpeg_sbr_context) <= LENGTH(V3_SPARE),
         "FFmpeg SBR context exceeds the measured V3F highcode spare")
  ASSERT(DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
         DEFINED(DREAM_CH32_FFMPEG_LINK) ||
         SIZEOF(.audio_workspace) == 32768,
         "bounded stereo PCM transfer bank changed size")
  /* The decoder core currently needs about 491 KiB (82% of the 600 KiB
     budget). Keep a hard 85% interim cap; 75% remains the optimization goal,
     not an assertion that prevents building and measuring the real image. */
  ASSERT(DEFINED(DREAM_CH32_IQ_FIXTURE_LINK) ||
         DEFINED(DREAM_CH32_FFMPEG_LINK) ||
         SIZEOF(.data) + SIZEOF(.bss) + SIZEOF(.fdk_fast) +
         SIZEOF(.viterbi_workspace) + SIZEOF(.fdk_bulk) +
         SIZEOF(.dream_heap) + SIZEOF(.stack) <= 510K,
         "V5F decoder-core SRAM exceeds the 85% interim cap")
}
