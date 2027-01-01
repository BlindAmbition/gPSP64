# gameplaySP
#
# Copyright (C) 2006 Exophase <exophase@gmail.com>
# Changed for gPSP64 by BlindAmbition, December 2026 and January 2027: see docs/how-it-works.md
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License as
# published by the Free Software Foundation; either version 2 of
# the License, or (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, write to the Free Software
# Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA

#include "../gpsp_config.h"

// This is also defined in sys/asm.h but doesn't seem portable?
#if defined(N64)
  .set mips3
  #define SZREG 4                 /* the C code only uses 32-bit registers */
  #define REG_L lw
  #define REG_S sw
#elif defined(__mips64)
  .set mips64
  #define SZREG 8
  #define REG_L ld
  #define REG_S sd
#else
  .set mips32r2
  #define SZREG 4
  #define REG_L lw
  #define REG_S sw
#endif

#define defsymbl(symbol) \
.type symbol, %function ;\
.global symbol ;         \
symbol:

#define defobj(symbol) \
.type symbol, %object ;\
.global symbol ;       \
symbol:


.align 4

# MIPS register layout:

# $0 - constant zero
# $1 - temporary
# $2 - temporary / return value
# $3 - ARM r0 (not saved)
# $4 - temporary / function argument 0
# $5 - temporary / function argument 1
# $6 - temporary / function argument 2
# $7 - ARM r1 (not saved)
# $8 - ARM r2 (not saved)
# $9 - ARM r3 (not saved)
# $10 - ARM r4 (not saved)
# $11 - ARM r5 (not saved)
# $12 - ARM r6 (not saved)
# $13 - ARM r7 (not saved)
# $14 - ARM r8 (not saved)
# $15 - ARM r9 (not saved)
# $16 - ARM machine state pointer (saved)
# $17 - cycle counter (saved)
# $18 - ARM r10 (saved)
# $19 - 0x10000003, see thumb_store() in thumb_n64.c (saved)
# $20 - ARM negative register (saved)
# $21 - ARM zero register (saved)
# $22 - ARM carry register (saved)
# $23 - ARM overflow register (saved)
# $24 - ARM r11 (not saved)
# $25 - ARM r12 (not saved)
# $26 - kernel temporary 0
# $27 - kernel temporary 1
# $28 - ARM r13 (saved)
# $29 - stack pointer
# $30 - ARM r14 (saved)
# $31 - return address

.equ REG_R0,              (0 * 4)
.equ REG_R1,              (1 * 4)
.equ REG_R2,              (2 * 4)
.equ REG_R3,              (3 * 4)
.equ REG_R4,              (4 * 4)
.equ REG_R5,              (5 * 4)
.equ REG_R6,              (6 * 4)
.equ REG_R7,              (7 * 4)
.equ REG_R8,              (8 * 4)
.equ REG_R9,              (9 * 4)
.equ REG_R10,             (10 * 4)
.equ REG_R11,             (11 * 4)
.equ REG_R12,             (12 * 4)
.equ REG_R13,             (13 * 4)
.equ REG_R14,             (14 * 4)
.equ REG_PC,              (15 * 4)
.equ REG_CPSR,            (16 * 4)
.equ CPU_MODE,            (17 * 4)
.equ CPU_HALT_STATE,      (18 * 4)

.equ REG_BUS_VALUE,       (19 * 4)
.equ REG_N_FLAG,          (20 * 4)
.equ REG_Z_FLAG,          (21 * 4)
.equ REG_C_FLAG,          (22 * 4)
.equ REG_V_FLAG,          (23 * 4)
.equ REG_SLEEP_CYCLES,    (24 * 4)
.equ OAM_UPDATED,         (25 * 4)
.equ REG_SAVE,            (26 * 4)
.equ REG_SAVE2,           (27 * 4)
.equ REG_SAVE3,           (28 * 4)
.equ REG_SAVE4,           (29 * 4)
.equ GP_SAVE,             (30 * 4)
.equ GP_SAVE_HI,          (31 * 4)
.equ CYCLES_LEFT,         (33 * 4)      # set by update_gba
.equ REG_SAVE_A,          (37 * 4)      # three words

.equ CPU_ALERT_HALT,      (1 << 0)
.equ CPU_ALERT_SMC,       (1 << 1)
.equ CPU_ALERT_IRQ,       (1 << 2)

.equ SPSR_BASE,           (0x100 + 0x400 * 3)
.equ REGMODE_BASE,        (SPSR_BASE + 24)
.equ SUPERVISOR_MODE,     (0x13)
.equ SUPERVISOR_SPSR,     (3 * 4 + SPSR_BASE)
.equ SUPERVISOR_LR,       ((3 * (7 * 4)) + (6 * 4) + REGMODE_BASE)
.equ FNPTRS_MEMOPS,       (REGMODE_BASE + 196)
.equ FNPTRS_BASE,         (FNPTRS_MEMOPS + 960*2)
.equ JUMP_CACHE,          0x1600

