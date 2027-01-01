OUTPUT_ARCH(mips)
ENTRY(panel_start)
SECTIONS
{
    . = PANEL_AT;                       /* where the player has its drawing lists: gfx_list in player.elf */
    .text : { *(.text.panel_start) *(.text .text.*) }
    . = ALIGN(16);
    .data : { *(.rodata .rodata.*) *(.data .data.*) *(.sdata .sdata.*) *(.bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(16); }
    ASSERT(. <= PANEL_AT + PANEL_ROOM, "the settings are too big")
    /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.comment) *(.pdr) *(.note*) *(.gnu*) *(.eh_frame*) }
}
