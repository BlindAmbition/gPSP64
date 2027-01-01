OUTPUT_ARCH(mips)
ENTRY(_start)
SECTIONS
{
    . = 0x80000400;
    .text : { *crt0.o(.boot) *(.text .text.*) }
    . = ALIGN(16);
    .data : { *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.*) }
    . = ALIGN(16);
    __image_end = .;
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
        . += 0x1000; _exc_stack_top = .;
        . += 0x10000; _stack_top = .;
        . = ALIGN(4096); _end = .;
    }
    /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.comment) *(.pdr) *(.note*) *(.gnu*) *(.eh_frame*) }
}
