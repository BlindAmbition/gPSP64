    .syntax unified
    .cpu arm7tdmi
    .section .head, "ax", %progbits
    .arm
    .global _start
_start:
    b     start
    .space 156
    .ascii "AFFINE TEST\0"
    .ascii "GAFF00"
    .byte 0x96, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    .space 32
start:
    ldr   sp, =0x03007E00
    ldr   r0, =main
    orr   r0, r0, #1
    bx    r0
    .pool
