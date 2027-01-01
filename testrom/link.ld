ENTRY(_start)
SECTIONS
{
    . = 0x08000000;
    .text : { *(.head) *(.text .text.*) *(.rodata .rodata.*) . = ALIGN(4); }
    __iwram_from = .;
    .iwram 0x03000000 : AT(__iwram_from) { __iwram_start = .; *(.iwram .iwram.*) *(.data .data.*) . = ALIGN(4); __iwram_end = .; }
    .bss (NOLOAD) : { __bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(4); __bss_end = .; }
    .ewram 0x02000000 (NOLOAD) : { *(.ewram) }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.ARM.attributes) *(.note*) }
}
