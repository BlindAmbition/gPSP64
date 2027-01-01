# GBA addresses as N64 virtual addresses: exception vectors and TLB access.
# See core/mips/fastmem.c for the whole story.
    .set noreorder
    .set noat
    .set mips3
    .text

# ---------------------------------------------------------------- copied to 0x80000000 (at most 32 instructions)
# A mapped address that is not in the TLB. tlb_pages has one word per 32 KB of address space, ready to go
# into EntryLo0; the second 16 KB follow the first in memory. Zero: not plain memory.
    .globl vec_refill
    .globl vec_refill_end
vec_refill:
    mfc0  $26, $8                   # the address
    nop
    srl   $27, $26, 29
    bnez  $27, 1f                   # nothing of ours lives up there
    srl   $26, $26, 15
    sll   $27, $26, 15
    mtc0  $27, $10                  # EntryHi: start of the 32 KB
    sll   $26, $26, 2
    lui   $27, %hi(tlb_pages)
    addu  $26, $26, $27
    lw    $26, %lo(tlb_pages)($26)
    nop
    beqz  $26, 1f
    nop
    mtc0  $26, $2                   # EntryLo0
    addiu $26, $26, 0x100
    mtc0  $26, $3                   # EntryLo1
    nop
    nop
    tlbwr
    nop
    nop
    nop
    nop
    eret
1:  lui   $26, %hi(rom_refill)
    addiu $26, $26, %lo(rom_refill)
    jr    $26
    nop
vec_refill_end:

# ---------------------------------------------------------------- copied to 0x80000180
# "break n" stands where a memory instruction was that turned out not to touch plain memory:
# carry on at word n of the translation caches, where a call to the right routine is waiting.
    .globl vec_general
    .globl vec_general_end
vec_general:
    mfc0  $26, $13
    nop
    andi  $26, $26, 0x7C
    addiu $26, $26, -36             # 9: breakpoint
    bnez  $26, 1f
    mfc0  $26, $14
    lui   $27, %hi(rom_translation_cache)
    addiu $27, $27, %lo(rom_translation_cache)
    lw    $26, 0($26)
    nop
    srl   $26, $26, 6
    sll   $26, $26, 2
    addu  $26, $26, $27
    mtc0  $26, $14
    nop
    nop
    nop
    eret
1:  lui   $26, %hi(exc_other)
    addiu $26, $26, %lo(exc_other)
    jr    $26
    nop
vec_general_end:

# ---------------------------------------------------------------- the video chip's interrupt, before the first line of a field
# This is the moment when N64 games change to another picture. See video_irq in sys.c. Anything else goes on to exc_fault.
    .globl exc_other
exc_other:
    mfc0  $26, $13
    nop
    andi  $26, $26, 0x807C          # an interrupt, but not from the CPU's timer?
    bnez  $26, exc_fault
    lui   $26, 0xA430
    lw    $26, 8($26)               # MI_INTR
    nop
    andi  $26, $26, 8
    beqz  $26, 3f
    lui   $26, 0xA440
    sw    $0, 0x10($26)             # seen
    lui   $27, %hi(video_irq)
    lw    $26, %lo(video_irq)($27)
    nop
    addiu $26, $26, 1
    sw    $26, %lo(video_irq)($27)
    mfc0  $26, $9
    nop
    sw    $26, %lo(video_irq+4)($27)
    lui   $26, 0xA440
    lw    $26, 0x10($26)            # which half line? Too late (after a long wait in mem_fault): in the next field
    nop
    sltiu $26, $26, 25
    beqz  $26, 3f
    lw    $26, %lo(video_irq+8)($27)
    beqz  $26, 2f                   # no other picture
    lw    $26, %lo(video_irq)($27)
    lw    $27, %lo(video_irq+12)($27)
    nop
    subu  $26, $26, $27
    bltz  $26, 2f                   # not yet
    lui   $27, %hi(video_irq)
    lw    $26, %lo(video_irq+8)($27)
    sw    $0, %lo(video_irq+8)($27)
    sw    $26, %lo(video_irq+16)($27)
2:  lui   $27, %hi(video_irq)
    lw    $26, %lo(video_irq+16)($27)
    lui   $27, 0xA440
    sw    $26, 4($27)               # VI_ORIGIN
