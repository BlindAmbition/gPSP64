# Start-up code. libdragon's IPL3 has already set up the console, cleared RDRAM,
# told the PIF that booting is finished, and loaded this program.
    .set noreorder
    .set noat

    .section .boot, "ax"
    .globl _start
_start:
    lui   $8, 0x3000            # CP0 + CP1 usable, interrupts off, normal vectors
    mtc0  $8, $12
    nop
    nop
    nop
    nop
    mtc0  $0, $13               # no pending software interrupts
    nop
    nop

    lui   $9, 0xA400            # boot flags left by IPL3 at the start of DMEM
    lw    $16, 0($9)            # memory size in bytes
    lw    $17, 8($9)            # rom type, tv type, reset type, console type

    lui   $29, %hi(_stack_top)
    addiu $29, $29, %lo(_stack_top)

    lui   $4, %hi(__bss_start)
    addiu $4, $4, %lo(__bss_start)
    lui   $5, %hi(__bss_end)
    addiu $5, $5, %lo(__bss_end)
1:  sltu  $1, $4, $5            # the section is padded to 16 bytes at both ends
    beqz  $1, 2f
    nop
    .set push
    .set mips3
    sd    $0, 0($4)
    sd    $0, 8($4)
    .set pop
    b     1b
    addiu $4, $4, 16
2:
    lui   $8, %hi(boot_memsize)
    sw    $16, %lo(boot_memsize)($8)
    lui   $8, %hi(boot_flags)
    sw    $17, %lo(boot_flags)($8)

    jal   main
    nop
3:  b     3b
    nop

# ---------------------------------------------------------------- exceptions
# exc_stub is copied to the four exception vectors.
    .text
    .globl exc_stub
    .globl exc_stub_end
exc_stub:
    lui   $26, %hi(exc_entry)
    addiu $26, $26, %lo(exc_entry)
    jr    $26
    nop
exc_stub_end:

exc_entry:
    lui   $27, %hi(exc_regs)
    addiu $27, $27, %lo(exc_regs)
    sw    $31, 16($27)
    sw    $29, 20($27)
    sw    $4, 24($27)
    sw    $2, 28($27)
    mfc0  $26, $14              # EPC
    nop
    sw    $26, 0($27)
    mfc0  $26, $13              # cause
    nop
    sw    $26, 4($27)
    mfc0  $26, $8               # bad address
    nop
    sw    $26, 8($27)
    mfc0  $26, $12              # status
    nop
    sw    $26, 12($27)
    lui   $29, %hi(_exc_stack_top)
    addiu $29, $29, %lo(_exc_stack_top)
    jal   exc_screen
    nop
4:  b     4b
    nop

# ---------------------------------------------------------------- caches
# void dcache_wb(void *p, u32 len)      write dirty lines back to RDRAM
# void dcache_wbinv(void *p, u32 len)   write back and drop
# void dcache_inv(void *p, u32 len)     drop without writing back (16-byte aligned ranges only)
# void icache_inv(void *p, u32 len)
    .macro cacheloop name, op, line
    .globl \name
\name:
    blez  $5, 2f
    addu  $5, $4, $5
    li    $8, -\line
    and   $4, $4, $8
1:  .set push
    .set mips3
    cache \op, 0($4)
    .set pop
    addiu $4, $4, \line
    sltu  $8, $4, $5
    bnez  $8, 1b
    nop
2:  jr    $31
    nop
    .endm

    cacheloop dcache_wb,    0x19, 16
    cacheloop dcache_wbinv, 0x15, 16
    cacheloop dcache_inv,   0x11, 16
    cacheloop icache_inv,   0x10, 32

# void dcache_flush_all(void)           write back everything and leave the data cache empty
    .globl dcache_flush_all
dcache_flush_all:
    lui   $4, 0x8000
    addiu $5, $4, 0x2000
1:  .set push
    .set mips3
    cache 0x01, 0($4)
    cache 0x01, 16($4)
    cache 0x01, 32($4)
    cache 0x01, 48($4)
    .set pop
    addiu $4, $4, 64
    bne   $4, $5, 1b
    nop
    jr    $31
    nop

# ---------------------------------------------------------------- memory
# void *memcpy(void *d, const void *s, size_t n)
    .globl memcpy
    .globl memmove
    .balign 32