#define reg_cycles        $17

.set noat
.set noreorder

# make sure $16 has the register base for these macros

#ifdef MIPS_HAS_R2_INSTS
  .macro collapse_flag flag_reg, shift
    ins $2, $\flag_reg, \shift, 1    # insert flag into CPSR
  .endm

  .macro extract_flag shift, flag_reg
    ext $\flag_reg, $1, \shift, 1   # extract flag from CPSR
  .endm
#else
  .macro collapse_flag flag_reg, shift
    sll $1, $\flag_reg, \shift
    or  $2, $2, $1
  .endm

  .macro extract_flag shift, flag_reg
    srl $\flag_reg, $1, \shift
    andi $\flag_reg, $\flag_reg, 1
  .endm
#endif

.macro collapse_flags
  lw $2, REG_CPSR($16)            # load CPSR
  andi $2, $2, 0xFF               # isolate lower 8bits
  collapse_flag 20, 31            # store flags
  collapse_flag 21, 30
  collapse_flag 22, 29
  collapse_flag 23, 28
  sw $2, REG_CPSR($16)            # store CPSR
.endm

.macro extract_flags_body         # extract flags from $1
  extract_flag 31, 20             # load flags
  extract_flag 30, 21
  extract_flag 29, 22
  extract_flag 28, 23
.endm

.macro extract_flags
  lw $1, REG_CPSR($16)            # load CPSR
  extract_flags_body
.endm

.macro save_registers
  sw $3, REG_R0($16)
  sw $7, REG_R1($16)
  sw $8, REG_R2($16)
  sw $9, REG_R3($16)
  sw $10, REG_R4($16)
  sw $11, REG_R5($16)
  sw $12, REG_R6($16)
  sw $13, REG_R7($16)
  sw $14, REG_R8($16)
  sw $15, REG_R9($16)
  sw $24, REG_R11($16)
  sw $25, REG_R12($16)

  sw $18, REG_R10($16)
  sw $28, REG_R13($16)
  sw $30, REG_R14($16)
.endm

.macro restore_registers
  lw $3, REG_R0($16)
  lw $7, REG_R1($16)
  lw $8, REG_R2($16)
  lw $9, REG_R3($16)
  lw $10, REG_R4($16)
  lw $11, REG_R5($16)
  lw $12, REG_R6($16)
  lw $13, REG_R7($16)
  lw $14, REG_R8($16)
  lw $15, REG_R9($16)
  lw $24, REG_R11($16)
  lw $25, REG_R12($16)

  lw $18, REG_R10($16)
  lw $28, REG_R13($16)
  lw $30, REG_R14($16)
.endm

# PIC ABI mandates to jump to target via $t9

#ifdef PIC
.macro cfncall target, targetid
  lw $t9, (FNPTRS_BASE + \targetid * 4)($16)
  jalr $t9
  REG_L $28, GP_SAVE($16)
.endm
#else
.macro cfncall target, targetid
  jal \target
  REG_L $28, GP_SAVE($16)
.endm
#endif


# Processor modes: each has its own r13 and r14 (set_cpu_mode in cpu.cc is the long version, for FIQ too).
.equ MODE_FIQ_, 0x12
.equ IO_IE,  0x202                 # (halfwords sit the other way round in their words)
.equ IO_IF,  0x200
.equ IO_IME, 0x20A

.macro mode_of cpsr, mode, tmp     # the number of the mode in a CPSR
  andi \mode, \cpsr, 0xF
  sll  \mode, \mode, 2
  lui  \tmp, %hi(cpu_modes)
  addu \tmp, \tmp, \mode
  lw   \mode, %lo(cpu_modes)(\tmp)
.endm
.macro switch_mode old, new, tmp   # neither is FIQ, and they are different
  sw   \new, CPU_MODE($16)
  andi \old, \old, 0xF
  sll  \tmp, \old, 5
  sll  \old, \old, 2
  subu \tmp, \tmp, \old
  addu \tmp, \tmp, $16
  sw   $28, REGMODE_BASE + 20(\tmp)
  sw   $30, REGMODE_BASE + 24(\tmp)
  andi \new, \new, 0xF
  sll  \tmp, \new, 5
  sll  \new, \new, 2
  subu \tmp, \tmp, \new
  addu \tmp, \tmp, $16
  lw   $28, REGMODE_BASE + 20(\tmp)
  lw   $30, REGMODE_BASE + 24(\tmp)
