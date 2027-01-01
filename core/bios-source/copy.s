@ CpuSet and CpuFastSet for the free BIOS, instead of the ones in softwareinterrupts.c (tools/patch_bios.py puts them in).
@ swi 0xF1 hands the work to the emulator (native_copy in gba_memory.c): r0 source, r1 destination, r2 mode, r3 how many
@ units are left. It does as many as fit until something else is due, so interrupts still come in time.
@ r2: bit 24 fill, bit 26 words, bit 25 as fast as CpuFastSet. r12: 0 if it could not do any (I/O registers for example).
        .syntax unified
        .arm
        .section .cpuset, "ax"
cpuset:
        tst     r0, #0x0E000000
        bxeq    lr                              @ not from the BIOS
        mov     r3, r2, lsl #11
        mov     r3, r3, lsr #9
        bic     r3, r3, #0x00E00000
        add     r3, r3, r0
        tst     r3, #0x0E000000
        bxeq    lr
        mov     r3, r2, lsl #11
        mov     r3, r3, lsr #11
        bic     r2, r2, #0x02000000
        tst     r2, #0x04000000
        bicne   r0, r0, #3
        bicne   r1, r1, #3
1:      cmp     r3, #0
        bxeq    lr
        swi     0xF10000
        cmp     r12, #0
        bne     1b
        tst     r2, #0x04000000                 @ one the plain way
        ldrheq  r12, [r0]
        ldrne   r12, [r0]
        strheq  r12, [r1], #2
        strne   r12, [r1], #4
        tst     r2, #0x01000000
        bne     2f
        tst     r2, #0x04000000
        addeq   r0, r0, #2
        addne   r0, r0, #4
2:      sub     r3, r3, #1
        b       1b

        .section .fastset, "ax"
fastset:
        tst     r0, #0x0E000000
        bxeq    lr
        mov     r3, r2, lsl #11
        mov     r3, r3, lsr #9
        bic     r3, r3, #0x00E00000
        add     r3, r3, r0
        tst     r3, #0x0E000000
        bxeq    lr
        bic     r0, r0, #3
        bic     r1, r1, #3
        mov     r3, r2, lsl #11
        mov     r3, r3, lsr #11
        add     r3, r3, #7                      @ always eight at a time
        bic     r3, r3, #7
        orr     r2, r2, #0x06000000
1:      cmp     r3, #0
        bxeq    lr
        swi     0xF10000
        cmp     r12, #0
        bne     1b
        ldr     r12, [r0]
        tst     r2, #0x01000000
        addeq   r0, r0, #4
        str     r12, [r1], #4
        sub     r3, r3, #1
        b       1b
