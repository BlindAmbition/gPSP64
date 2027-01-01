@ Start-up, interrupt handler, sound mixer and self-changing code for the test program.
    .syntax unified
    .cpu arm7tdmi

@ ---------------------------------------------------------------- header
    .section .head, "ax", %progbits
    .arm
    .global _start
_start:
    b     start
    .space 156                      @ the logo a real GBA would ask for; left empty
    .ascii "GPSP64 TEST\0"          @ title
    .ascii "GTST00"
    .byte 0x96, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    .space 32                       @ 0xC0: the clock's port shows up in here

start:
    mov   r0, #0x12
    msr   cpsr_c, r0
    ldr   sp, =0x03007FA0
    mov   r0, #0x1F
    msr   cpsr_c, r0
    ldr   sp, =0x03007E00
    ldr   r0, =__iwram_from
    ldr   r1, =__iwram_start
    ldr   r2, =__iwram_end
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
    ldr   r0, =irq_main
    ldr   r1, =0x03007FFC
    str   r0, [r1]
    ldr   r0, =main
    mov   lr, pc
    bx    r0
    b     .
    .pool

@ ---------------------------------------------------------------- division through the BIOS
    .section .text.div, "ax", %progbits
    .thumb
    .balign 4
    .global __aeabi_uidiv
    .global __aeabi_uidivmod
    .thumb_func
__aeabi_uidiv:
    .thumb_func
__aeabi_uidivmod:
    swi   6
    bx    lr

@ ---------------------------------------------------------------- interrupts, in the usual way: from IWRAM, handlers in ROM
    .section .iwram, "ax", %progbits
    .arm
    .global irq_main