.endm
# Goes to \yes if with this CPSR an interrupt comes at once
.macro if_interrupt cpsr, yes, a, b, c
  andi \a, \cpsr, 0x80
  bnez \a, 8f
  lui  \a, %hi(io_registers)
  lhu  \b, %lo(io_registers + IO_IE)(\a)
  lhu  \c, %lo(io_registers + IO_IF)(\a)
  and  \b, \b, \c
  beqz \b, 8f
  lhu  \c, %lo(io_registers + IO_IME)(\a)
  bnez \c, \yes
  nop
8:
.endm

# Process a hardware event. Since an interrupt might be
# raised we have to check if the PC has changed.

# $4: next address
# $16: register base
# $17: cycle counter

.balign 64

# The same for a Thumb block that finds the counter below zero when it is entered.
# $ra: its entry; the head of the block with its address is 24 bytes further up
defsymbl(mips_update_entry)
  lw $4, -24($ra)
  srl $4, $4, 1
  sll $4, $4, 1

# This gets called every time the cycle counter runs out
# (checked at every branch/jump)
defsymbl(mips_update_gba)
  sw $4, REG_PC($16)              # current PC = $4

  sw $ra, REG_SAVE2($16)          # save return addr
  collapse_flags                  # update cpsr
  save_registers                  # save registers
  move $4, reg_cycles             # Remaining cycles as asg0
  cfncall update_gba, 0           # process the next event

  bltz $2, return_to_main         # Exit if a frame is complete (bit 31 is set)
  lw reg_cycles, CYCLES_LEFT($16) # update new cycle count

  sll $1, $2, 1                   # Check bit 30 now (PC changed)
  bltz $1, lookup_pc
  lw $ra, REG_SAVE2($16)          # restore return address

  restore_registers

  jr $ra                          # if not, go back to caller
  lw $4, REG_PC($16)              # with the branch target in $4 (delay slot)


# Processes cheats whenever we hit the master PC
defsymbl(mips_cheat_hook)
  sw $ra, REG_SAVE2($16)
  save_registers
  cfncall process_cheats, 8
  lw $ra, REG_SAVE2($16)
  restore_registers
  jr $ra
  nop


# Loads the main context and returns to it.
# ARM regs must be saved before branching here
return_to_main:
  REG_L $28, GP_SAVE($16)            # Restore previous state
  REG_L $s0,  4*SZREG($sp)
  REG_L $s1,  5*SZREG($sp)
  REG_L $s2,  6*SZREG($sp)
  REG_L $s3,  7*SZREG($sp)
  REG_L $s4,  8*SZREG($sp)
  REG_L $s5,  9*SZREG($sp)
  REG_L $s6, 10*SZREG($sp)
  REG_L $s7, 11*SZREG($sp)
  REG_L $fp, 12*SZREG($sp)
  REG_L $ra, 13*SZREG($sp)
  jr $ra                          # Return to main
  addiu $sp, $sp, 112             # Restore stack pointer (delay slot)

# Perform an indirect branch.

# $4: GBA address to branch to

# From ROM code: a cache of recent targets first, 1024 lines of two.

.macro jump_lookup function, id
  save_registers
  cfncall \function, \id
  restore_registers
  jr $2                           # $2 = value returned
  nop
.endm

.macro jump_try key               # $4: address, bit 0 for Thumb; key: the register with what to look for
  sll $1, $4, 3
  andi $1, $1, 0x3FF0
  addu $1, $1, $16
  lw $2, JUMP_CACHE($1)
  bne $2, \key, 1f
  lw $5, JUMP_CACHE+4($1)
  jr $5
1:
  lw $2, JUMP_CACHE+8($1)         # (also after the jr, does no harm)
  bne $2, \key, 2f
  lw $5, JUMP_CACHE+12($1)
  jr $5
  nop
2:
.endm

.macro state_thumb                # the T bit
  lw $1, REG_CPSR($16)
  ori $1, $1, 0x20
  sw $1, REG_CPSR($16)
.endm
.macro state_arm
  lw $1, REG_CPSR($16)
  ori $1, $1, 0x20
  xori $1, $1, 0x20
  sw $1, REG_CPSR($16)
.endm

# From ROM code. Within a type, a branch keeps the state of the T bit. "dual" is BX: bit 0 of the address decides.
defsymbl(mips_indirect_branch_arm)
  srl $4, $4, 2
  sll $4, $4, 2
rom_try_arm:
  jump_try $4
  jump_lookup block_lookup_address_arm, 1
defsymbl(mips_indirect_branch_thumb)
  ori $4, $4, 1
rom_try_thumb:
  jump_try $4
  jump_lookup block_lookup_address_thumb, 2
