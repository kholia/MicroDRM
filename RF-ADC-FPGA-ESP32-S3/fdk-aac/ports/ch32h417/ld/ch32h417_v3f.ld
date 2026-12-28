ENTRY(_start)

STACK_BYTES = 4K;

MEMORY {
  FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 64K
  RAM   (xrw) : ORIGIN = 0x20178000, LENGTH = 32K
}

SECTIONS {
  .init : { KEEP(*(SORT_NONE(.init))) } > FLASH
  .text : {
    *(.vector)
    KEEP(*(SORT_NONE(.vector_handler)))
    *(.text .text.*)
    *(.rodata .rodata.*)
    *(.srodata .srodata.*)
  } > FLASH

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
    . = ALIGN(8);
    PROVIDE(__global_pointer$ = . + 0x800);
    PROVIDE(_edata = .);
  } > RAM AT > FLASH
  PROVIDE(_data_lma = LOADADDR(.data));

  .bss (NOLOAD) : ALIGN(8) {
    PROVIDE(_sbss = .);
    *(.sbss .sbss.*)
    *(.bss .bss.*)
    *(COMMON)
    PROVIDE(_ebss = .);
  } > RAM
  PROVIDE(_end = _ebss);
  PROVIDE(end = _end);
  PROVIDE(_heap_end = ORIGIN(RAM) + LENGTH(RAM) - STACK_BYTES);

  .stack ORIGIN(RAM) + LENGTH(RAM) - STACK_BYTES (NOLOAD) : {
    PROVIDE(_susrstack = .);
    . += STACK_BYTES;
    PROVIDE(_eusrstack = .);
  } > RAM
  ASSERT(_end <= _heap_end, "V3F bootstrap RAM overflow")
}