# The RDP is done with a picture. Only the time is noted, for the figures. What it says stays up until somebody has waited for it, so from
# here on nobody is told: rdp_interrupt_clear() turns that on again.
3:  lui   $26, 0xA430
    lw    $27, 8($26)
    lw    $26, 12($26)
    nop
    and   $27, $27, $26
    andi  $27, $27, 0x20
    beqz  $27, 4f
    lui   $26, 0xA430
    li    $27, 0x400
    sw    $27, 12($26)              # MI_MASK
    mfc0  $27, $9
    lui   $26, %hi(video_irq)
    sw    $27, %lo(video_irq+20)($26)
# The sound chip has begun with its second buffer, so it takes another one. See audio.c.
4:  lui   $26, 0xA430
    lw    $26, 8($26)
    nop
    andi  $26, $26, 4
    beqz  $26, 5f
    lui   $26, 0xA450
    sw    $0, 12($26)               # seen
    lw    $27, 12($26)
    nop
    bltz  $27, 5f                   # no room after all
    lui   $27, %hi(audio_irq)
    lw    $27, %lo(audio_irq)($27)
    nop
    beqz  $27, 5f                   # nothing there
    nop
    sw    $27, 0($26)               # AI_DRAM_ADDR
    lui   $27, %hi(audio_irq)
    lw    $27, %lo(audio_irq+4)($27)
    nop
    sw    $27, 4($26)               # AI_LEN
    lui   $26, %hi(audio_irq)
    sw    $0, %lo(audio_irq)($26)
    sw    $27, %lo(audio_irq+8)($26)
5:  nop
    eret

# ---------------------------------------------------------------- the refill handler goes on: 8 KB from the cartridge?
# rom_tlb has two words for each 8 KB, for EntryLo0 and EntryLo1. Zero: they are not in memory.
    .globl rom_refill
rom_refill:
    mfc0  $26, $8                   # the address
    nop
    srl   $27, $26, 24
    addiu $27, $27, -8
    sltiu $27, $27, 5
    beqz  $27, exc_fault            # neither in 0x08000000 nor up to 0x0CFFFFFF
    srl   $26, $26, 13
    sll   $27, $26, 13
    mtc0  $27, $10                  # EntryHi
    andi  $26, $26, 0xFFF
    sll   $26, $26, 3
    lui   $27, %hi(rom_tlb)
    addu  $27, $27, $26
    lw    $26, %lo(rom_tlb)($27)
    lw    $27, %lo(rom_tlb+4)($27)
    beqz  $26, exc_fault
    nop
    mtc0  $26, $2
    mtc0  $27, $3
    mtc0  $0, $5                    # pages of 4 KB
    nop
    nop
    tlbwr
    nop
    nop
    nop
    nop
    li    $26, 0x6000               # and back to 16 KB
    mtc0  $26, $5
    nop
    nop
    eret

# ---------------------------------------------------------------- everything else: u32 mem_fault(epc, cause, address, cycles)
# decides what to do and says where to go on. Registers may be changed through fault_regs.
    .globl exc_fault
exc_fault:
    lui   $27, %hi(fault_regs)
    addiu $27, $27, %lo(fault_regs)
    sw    $1, 4($27)
    sw    $2, 8($27)
    sw    $3, 12($27)
    sw    $4, 16($27)
    sw    $5, 20($27)
    sw    $6, 24($27)
    sw    $7, 28($27)
    sw    $8, 32($27)
    sw    $9, 36($27)
    sw    $10, 40($27)
    sw    $11, 44($27)
    sw    $12, 48($27)
    sw    $13, 52($27)
    sw    $14, 56($27)
    sw    $15, 60($27)
    sw    $24, 96($27)
    sw    $25, 100($27)
    sw    $28, 112($27)
    sw    $29, 116($27)
    sw    $31, 124($27)
    mfc0  $4, $14
    mfc0  $5, $13
    mfc0  $6, $8
    move  $7, $17
    jal   mem_fault
    addiu $29, $29, -32
    lui   $27, %hi(fault_regs)
    addiu $27, $27, %lo(fault_regs)
    mtc0  $2, $14
    lw    $1, 4($27)
    lw    $2, 8($27)
    lw    $3, 12($27)
    lw    $4, 16($27)
    lw    $5, 20($27)
    lw    $6, 24($27)
    lw    $7, 28($27)
    lw    $8, 32($27)
    lw    $9, 36($27)
    lw    $10, 40($27)
    lw    $11, 44($27)
    lw    $12, 48($27)
    lw    $13, 52($27)
    lw    $14, 56($27)
    lw    $15, 60($27)
    lw    $24, 96($27)
    lw    $25, 100($27)
    lw    $28, 112($27)
    lw    $31, 124($27)
    addiu $29, $29, 32
    eret