memcpy:
    move  $2, $4
    sltiu $1, $6, 16
    bnez  $1, .Lbytes
    or    $8, $4, $5
    andi  $1, $8, 7
    bnez  $1, .Lnot8
    nop
    .set push
    .set mips3
1:  sltiu $1, $6, 32            # 8-byte aligned: 32 bytes a turn
    bnez  $1, 2f
    nop
    ld    $8, 0($5)
    ld    $9, 8($5)
    ld    $10, 16($5)
    ld    $11, 24($5)
    sd    $8, 0($4)
    sd    $9, 8($4)
    sd    $10, 16($4)
    sd    $11, 24($4)
    addiu $5, $5, 32
    addiu $6, $6, -32
    b     1b
    addiu $4, $4, 32
2:  sltiu $1, $6, 8
    bnez  $1, .Lbytes
    nop
    ld    $8, 0($5)
    addiu $5, $5, 8
    sd    $8, 0($4)
    addiu $6, $6, -8
    b     2b
    addiu $4, $4, 8
    .set pop
.Lnot8:
    andi  $1, $8, 3
    bnez  $1, .Lbytes
    nop
3:  sltiu $1, $6, 4
    bnez  $1, .Lbytes
    nop
    lw    $8, 0($5)
    addiu $5, $5, 4
    sw    $8, 0($4)
    addiu $6, $6, -4
    b     3b
    addiu $4, $4, 4
.Lbytes:
    beqz  $6, 5f
    nop
4:  lbu   $8, 0($5)
    addiu $5, $5, 1
    sb    $8, 0($4)
    addiu $6, $6, -1
    bnez  $6, 4b
    addiu $4, $4, 1
5:  jr    $31
    nop

memmove:
    sltu  $1, $5, $4            # forward copy is fine unless the target starts inside the source
    beqz  $1, memcpy
    addu  $8, $5, $6
    sltu  $1, $4, $8
    beqz  $1, memcpy
    move  $2, $4
    beqz  $6, 7f
    addu  $4, $4, $6
6:  lbu   $9, -1($8)
    addiu $8, $8, -1
    addiu $4, $4, -1
    addiu $6, $6, -1
    bnez  $6, 6b
    sb    $9, 0($4)
7:  jr    $31
    nop

# void *memset(void *d, int c, size_t n)
    .globl memset
    .balign 32
memset:
    move  $2, $4
    andi  $5, $5, 0xFF
    sll   $8, $5, 8
    or    $5, $5, $8
    sll   $8, $5, 16
    or    $5, $5, $8
1:  andi  $1, $4, 7
    beqz  $1, 2f
    nop
    beqz  $6, 5f
    nop
    sb    $5, 0($4)
    addiu $6, $6, -1
    b     1b
    addiu $4, $4, 1
2:  .set push
    .set mips3
    dsll32 $8, $5, 0
    dsll32 $9, $5, 0
    dsrl32 $9, $9, 0
    or    $8, $8, $9
3:  sltiu $1, $6, 32
    bnez  $1, 4f
    nop
    sd    $8, 0($4)
    sd    $8, 8($4)
    sd    $8, 16($4)
    sd    $8, 24($4)
    addiu $6, $6, -32
    b     3b
    addiu $4, $4, 32
    .set pop
4:  beqz  $6, 5f
    nop
    sb    $5, 0($4)
    addiu $6, $6, -1
    b     4b
    addiu $4, $4, 1
5:  jr    $31
    nop

# ---------------------------------------------------------------- 64-bit division
# The compiler calls these with each 64-bit value split over two registers, high half first.
    .macro join64 hi, lo, tmp
    dsll32 \hi, \hi, 0
    dsll32 \tmp, \lo, 0
    dsrl32 \tmp, \tmp, 0
    or    \hi, \hi, \tmp
    .endm
    .macro split64 src                  # result in $2 (high) and $3 (low)
    dsra32 $2, \src, 0
    sll   $3, \src, 0
    .endm
    .macro div64 name, op, from
    .globl \name
\name:
    .set push
    .set mips3
    join64 $4, $5, $8
    join64 $6, $7, $8
    \op  $0, $4, $6
    nop
    nop
    \from $9
    nop
    nop
    split64 $9
    jr    $31
    nop
    .set pop
    .endm
    div64 __udivdi3, ddivu, mflo
    div64 __umoddi3, ddivu, mfhi
    div64 __divdi3,  ddiv,  mflo
    div64 __moddi3,  ddiv,  mfhi