defsymbl(mips_indirect_branch_dual_thumb) # from Thumb code
  andi $1, $4, 1
  bnez $1, rom_try_thumb                  # stays in Thumb
  andi $1, $4, 2
  bnez $1, rom_dual
  nop
  state_arm
  b rom_try_arm
  nop
defsymbl(mips_indirect_branch_dual_arm)   # from ARM code
  andi $1, $4, 3
  beqz $1, rom_try_arm                    # stays in ARM
  andi $1, $4, 1
  beqz $1, rom_dual
  nop
  state_thumb
  b rom_try_thumb
  nop
rom_dual:
  jump_lookup block_lookup_address_dual, 3

# From RAM code, with jal. Targets in RAM have bit 31 set in the jump cache, because only RAM code may go there directly:
# find_from_ram() in fastmem.c
.macro ram_key                            # $6: what to look for
  srl $1, $4, 25
  xori $1, $1, 1
  sltiu $1, $1, 1                         # 2 or 3
  sll $1, $1, 31
  or $6, $4, $1
.endm
defsymbl(mips_ram_branch_arm)
  srl $4, $4, 2
  sll $4, $4, 2
ram_try_arm:
  ram_key
  jump_try $6
  move $5, $ra
  jump_lookup block_lookup_ram_arm, 15
defsymbl(mips_ram_branch_thumb)
  ori $4, $4, 1
ram_try_thumb:
  ram_key
  jump_try $6
  move $5, $ra
  jump_lookup block_lookup_ram_thumb, 16
defsymbl(mips_ram_branch_dual_thumb)
  andi $1, $4, 1
  bnez $1, ram_try_thumb
  andi $1, $4, 2
  bnez $1, ram_dual
  nop
  state_arm
  b ram_try_arm
  nop
defsymbl(mips_ram_branch_dual_arm)
  andi $1, $4, 3
  beqz $1, ram_try_arm
  andi $1, $4, 1
  beqz $1, ram_dual
  nop
  state_thumb
  b ram_try_thumb
  nop
ram_dual:
  move $5, $ra
  jump_lookup block_lookup_ram_dual, 17

# A halfword goes to the pins of the clock chip (see gpio in gba_memory.c). $4: address, $5: value
# Here: a write that changes nothing, the clock pin going down, and up with the next bit for the game. The rest in C.
.equ GPIO_SAME_ADDRESS, 0
.equ GPIO_SAME_VALUE,   4
.equ GPIO_DATA,         8
.equ GPIO_DIRECTION,    12
.equ GPIO_STATE,        20
.equ GPIO_BITS,         24
.equ GPIO_SEEN,         28
.equ GPIO_SHIFT,        32
defsymbl(mips_gpio_write)
  lui $2, %hi(gpio)
  addiu $2, $2, %lo(gpio)
  lui $1, 0x0800
  ori $1, $1, 0xC4
  bne $1, $4, 9f                  # another register (or a mirror of the ROM)
  lw $6, GPIO_DIRECTION($2)
  sw $1, GPIO_SAME_ADDRESS($2)
  sw $5, GPIO_SAME_VALUE($2)
  xori $1, $6, 5
  bnez $1, 9f                     # the usual case: clock and select pins belong to the game, the data pin to the chip
  lw $6, GPIO_DATA($2)
  and $1, $5, $6
  andi $1, $1, 4
  beqz $1, 9f                     # the chip is not selected, or was not
  andi $1, $5, 1
  beqz $1, 2f                     # the clock pin is low
  andi $1, $6, 1
  bnez $1, 4f                     # it was high already
  lw $1, GPIO_STATE($2)
  addiu $1, $1, -3                # RTC_OUTPUT_DATA
  bnez $1, 9f
  nop
  lw $4, GPIO_BITS($2)
  addiu $4, $4, -1
  bnez $4, 1f
  sw $4, GPIO_BITS($2)
  addiu $1, $0, 1                 # RTC_IDLE
  sw $1, GPIO_STATE($2)
1:
  lw $4, GPIO_SHIFT+4($2)         # the next bit goes to the data pin
  lw $5, GPIO_SHIFT($2)
  andi $6, $6, 0xC
  ori $6, $6, 1
  andi $1, $4, 1
  sll $1, $1, 1
  or $6, $6, $1
  srl $4, $4, 1
  sll $1, $5, 31
  or $4, $4, $1
  srl $5, $5, 1
  sw $4, GPIO_SHIFT+4($2)
  b 3f
  sw $5, GPIO_SHIFT($2)
2:
  andi $6, $6, 0xE
3:
  lw $1, GPIO_SEEN($2)
  sw $6, GPIO_DATA($2)
  sh $6, 0($1)
4:
  jr $ra
  nop
