ENTRY(_start)

/* DRM stereo FDK heap: 9 KiB DTCM + 190 KiB shared SRAM = 199 KiB. */
FDK_FAST_BYTES = 9K;
FDK_BULK_BYTES = 190K;
STACK_BYTES = 16K;

MEMORY {
  FLASH  (rx)  : ORIGIN = 0x00010000, LENGTH = 480K
  ITCM   (xrw) : ORIGIN = 0x200A0000, LENGTH = 128K
  DTCM   (xrw) : ORIGIN = 0x200C0400, LENGTH = 255K
  SHARED (xrw) : ORIGIN = 0x20100000, LENGTH = 512K
}

SECTIONS {
  .init : {
    KEEP(*(SORT_NONE(.init)))
  } > FLASH

  .text : {
    *(.text .text.*)
    *(.gnu.linkonce.t.*)
    KEEP(*(SORT_NONE(.fini)))
  } > FLASH

  .rodata : {
    *(.rodata .rodata.*)
    *(.srodata .srodata.*)
    *(.gnu.linkonce.r.*)
  } > FLASH

  .preinit_array : {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } > FLASH
  .init_array : {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    PROVIDE_HIDDEN(__init_array_end = .);
  } > FLASH
  .fini_array : {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
    KEEP(*(.fini_array))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } > FLASH

  /* Compatibility symbols consumed by the EVT V5F startup. */
  .loadcode_symbols : {
    PROVIDE(_loadcode_lma = .);
    PROVIDE(_loadcode_vma_start = .);
    PROVIDE(_loadcode_vma_end = .);
    PROVIDE(_highcode_lma = .);
    PROVIDE(_highcode_vma_start = .);
    PROVIDE(_highcode_vma_end = .);
    PROVIDE(_highcode_lma1 = .);
    PROVIDE(_highcode_vma_start1 = .);
    PROVIDE(_highcode_vma_end1 = .);
  } > FLASH

  .data : ALIGN(8) {
    PROVIDE(_data_vma = .);
    *(.data .data.*)
    *(.sdata .sdata.*)
    *(.gnu.linkonce.d.*)
    . = ALIGN(8);
    PROVIDE(__global_pointer$ = . + 0x800);
    PROVIDE(_edata = .);
  } > DTCM AT > FLASH
  PROVIDE(_data_lma = LOADADDR(.data));

  .bss (NOLOAD) : ALIGN(8) {
    PROVIDE(_sbss = .);
    *(.sbss .sbss.*)
    *(.bss .bss.*)
    *(COMMON)
    . = ALIGN(8);
    PROVIDE(_ebss = .);
  } > DTCM

  .fdk_fast (NOLOAD) : ALIGN(8) {
    PROVIDE(__fdk_fast_start = .);
    . += FDK_FAST_BYTES;
    PROVIDE(__fdk_fast_end = .);
  } > DTCM

  .fdk_bulk (NOLOAD) : ALIGN(8) {
    PROVIDE(__fdk_bulk_start = .);
    . += FDK_BULK_BYTES;
    PROVIDE(__fdk_bulk_end = .);
  } > SHARED

  PROVIDE(_end = ADDR(.fdk_fast) + SIZEOF(.fdk_fast));
  PROVIDE(end = _end);
  PROVIDE(_heap_end = ORIGIN(DTCM) + LENGTH(DTCM) - STACK_BYTES);

  .stack ORIGIN(DTCM) + LENGTH(DTCM) - STACK_BYTES (NOLOAD) : {
    PROVIDE(_susrstack = .);
    . += STACK_BYTES;
    PROVIDE(_eusrstack = .);
  } > DTCM

  ASSERT(SIZEOF(.text) + SIZEOF(.rodata) <= LENGTH(FLASH),
         "V5F FDK image exceeds its 480 KiB flash partition")
  ASSERT(_end <= _heap_end,
         "V5F DTCM overflow: static data, FDK fast pool, and stack overlap")
  ASSERT(SIZEOF(.fdk_bulk) == FDK_BULK_BYTES,
         "FDK shared-SRAM pool has the wrong size")
}