# ---------------------------------------------------------------- TLB
# void tlb_set(u32 index, u32 page_mask, u32 entry_hi, u32 lo0, u32 lo1)
    .globl tlb_set
tlb_set:
    lw    $8, 16($29)
    mtc0  $4, $0
    mtc0  $5, $5
    mtc0  $6, $10
    mtc0  $7, $2
    mtc0  $8, $3
    nop
    nop
    tlbwi
    nop
    nop
    nop
    nop
    jr    $31
    nop

# void tlb_ready(u32 wired)             leave PageMask at 16 KB for the refill handler
    .globl tlb_ready
tlb_ready:
    mtc0  $4, $6
    li    $8, 0x6000
    mtc0  $8, $5
    nop
    nop
    jr    $31
    nop

# void tlb_put(u32 address, u32 lo0, u32 lo1)   an entry for the 8 KB around this address, in place of an older one for them
    .globl tlb_put
tlb_put:
    srl   $4, $4, 13
    sll   $4, $4, 13
    mtc0  $4, $10
    mtc0  $0, $5                    # pages of 4 KB
    nop
    nop
    nop
    tlbp
    nop
    nop
    mfc0  $8, $0
    mtc0  $5, $2
    mtc0  $6, $3
    nop
    nop
    bltz  $8, 1f
    nop
    tlbwi
    b     2f
    nop
1:  tlbwr
2:  nop
    nop
    nop
    nop
    li    $8, 0x6000
    mtc0  $8, $5
    nop
    nop
    jr    $31
    nop

# void tlb_forget(u32 address)          drop the entry that maps this address, if there is one
    .globl tlb_forget
tlb_forget:
    srl   $4, $4, 13
    sll   $4, $4, 13
    mtc0  $4, $10
    nop
    nop
    nop
    tlbp
    nop
    nop
    mfc0  $8, $0
    nop
    bltz  $8, 1f
    lui   $9, 0x8000                # an address that is never looked up, different for each entry
    sll   $10, $8, 15
    addu  $9, $9, $10
    mtc0  $9, $10
    mtc0  $0, $2
    mtc0  $0, $3
    nop
    nop
    tlbwi
    nop
    nop
    nop
    nop
1:  jr    $31
    nop

# u32 words_differ(const u32 *a, const u32 *b, u32 words)       a and b have the same place in their 8 bytes
    .globl words_differ
words_differ:
    andi  $8, $4, 4
    beqz  $8, 1f
    addiu $6, $6, -2
    lw    $8, 0($4)
    lw    $9, 0($5)
    addiu $4, $4, 4
    bne   $8, $9, 3f
    addiu $5, $5, 4
    addiu $6, $6, -1
1:  bltz  $6, 2f
    nop
    ld    $8, 0($4)
    ld    $9, 0($5)
    addiu $4, $4, 8
    bne   $8, $9, 3f
    addiu $5, $5, 8
    b     1b
    addiu $6, $6, -2
2:  addiu $6, $6, 1                 # one left?
    bnez  $6, 4f
    nop
    lw    $8, 0($4)
    lw    $9, 0($5)
    nop
    bne   $8, $9, 3f
    nop
4:  jr    $31
    move  $2, $0
3:  jr    $31
    li    $2, 1

# void words_sum(const u32 *from, u32 words, u32 *sum)          a += word, b += a: goes on from sum[0], sum[1]
    .globl words_sum
words_sum:
    lw    $2, 0($6)
    lw    $3, 4($6)
    addiu $5, $5, -4
    bltz  $5, 2f
    nop
1:  lw    $8, 0($4)
    lw    $9, 4($4)
    lw    $10, 8($4)
    lw    $11, 12($4)
    addu  $2, $2, $8
    addu  $3, $3, $2
    addu  $2, $2, $9
    addu  $3, $3, $2
    addu  $2, $2, $10
    addu  $3, $3, $2
    addu  $2, $2, $11
    addiu $5, $5, -4
    addiu $4, $4, 16
    bgez  $5, 1b
    addu  $3, $3, $2
2:  addiu $5, $5, 4
    beqz  $5, 4f
    nop
3:  lw    $8, 0($4)
    addiu $5, $5, -1
    addu  $2, $2, $8
    addiu $4, $4, 4
    bnez  $5, 3b
    addu  $3, $3, $2
4:  sw    $2, 0($6)
    jr    $31
    sw    $3, 4($6)