9:
  andi $4, $4, 0xFF
  sw $ra, REG_SAVE3($16)
  save_registers
  cfncall write_gpio, 21
  lw $ra, REG_SAVE3($16)
  restore_registers
  jr $ra
  nop

# A halfword goes to an I/O register. $4: address, $5: value, $6: where the game goes on. Here: the interrupt registers
defsymbl(mips_io_store16)
  lui $1, 0x0400
  ori $1, $1, 0x0200
  subu $2, $4, $1
  beqz $2, 1f                     # IE
  lui $1, %hi(io_registers)
  addiu $2, $2, -2
  beqz $2, 2f                     # IF
  addiu $2, $2, -6
  bnez $2, 4f                     # not IME
  nop
  b 3f
  sh $5, %lo(io_registers + IO_IME)($1)
1:
  sh $5, %lo(io_registers + IO_IE)($1)
3:
  lw $2, REG_CPSR($16)
  if_interrupt $2, 5f, $1, $4, $5
9:
  jr $ra
  nop
2:                                # ones clear bits
  lhu $2, %lo(io_registers + IO_IF)($1)
  nor $5, $5, $0
  and $2, $2, $5
  jr $ra
  sh $2, %lo(io_registers + IO_IF)($1)
5:
  sw $6, REG_PC($16)
  save_registers
  b write_io_epilogue
  addiu $2, $0, CPU_ALERT_IRQ
4:
  sw $ra, REG_SAVE3($16)
  sw reg_cycles, CYCLES_LEFT($16)
  save_registers
  sw $6, REG_PC($16)
  cfncall write_io_register16, 12
  lw reg_cycles, CYCLES_LEFT($16)
  bnez $2, write_io_epilogue
  lw $ra, REG_SAVE3($16)
  restore_registers
  jr $ra
  nop

# From our BIOS: copies as many units as fit until the next event
defsymbl(mips_native_copy)
  sw $ra, REG_SAVE3($16)
  save_registers
  sw reg_cycles, CYCLES_LEFT($16)
  cfncall native_copy, 22
  lw $ra, REG_SAVE3($16)
  subu reg_cycles, reg_cycles, $2
  restore_registers
  jr $ra
  nop

# CpuSet or CpuFastSet from Thumb code. $4: the number of the swi. $2: 0 if the BIOS has to do it
defsymbl(mips_swi_copy)
  sw $ra, REG_SAVE3($16)
  save_registers
  sw reg_cycles, CYCLES_LEFT($16)
  cfncall swi_copy, 23
  lw $ra, REG_SAVE3($16)
  lw reg_cycles, CYCLES_LEFT($16)
  restore_registers
  jr $ra
  nop

# Code in RAM has written to a place where translated code came from. $4: address, $5: bytes
defsymbl(mips_code_written)
  sw $ra, REG_SAVE3($16)
  save_registers
  move $6, $ra
  cfncall ram_code_written, 18
  restore_registers
  beqz $2, 1f
  lw $ra, REG_SAVE3($16)
  jr $2                           # the running block is out of date
  nop
1:
  jr $ra
  nop

# Entry of a block that has been retired
defsymbl(mips_ram_stale)
  move $4, $ra
  jump_lookup ram_stale, 19


# A block exit that is taken for the first time: find or translate the target,
# turn the calling jal into a direct jump and carry on there.
# $ra - 8: the instruction to patch, which also tells where the branch goes

defsymbl(mips_link_exit_site)
  addiu $4, $ra, -8
  jump_lookup link_exit_site, 20


# Enter mutable GBA VRAM through the interpreter. The generated VRAM stub puts
# the exact guest PC in $4 and jumps here. Guest registers are saved to reg[]
# before C runs and lookup_pc reloads them when returning to translated code.
defsymbl(execute_vram_arm)
  sw $4, REG_PC($16)
  collapse_flags                  # full CPSR remains in $2
  addiu $1, $zero, -33            # ~(1 << 5)
  and $2, $2, $1                  # force ARM mode
  b execute_vram_common
  sw $2, REG_CPSR($16)

defsymbl(execute_vram_thumb)
  sw $4, REG_PC($16)
  collapse_flags                  # full CPSR remains in $2
  ori $2, $2, 0x20               # force Thumb mode
  sw $2, REG_CPSR($16)

execute_vram_common:
  save_registers
  move $4, reg_cycles
  cfncall execute_arm_vram, 10

  bltz $2, return_to_main
  lw reg_cycles, CYCLES_LEFT($16) # delay slot; harmless on frame exit

  b lookup_pc
  nop


# The first store to video memory, palette or OAM since lines were last drawn:
# let the renderer catch up, then do the store.
# $1: which flag, $2: the store stub to go back to