irq_main:
    mov   r3, #0x04000000
    add   r3, r3, #0x200
    ldr   r2, [r3]
    and   r0, r2, r2, lsr #16
    strh  r0, [r3, #2]
    ldr   r1, =0x03007FF8
    ldrh  r2, [r1]
    orr   r2, r2, r0
    strh  r2, [r1]
    ldr   r1, =irq_table
    mov   r2, #0
1:  tst   r0, #1
    bne   2f
    movs  r0, r0, lsr #1
    add   r2, r2, #1
    bne   1b
    bx    lr
2:  ldr   r1, [r1, r2, lsl #2]
    cmp   r1, #0
    bxeq  lr
    mrs   r2, spsr
    stmfd sp!, {r2, lr}
    msr   cpsr_c, #0x1F             @ system mode, interrupts allowed
    stmfd sp!, {lr}
    adr   lr, 3f
    bx    r1
3:  ldmfd sp!, {lr}
    msr   cpsr_c, #0x92
    ldmfd sp!, {r2, lr}
    msr   spsr_cxsf, r2
    bx    lr
    .pool

@ ---------------------------------------------------------------- one sound channel, 8 bit stereo, with interpolation
@ u32 mix_channel(struct channel *c, s8 *left (right 1584 bytes on), u32 samples (a multiple of 4))
@ struct channel { const s8 *data; u32 pos (14 bit fraction), step, length, loop; u8 left, right; }
    .global mix_channel
mix_channel:
    stmfd sp!, {r4-r11, lr}
    ldmia r0, {r3-r7}               @ data, pos, step, length, loop
    ldrb  r8, [r0, #20]
    ldrb  r9, [r0, #21]
    add   r1, r1, #0
    str   r0, [sp, #-4]!
1:  add   r10, r3, r4, lsr #14
    ldrsb r11, [r10]
    ldrsb r10, [r10, #1]
    mov   r12, r4, lsl #18
    mov   r12, r12, lsr #18         @ the fraction
    sub   r10, r10, r11
    mul   lr, r10, r12
    add   r11, r11, lr, asr #14
    mul   r10, r11, r8
    ldrsb r12, [r1, #0]
    add   r12, r12, r10, asr #8
    strb  r12, [r1]
    mul   r10, r11, r9
    add   lr, r1, #1584
    ldrsb r12, [lr]
    add   r12, r12, r10, asr #8
    strb  r12, [lr]
    add   r1, r1, #1
    add   r4, r4, r5
    cmp   r4, r6
    subhs r4, r4, r7
    subs  r2, r2, #1
    bne   1b
    ldr   r0, [sp], #4
    str   r4, [r0, #4]
    ldmfd sp!, {r4-r11, lr}
    bx    lr

@ ---------------------------------------------------------------- code that changes itself
@ All of it can be copied elsewhere. Each takes a count in r0 and returns a sum.
    .section .rodata.selfmod, "a", %progbits
    .global selfmod_code
    .global selfmod_code_end
    .balign 16
selfmod_code:
    b     ahead
    b     behind
    b     block4
    b     thumbs
    b     copier

@ changes an instruction a little further on, each time round
ahead:
    mov   r1, #0
    mov   r2, #0
1:  ldr   r12, [pc, #(3f - . - 8)]
    and   r3, r2, #255
    orr   r12, r12, r3
    adr   r3, 2f
    str   r12, [r3]
    mov   r12, r12
    mov   r12, r12
    mov   r12, r12
2:  add   r1, r1, #0
    add   r2, r2, #1
    cmp   r2, r0
    blt   1b
    mov   r0, r1
    bx    lr
3:  .word 0xE2811000                @ add r1, r1, #0

@ changes an instruction it has just run, for the next time round; four values that keep coming back
behind:
    mov   r1, #0
    mov   r2, #0
    ldr   r12, [pc, #(3f - . - 8)]
1:  add   r1, r1, #1
    and   r3, r2, #3
    add   r3, r3, r3, lsl #2        @ 0 5 10 15
    orr   r3, r12, r3
    str   r3, [pc, #(1b - . - 8)]
    add   r2, r2, #1
    cmp   r2, r0
    blt   1b
    mov   r0, r1
    orr   r3, r12, #1
    str   r3, [pc, #(1b - . - 8)]
    bx    lr
3:  .word 0xE2811000

@ writes four instructions at once
block4:
    stmfd sp!, {r4-r9, lr}
    mov   r1, #0
    mov   r2, #0
1:  tst   r2, #1
    adreq r3, 4f
    adrne r3, 5f
    ldmia r3, {r4-r7}
    adr   r12, 2f
    stmia r12, {r4-r7}
    mov   r8, r8
    mov   r8, r8
    mov   r8, r8
2:  .word 0, 0, 0, 0
    add   r2, r2, #1
    cmp   r2, r0
    blt   1b
    mov   r0, r1
    ldmfd sp!, {r4-r9, lr}
    bx    lr
4:  add   r1, r1, #1
    add   r1, r1, r1, lsl #1
    eor   r1, r1, #0x55
    mov   r8, r8
5:  add   r1, r1, #7
    eor   r1, r1, r1, lsr #3
    mov   r8, r8
    sub   r1, r1, r2

@ the same idea as "ahead" in Thumb, with a halfword store
thumbs:
    stmfd sp!, {r4-r6, lr}
    adr   r3, 1f + 1
    mov   lr, pc
    bx    r3
    ldmfd sp!, {r4-r6, lr}
    bx    lr
    .thumb
    .balign 4
1:  movs  r1, #0
    movs  r2, #0
    adr   r3, 4f
    ldr   r4, 5f
2:  lsls  r5, r2, #26
    lsrs  r5, r5, #26
    adds  r5, r5, r4
    strh  r5, [r3]
    mov   r8, r8
    mov   r8, r8
    b     4f
    .balign 4
4:  adds  r1, #0
    mov   r8, r8
    adds  r2, #1
    cmp   r2, r0
    blt   2b
    adds  r0, r1, #0
    bx    lr
    .balign 4
5:  .word 0x3100                    @ adds r1, #0
    .arm

@ copies one of two little routines to the space at the end, and calls it
copier:
    stmfd sp!, {r4-r9, lr}
    mov   r4, r0
    mov   r5, #0
    mov   r6, #0
1:  tst   r6, #1
    adreq r0, 7f
    adrne r0, 8f
    adr   r1, 9f
    ldmia r0, {r2, r3, r12}
    str   r2, [r1]
    str   r3, [r1, #4]
    str   r12, [r1, #8]
    mov   r0, r5
    mov   lr, pc
    bx    r1
    mov   r5, r0
    add   r6, r6, #1
    cmp   r6, r4
    blt   1b
    mov   r0, r5
    ldmfd sp!, {r4-r9, lr}
    bx    lr
7:  add   r0, r0, #3
    eor   r0, r0, r0, lsl #5
    bx    lr
8:  sub   r0, r0, r0, lsr #2
    add   r0, r0, r6
    bx    lr
9:  .word 0, 0, 0
    .balign 16
selfmod_code_end:

@ ---------------------------------------------------------------- two routines to swap, and a way to them from RAM
    .global swap_a
    .global swap_b
    .global via
    .balign 16
swap_a:                             @ 32 bytes each
    add   r0, r0, r0, lsl #3
    add   r0, r0, #11
    bx    lr
    .space 20
swap_b:
    eor   r0, r0, r0, lsr #7
    sub   r0, r0, #5
    bx    lr
    .space 20
via:                                @ via(x, routine)
    stmfd sp!, {r4, lr}
    mov   lr, pc
    bx    r1
    ldmfd sp!, {r4, lr}
    bx    lr
    .space 12
