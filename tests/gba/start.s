    .syntax unified
    .section .head, "ax", %progbits
    .arm
    .global _start
_start:
    b     start
    .space 156
    .ascii "GPSP COPIES\0"
    .ascii "GTSC00"
    .byte 0x96, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    .space 32
start:
    mov   r0, #0x12
    msr   cpsr_c, r0
    ldr   sp, =0x03007FA0
    mov   r0, #0x1F
    msr   cpsr_c, r0
    ldr   sp, =0x03007E00
    ldr   r0, =__data_from
    ldr   r1, =__data_start
    ldr   r2, =__data_end
1:  cmp   r1, r2
    ldrlo r3, [r0], #4
    strlo r3, [r1], #4
    blo   1b
    ldr   r1, =__bss_start
    ldr   r2, =__bss_end
    mov   r3, #0
2:  cmp   r1, r2
    strlo r3, [r1], #4
    blo   2b
    ldr   r0, =main
    mov   lr, pc
    bx    r0
    b     .
    .pool
    .section .text.div, "ax", %progbits
    .thumb
    .balign 4
    .global __aeabi_uidiv
    .global __aeabi_uidivmod
    .thumb_func
__aeabi_uidiv:
    .thumb_func
__aeabi_uidivmod:
    push  {r3}
    swi   6
    pop   {r3}
    bx    lr
    .section .text.irq, "ax", %progbits
    .arm
    .global irq_main
irq_main:                           @ the BIOS comes here in ARM state
    ldr   r0, =irq_handler
    bx    r0
    .pool