defsymbl(mips_first_write)
  sw $4, REG_SAVE_A($16)
  sw $5, REG_SAVE_A+4($16)
  sw $6, REG_SAVE_A+8($16)
  sw $2, REG_SAVE2($16)
  sw $ra, REG_SAVE($16)
  sw reg_cycles, CYCLES_LEFT($16)
  save_registers
  move $4, $1
  cfncall video_first_write, 14
  restore_registers
  lw $2, REG_SAVE2($16)
  lw $ra, REG_SAVE($16)
  lw $4, REG_SAVE_A($16)
  lw $5, REG_SAVE_A+4($16)
  jr $2
  lw $6, REG_SAVE_A+8($16)


# Called on I/O writes that have side-effects
defsymbl(write_io_epilogue)
  # Check for IRQ and HALT bits (changed code: lookup_pc compares)
  move $5, $2
  collapse_flags                  # CPSR needs to be updated
  move $20, $5                    # a flag register, free until lookup_pc

  andi $4, $20, CPU_ALERT_IRQ     # check if IRQ was raised
  beqz $4, 2f                     # skip if no IRQ was raised
  nop
  cfncall check_and_raise_interrupts, 9

2:
  andi $4, $20, CPU_ALERT_HALT    # check if CPU is halted
  beqz $4, lookup_pc              # continue running if not halted

  # Purposely fallthrough to cpu_sleep_loop, wait for CPU wakeup

cpu_sleep_loop:
  move $4, reg_cycles             # Remaining cycles as asg0
  cfncall update_gba, 0           # process the next event

  bltz $2, return_to_main         # Exit if a frame is complete (bit 31 is set)

  # since no frame was completed, this means CPU is active again.
  # Fall through to lookup_pc to resume execution
  lw reg_cycles, CYCLES_LEFT($16) # update new cycle count

lookup_pc:
  extract_flags                   # $1 contains CPSR now
lookup_pc_noflags:
  andi $1, $1, 0x20               # isolate mode bit
  beq $1, $0, 1f                  # if T bit is zero use arm handler
  lw $4, REG_PC($16)              # load PC as arg 0

  cfncall block_lookup_address_thumb, 2  # get Thumb address
  restore_registers
  jr $2                                  # jump to result
  nop
1:
  cfncall block_lookup_address_arm, 1  # get ARM address
  restore_registers
  jr $2                                # jump to result
  nop


defsymbl(smc_write)
  sw $6, REG_PC($16)              # save PC
  save_registers
  cfncall flush_translation_cache_ram, 4
  b lookup_pc_noflags
  lw $1, REG_CPSR($16)            # (delay)


# Return the current cpsr

defsymbl(execute_read_cpsr)
  collapse_flags                  # fold flags into cpsr, put cpsr into $2
  jr $ra                          # return
  nop

# Return the current spsr

defsymbl(execute_read_spsr)
  lw $1, CPU_MODE($16)            # $1 = cpu_mode
  andi $1, $1, 0xF                # remove privilege bits
  sll $1, $1, 2                   # adjust to word offset size
  addu $2, $1, $16
  jr $ra                          # return
  lw $2, SPSR_BASE($2)            # $2 = spsr[cpu_mode] (delay slot)

# Switch into SWI, has to collapse flags
# $4: Current pc

defsymbl(execute_swi)
  sw $ra, REG_SAVE3($16)
  sw $4, SUPERVISOR_LR($16)       # store next PC in the supervisor's LR
  collapse_flags                  # get cpsr in $2
  sw $2, SUPERVISOR_SPSR($16)     # save cpsr in SUPERVISOR_CPSR
  srl $2, $2, 6                   # zero out bottom 6 bits of CPSR
  sll $2, $2, 6
  ori $2, (0x13 | 0x80)           # mode supervisor + disable IRQs
  sw $2, REG_CPSR($16)            # write back CPSR
  save_registers
  li $4, SUPERVISOR_MODE
  cfncall set_cpu_mode, 5         # set the CPU mode to supervisor
  lw $ra, REG_SAVE3($16)
  restore_registers
  la $2, 0xe3a02004               # Update open BUS value
  jr $ra                          # return
  sw $2, REG_BUS_VALUE($16)

# An LDM/STM ^ that transfers the user registers (see arm_block_memory_s)
# $4: opcode
# $5: pc

defsymbl(mips_execute_block_user)
  sw $ra, REG_SAVE3($16)
  save_registers
  cfncall execute_arm_block_user, 11
  lw $ra, REG_SAVE3($16)
  restore_registers
  jr $ra
  nop

# $4: pc to restore to
# returns in $4

