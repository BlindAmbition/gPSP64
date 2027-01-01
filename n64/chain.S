# void chain(u32 cart, u32 bytes, u32 entry): another program from the cartridge to 80000400, then into it: the menu starts the
# player like this, and the player the menu. It is copied to the end of memory first, see chain_to() in sys.c. No stack, no
# data: the program that calls it is overwritten.
    .set noreorder
    .set noat
    .text
    .globl chain
    .globl chain_end
chain:
    lui   $8, 0xA460
1:  lw    $9, 16($8)                # PI busy?
    andi  $9, $9, 3
    bnez  $9, 1b
    nop
    ori   $9, $0, 0x400
    sw    $9, 0($8)                 # to
    sw    $4, 4($8)                 # from
    addiu $5, $5, -1
    sw    $5, 12($8)                # go
2:  lw    $9, 16($8)
    andi  $9, $9, 3
    bnez  $9, 2b
    nop
    ori   $9, $0, 2
    sw    $9, 16($8)                # its interrupt
    lui   $8, 0x8000                # nothing of the old program may stay in the caches
    addiu $9, $8, 0x4000
3:  .set push
    .set mips3
    cache 0x00, 0($8)
    .set pop
    addiu $8, $8, 32
    bne   $8, $9, 3b
    nop
    lui   $8, 0x8000
    addiu $9, $8, 0x2000
4:  .set push
    .set mips3
    cache 0x01, 0($8)
    .set pop
    addiu $8, $8, 16
    bne   $8, $9, 4b
    nop
    jr    $6
    nop
chain_end:
