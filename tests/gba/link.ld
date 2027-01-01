ENTRY(_start)
SECTIONS
{
    . = 0x08000000;
    .text : { *(.head) *(.text .text.*) *(.rodata .rodata.*) . = ALIGN(4); }
    __data_from = .;
    .data 0x03006000 : AT(__data_from) { __data_start = .; *(.data .data.*) . = ALIGN(4); __data_end = .; }
    .bss (NOLOAD) : { __bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(4); __bss_end = .; }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.ARM.attributes) *(.note*) }
}