defsymbl(execute_spsr_restore)
  lw $1, CPU_MODE($16)            # $1 = cpu_mode
  andi $1, $1, 0xF                # Remove privilege bits

  beq $1, $0, no_spsr_restore     # only restore if the cpu isn't user/sys mode
  sll $2, $1, 2                   # adjust to word offset size (delay)

  addu $2, $2, $16
  lw $1, SPSR_BASE($2)            # $1 = spsr[cpu_mode]
  sw $1, REG_CPSR($16)            # cpsr = spsr[cpu_mode]
  extract_flags_body              # extract flags from $1
  lui $5, %hi(call_running)
  lw $5, %lo(call_running)($5)
  bnez $5, 4f                     # see events.c
  nop
  if_interrupt $1, 4f, $5, $2, $6
  mode_of $1, $2, $6
  lw $5, CPU_MODE($16)
  xori $6, $2, MODE_FIQ_
  beqz $6, 4f
  xori $6, $5, MODE_FIQ_
  beqz $6, 4f
  srl $1, $1, 5                   # the T bit goes to bit 0 of the address
  andi $1, $1, 1
  beq $2, $5, 5f
  or $4, $4, $1
  switch_mode $5, $2, $1
5:
  jr $ra
  nop
4:
  sw $ra, REG_SAVE3($16)
  save_registers
  sw reg_cycles, CYCLES_LEFT($16)
  cfncall execute_spsr_restore_body, 6  # do the dirty work in this C function
  restore_registers
  lw $ra, REG_SAVE3($16)
  lw reg_cycles, CYCLES_LEFT($16)
  jr $ra
  addu $4, $2, $0                 # move return value to $4

no_spsr_restore:
  jr $ra
  nop

# $4: new cpsr
# $5: current PC
# [ra]:   store mask (user)
# [ra+4]: store mask (privileged)

defsymbl(execute_store_cpsr)
  collapse_flags                  # msr cpsr_c leaves the flags alone, so they have to be there (not so in gpSP)
  lw $6, CPU_MODE($16)            # $6 = cpu_mode
  andi $6, $6, 0x10               # Get privilege bit
  srl $6, $6, 2                   # Calculate offset
  addu $6, $6, $ra
  lw $6, ($6)                     # Load mask
  addu $ra, $ra, 8                # Real return address

  and $1, $4, $6                  # $1 = new_cpsr & store_mask
  lw $2, REG_CPSR($16)            # $2 = current cpsr
  nor $4, $6, $0                  # $4 = ~store_mask
  and $2, $2, $4                  # $2 = (cpsr & (~store_mask))
  or $1, $1, $2                   # $1 = new cpsr combined with old
  extract_flags_body              # extract flags from $1

  andi $6, $6, 0xff               # Check whether we overwrote mode
  bnez $6, 1f
  sw $1, REG_CPSR($16)            # Store new CPSR (delay slot)

  jr $ra
  nop

1:
  if_interrupt $1, 4f, $4, $2, $6
  mode_of $1, $2, $6
  lw $4, CPU_MODE($16)
  beq $2, $4, 5f
  xori $6, $2, MODE_FIQ_
  beqz $6, 4f
  xori $6, $4, MODE_FIQ_
  beqz $6, 4f
  nop
  switch_mode $4, $2, $1
5:
  jr $ra
  nop
4:
  sw $ra, REG_SAVE3($16)
  save_registers
  lw $4, REG_CPSR($16)            # load the new CPSR
  cfncall execute_store_cpsr_body, 7   # do the dirty work in this C function

  bnez $2, 2f                     # this could have changed the pc
  nop

  restore_registers
  lw $ra, REG_SAVE3($16)
  jr $ra
  nop

2:
  addu $4, $2, $0                      # load new address in $4
  cfncall block_lookup_address_arm, 1  # GBA address is in $4
  restore_registers                    # restore registers
  jr $2                                # jump to the new address
  nop


# $4: new spsr
# $5: store mask

defsymbl(execute_store_spsr)
  lw $1, CPU_MODE($16)            # $1 = cpu_mode
  andi $1, $1, 0xF                # Remove privilege bits
  sll $1, $1, 2                   # adjust to word offset size
  addu $1, $1, $16
  lw $2, SPSR_BASE($1)            # $2 = spsr[cpu_mode]
  and $4, $4, $5                  # $4 = new_spsr & store_mask
  nor $5, $5, $0                  # $5 = ~store_mask
  and $2, $2, $5                  # $2 = (spsr & (~store_mask))
  or $4, $4, $2                   # $4 = new spsr combined with old
  jr $ra                          # return
  sw $4, SPSR_BASE($1)            # spsr[cpu_mode] = $4 (delay slot)


# $4: cycle counter argument
# $5: pointer to reg

