ENTRY(_start)
SECTIONS { . = 0x08000000; .text : { *(.head) *(.text .text.*) *(.rodata .rodata.*) *(.data .data.*) . = ALIGN(4); } .bss 0x03000000 (NOLOAD) : { *(.bss .bss.* COMMON) } /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.ARM.attributes) *(.note*) } }
