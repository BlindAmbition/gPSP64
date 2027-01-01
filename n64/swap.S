# void swap_words(void *p, u32 bytes): turns every 32-bit word round, for games that nobody has prepared (GBA_FLAG_RAW).
# p on a 16-byte boundary, bytes a multiple of 16. The bytes come from the cartridge, so they are not in the cache yet.
    .set noreorder
    .set noat
    .set mips3
    .text
    .globl swap_words
    .balign 32
swap_words:
    addu   $5, $4, $5
    lui    $8, 0x00FF
    ori    $8, $8, 0x00FF           # 00FF00FF
    dsll32 $9, $8, 0
    or     $8, $8, $9               # 00FF00FF00FF00FF
    ori    $9, $0, 0xFFFF
    dsll32 $10, $9, 0
    or     $9, $9, $10              # 0000FFFF0000FFFF
1:  ld     $10, 0($4)
    ld     $11, 8($4)
    dsrl   $12, $10, 8
    and    $10, $10, $8
    and    $12, $12, $8
    dsll   $10, $10, 8
    or     $10, $10, $12            # halves with their bytes turned round
    dsrl   $13, $11, 8
    and    $11, $11, $8
    and    $13, $13, $8
    dsll   $11, $11, 8
    or     $11, $11, $13
    dsrl   $12, $10, 16
    and    $10, $10, $9
    and    $12, $12, $9
    dsll   $10, $10, 16
    or     $10, $10, $12            # words with their halves turned round
    dsrl   $13, $11, 16
    and    $11, $11, $9
    and    $13, $13, $9
    dsll   $11, $11, 16
    or     $11, $11, $13
    sd     $10, 0($4)
    sd     $11, 8($4)
    addiu  $4, $4, 16
    bne    $4, $5, 1b
    nop
    jr     $31
    nop
