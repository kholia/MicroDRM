MEMORY {
    FLASH : ORIGIN = 0x10000000, LENGTH = 16M - 8K
    RAM   : ORIGIN = 0x20000000, LENGTH = 520K
    CODEC_PSRAM : ORIGIN = 0x1d000000, LENGTH = 128K
}

SECTIONS {
    .start_block : ALIGN(4) { KEEP(*(.start_block)); } > FLASH
} INSERT AFTER .vector_table;
_stext = ALIGN(ADDR(.start_block) + SIZEOF(.start_block), 8);
ASSERT(SIZEOF(.vector_table) + SIZEOF(.start_block) <= 4096, "Boot header exceeds ROM search area");

SECTIONS {
    .capture_dma ORIGIN(RAM) (NOLOAD) : { KEEP(*(.capture_dma)); } > RAM
} INSERT BEFORE .data;

SECTIONS {
    .mw_codec_psram (NOLOAD) : ALIGN(16) {
        __mw_codec_psram_start = .;
        *(.mw_codec_psram.*);
        __mw_codec_psram_end = .;
    } > CODEC_PSRAM
} INSERT AFTER .uninit;
__mw_codec_psram_limit = ORIGIN(CODEC_PSRAM) + LENGTH(CODEC_PSRAM);

_stack_end = _stack_start - __core0_stack_size;
__decoder_workspace_start = ALIGN(__euninit, 8);
__decoder_workspace_end = _stack_end;
ASSERT(__decoder_workspace_start <= __decoder_workspace_end, "Core 0 stack overlaps static data");
ASSERT(__decoder_workspace_end - __decoder_workspace_start >= __workspace_min, "Insufficient decoder SRAM");