defsymbl(execute_arm_translate_internal)

  addiu $sp, $sp, -112            # Store the main thread context
  REG_S $s0,  4*SZREG($sp)
  REG_S $s1,  5*SZREG($sp)
  REG_S $s2,  6*SZREG($sp)
  REG_S $s3,  7*SZREG($sp)
  REG_S $s4,  8*SZREG($sp)
  REG_S $s5,  9*SZREG($sp)
  REG_S $s6, 10*SZREG($sp)
  REG_S $s7, 11*SZREG($sp)
  REG_S $fp, 12*SZREG($sp)
  REG_S $ra, 13*SZREG($sp)

  move $16, $5
  REG_S $28, GP_SAVE($16)

  move reg_cycles, $4             # load cycle counter register
  lui $19, 0x1000
  ori $19, $19, 3

  extract_flags                   # load flag variables

  # CPU might be sleeping, do not wake ip up!
  lw $1, CPU_HALT_STATE($16)      # check if CPU is sleeping
  bne $1, $0, cpu_sleep_loop      # see if it hasn't changed

  lw $1, REG_CPSR($16)
  and $1, $1, 0x20                # see if Thumb bit is set in flags

  bne $1, $0, 1f
  lw $4, REG_PC($16)              # load PC into $4 (delay)

  cfncall block_lookup_address_arm, 1
  restore_registers               # load initial register values
  jr $2                           # jump to return
  nop

1:
  cfncall block_lookup_address_thumb, 2
  restore_registers               # load initial register values
  jr $2                           # jump to return
  nop

.bss
.align 16

# Mapped by the TLB (fastmem.c): EWRAM needs 64 KB alignment, the others 16 KB
defsymbl(ewram)
  .space 0x40000
defsymbl(vram)
  .space 0x18000
defsymbl(iwram_data)                   # the C code calls it iwram + 0x8000
  .space 0x8000
defsymbl(io_registers)
  .space 0x400

.data
.align 6

defobj(memory_map_read)
  .space 0x8000

# memory_map_read is immediately before arm_reg on purpose (offset used
# to access it, via lw op). We do not use write though.
defobj(reg)
  .space 0x100

# Placed here for easy access
defobj(palette_ram)
  .space 0x400
defobj(palette_ram_converted)
  .space 0x400
defobj(oam_ram)
  .space 0x400
defobj(spsr)
  .space 24     # u32[6]
defobj(reg_mode)
  .space 196    # u32[7][7];

# Here we store:
#  void *tmemld[11][16];  # 10 types of loads
#  void *tmemst[ 4][16];  #  3 types of stores
# Essentially a list of pointers to the different mem load handlers
# Keep them close for a fast patcher.
defobj(tmemld)
  .space 704
defobj(tmemst)
  .space 256
defobj(thnjal)
  .space 960
fnptrs:
  .long update_gba                     # 0
  .long block_lookup_address_arm       # 1
  .long block_lookup_address_thumb     # 2
  .long block_lookup_address_dual      # 3
  .long flush_translation_cache_ram    # 4
  .long set_cpu_mode                   # 5
  .long execute_spsr_restore_body      # 6
  .long execute_store_cpsr_body        # 7
  .long process_cheats                 # 8
  .long check_and_raise_interrupts     # 9
  .long execute_arm_vram               # 10
  .long execute_arm_block_user         # 11
  .long write_io_register16            # 12
  .long 0                              # 13
  .long video_first_write              # 14
  .long block_lookup_ram_arm           # 15
  .long block_lookup_ram_thumb         # 16
  .long block_lookup_ram_dual          # 17
  .long ram_code_written               # 18
  .long ram_stale                      # 19
  .long link_exit_site                 # 20
  .long write_gpio                     # 21
  .long native_copy                    # 22
  .long swi_copy                       # 23
  .space reg + JUMP_CACHE - .
defobj(jump_cache)
  .space 0x4000                        # {address, target} * 2 * 1024
defobj(code_map)                       # CODE_MAP in mips_fast.h
  .space 0x4010

#if !defined(MMAP_JIT_CACHE)

# Make this section executable!
.text
#if defined(PSP) || defined(PS2)
  .section .bss
#else
  # Need to mark the section as awx (for Linux)
  .section .jit,"awx",%nobits
#endif
.align 2

defsymbl(rom_translation_cache)
  .space ROM_TRANSLATION_CACHE_SIZE
#ifdef N64
  .space 0x2F20                    # see link.ld
#endif
defsymbl(ram_translation_cache)
  .space RAM_TRANSLATION_CACHE_SIZE

#endif

#if defined(__linux__) && defined(__ELF__)
  .section .note.GNU-stack,"",%progbits
#endif

