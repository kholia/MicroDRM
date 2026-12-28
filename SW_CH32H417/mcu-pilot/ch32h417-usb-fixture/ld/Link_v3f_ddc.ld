/* V3F DDC link, using the SDK-native RAM_CODE bank. Lower 13.25 KiB holds
 * executable code, followed by 4 KiB CPU data, 8 KiB IQ ring and 256 B
 * control/ISR work. V5F codec plans use 0x20106600..0x20107600. A 2 KiB
 * stack ends at 0x20107e00; the remaining 33280 B belongs
 * to the V5F AAC context. Read-only tables stay in V3F flash. The 3200 B
 * ADC DMA buffer lives at 0x20110100 in the reserved SHARED prefix because
 * DMA cannot access RAM_CODE. Both linkers assert the ownership bounds. */

ENTRY(_start)

__stack_size = 2048;
PROVIDE(_stack_size = __stack_size);

MEMORY
{
  FLASH     (rx)  : ORIGIN = 0x00000000, LENGTH = 64K
  RAM_CODE  (xrw) : ORIGIN = 0x20100000, LENGTH = 0x3500
  RAM_LOAD  (xrw) : ORIGIN = 0x20110000, LENGTH = 256
  ADC_DMA   (xrw) : ORIGIN = 0x20110100, LENGTH = 0xF00
  DDC_DATA  (xrw) : ORIGIN = 0x20103500, LENGTH = 0x1000
  RING      (xrw) : ORIGIN = 0x20104500, LENGTH = 8K
  CONTROL   (xrw) : ORIGIN = 0x20106500, LENGTH = 128
  ISR_WORK  (xrw) : ORIGIN = 0x20106580, LENGTH = 128
  STACK     (xrw) : ORIGIN = 0x20107600, LENGTH = 2K
}

SECTIONS
{
  .init :
  {
    . = ALIGN(4);
    KEEP(*(SORT_NONE(.init)))
    . = ALIGN(4);
  } >FLASH AT>FLASH

  .loadcodelalign :
  {
    . = ALIGN(4);
    PROVIDE(_loadcode_lma = .);
  } >FLASH AT>FLASH

  .loadcode :
  {
    . = ALIGN(4);
    PROVIDE(_loadcode_vma_start = .);
    *(.load);
    . = ALIGN(4);
    PROVIDE(_loadcode_vma_end = .);
  } >RAM_LOAD AT>FLASH

  .highcodelalign :
  {
    . = ALIGN(4);
    PROVIDE(_highcode_lma = .);
  } >FLASH AT>FLASH

  .highcode :
  {
    . = ALIGN(4);
    PROVIDE(_highcode_vma_start = .);
    *(.vector);
    KEEP(*(SORT_NONE(.vector_handler)))
    *(.text)
    *(.text.*)
    *(.gnu.linkonce.t.*)
    *(.glue_7)
    *(.glue_7t)
    . = ALIGN(4);
    PROVIDE(_highcode_vma_end = .);
  } >RAM_CODE AT>FLASH

  .text :
  {
    . = ALIGN(4);
    KEEP(*(SORT_NONE(.handle_reset)))
    . = ALIGN(4);
  } >FLASH AT>FLASH

  /* Read-only data stays in zero-wait flash; no RAM copy. */
  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    *(.srodata.cst16)
    *(.srodata.cst8)
    *(.srodata.cst4)
    *(.srodata.cst2)
    *(.srodata .srodata.*)
    *(.gnu.linkonce.r.*)
    . = ALIGN(4);
  } >FLASH AT>FLASH

  .highcodelalign1 :
  {
    . = ALIGN(4);
    PROVIDE(_highcode_lma1 = .);
  } >FLASH AT>FLASH

  .fini :
  {
    . = ALIGN(4);
    PROVIDE(_highcode_vma_start1 = .);
    KEEP(*(SORT_NONE(.fini)))
    . = ALIGN(4);
    PROVIDE(_highcode_vma_end1 = .);
  } >RAM_CODE AT>FLASH

  .preinit_array :
  {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } >RAM_CODE AT>FLASH

  .init_array :
  {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
    KEEP(*(.init_array EXCLUDE_FILE (*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o) .ctors))
    PROVIDE_HIDDEN(__init_array_end = .);
  } >RAM_CODE AT>FLASH

  .fini_array :
  {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
    KEEP(*(.fini_array EXCLUDE_FILE (*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o) .dtors))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } >RAM_CODE AT>FLASH

  .ctors :
  {
    KEEP(*crtbegin.o(.ctors))
    KEEP(*crtbegin?.o(.ctors))
    KEEP(*(EXCLUDE_FILE (*crtend.o *crtend?.o) .ctors))
    KEEP(*(SORT(.ctors.*)))
    KEEP(*(.ctors))
  } >RAM_CODE AT>FLASH

  .dtors :
  {
    KEEP(*crtbegin.o(.dtors))
    KEEP(*crtbegin?.o(.dtors))
    KEEP(*(EXCLUDE_FILE (*crtend.o *crtend?.o) .dtors))
    KEEP(*(SORT(.dtors.*)))
    KEEP(*(.dtors))
    . = ALIGN(4);
  } >RAM_CODE AT>FLASH

  .dalign :
  {
    . = ALIGN(4);
    PROVIDE(_data_vma = .);
  } >DDC_DATA AT>FLASH

  .dlalign :
  {
    . = ALIGN(4);
    PROVIDE(_data_lma = .);
  } >FLASH AT>FLASH

  .data :
  {
    . = ALIGN(4);
    *(.data .data.*)
    *(.gnu.linkonce.d.*)
    . = ALIGN(8);
    PROVIDE(__global_pointer$ = . + 0x800);
    *(.sdata .sdata.*)
    *(.gnu.linkonce.s.*)
    . = ALIGN(4);
    PROVIDE(_edata = .);
  } >DDC_DATA AT>FLASH

  /* Scratch is written completely by the DDC before use; start_capture
     resets last_irq_start, and calibration initializes its breadcrumb. */
  .isr_work (NOLOAD) : ALIGN(16) {
    *(.bss.isr_scratch .sbss.isr_scratch)
    *(.bss.last_irq_start .sbss.last_irq_start)
    *(.bss.dream_v3_adc_calibration_code .sbss.dream_v3_adc_calibration_code)
  } >ISR_WORK
  ASSERT(SIZEOF(.isr_work) <= LENGTH(ISR_WORK), "V3F ISR work overflows control tail")
  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    PROVIDE(_sbss = .);
    *(.sbss*)
    *(.gnu.linkonce.sb.*)
    *(.bss*)
    *(.v3_ddc_tables)
    *(.gnu.linkonce.b.*)
    *(COMMON*)
    . = ALIGN(4);
    PROVIDE(_ebss = .);
  } >DDC_DATA

  PROVIDE(_end = _ebss);
  PROVIDE(end = .);

  .adc_dma (NOLOAD) : ALIGN(32) {
    KEEP(*(.v3_adc_dma))
  } >ADC_DMA
  .iq_ring (NOLOAD) : { . += LENGTH(RING); } >RING
  .control (NOLOAD) : { . += LENGTH(CONTROL); } >CONTROL

  ASSERT(_highcode_vma_end <= ORIGIN(RAM_CODE) + LENGTH(RAM_CODE),
         "V3F DDC code overflows native RAM_CODE")
  ASSERT(_ebss <= ORIGIN(DDC_DATA) + LENGTH(DDC_DATA),
         "V3F DDC data overflows the SHARED carve")
  ASSERT(_highcode_vma_end <= ORIGIN(DDC_DATA),
         "V3F DDC code collides with the data carve")

  .stack ORIGIN(STACK) (NOLOAD) :
  {
    PROVIDE(_heap_end = .);
    . = ALIGN(4);
    PROVIDE(_susrstack = .);
    . = . + __stack_size;
    PROVIDE(_eusrstack = .);
  } >STACK
  ASSERT(_eusrstack == 0x20107E00, "V3F stack overlaps V5F AAC context")
  ASSERT(SIZEOF(.adc_dma) == 3200, "V3F ADC double-buffer contract changed")
}
