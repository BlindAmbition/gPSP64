/* N64: GBA memory is mapped at its GBA addresses through the TLB, so most memory instructions become one
 * N64 load or store. An access that is not plain memory (I/O registers, save chip, palette, unaligned...)
 * causes an exception, and mem_fault() in fastmem.c turns that instruction into a call to the careful stubs
 * in mips_emit.h. Rules that make this work:
 *  - whatever can fault may run again, so nothing it needs is changed before it;
 *  - a store that can have side effects is the last thing a GBA instruction does, base register updates
 *    included, because the game may continue elsewhere from there (interrupt, DMA, halt);
 *  - no memory instruction sits in a delay slot. */

#define CODE_MAP 0x5600                                 /* from reg[], as in mips_stub.S */
void mips_code_written(u32 address, u32 bytes);

/* halfwords and bytes sit at address ^ 2 and ^ 3; byte stores use an alias 0x10000000 higher where only
 * work RAM is mapped, because video memory does something else with bytes */
static u8 *fast_load(u8 *translation_ptr, u32 size, bool sign, u32 rd, u32 base, u32 offset)
{
  u32 flip = word_order_flip(size), from = base;
  if (flip)
  {
    if (offset & 3)
    {
      mips_emit_addiu(reg_temp, base, offset);
      from = reg_temp;
      offset = 0;
    }
    mips_emit_xori(reg_temp, from, flip);
    from = reg_temp;
  }
  if (size == 2)
  {
    mips_emit_lw(rd, from, offset);
  }
  else if (size == 1)
  {
    if (sign) { mips_emit_lh(rd, from, offset); } else { mips_emit_lhu(rd, from, offset); }
  }
  else
  {
    if (sign) { mips_emit_lb(rd, from, offset); } else { mips_emit_lbu(rd, from, offset); }
  }
  return translation_ptr;
}

static u8 *fast_store(u8 *translation_ptr, u32 size, u32 rs, u32 base, u32 offset)
{
  if (size == 2)
  {
    mips_emit_sw(rs, base, offset);
    return translation_ptr;
  }
  if (offset & 3)
  {
    mips_emit_addiu(reg_a0, base, offset);
    base = reg_a0;
    offset = 0;
  }
  if (size == 1)
  {
    mips_emit_xori(reg_temp, base, 2);
    mips_emit_sh(rs, reg_temp, offset);
  }
  else
  {
    mips_emit_lui(reg_temp, 0x1000);
    mips_emit_xor(reg_temp, reg_temp, base);
    mips_emit_xori(reg_temp, reg_temp, 3);
    mips_emit_sb(rs, reg_temp, offset);
  }
  return translation_ptr;
}

/* Has a store by code in RAM changed code in RAM? See ram_code_written() in fastmem.c. */
static u8 *fast_watch(u8 *translation_ptr, u32 base, s32 offset, u32 bytes)
{
  u32 i, from = base, cells = bytes <= 4 ? 1 : (bytes + 27) >> 4;
  if (offset)
  {
    mips_emit_addiu(reg_a0, base, offset);
    from = reg_a0;
  }
  mips_emit_srl(reg_rv, from, 4);
  mips_emit_andi(reg_rv, reg_rv, 0x3FFF);
  mips_emit_addu(reg_rv, reg_rv, reg_base);
  mips_emit_lbu(reg_temp, reg_rv, CODE_MAP);
  for (i = 1; i < cells; i++)
  {
    mips_emit_lbu(reg_a1, reg_rv, CODE_MAP + i);
    mips_emit_or(reg_temp, reg_temp, reg_a1);
  }
  mips_emit_b(beq, reg_temp, reg_zero, 5);
  mips_emit_nop();
  if (from != reg_a0) { generate_mov(reg_a0, from); } else { mips_emit_nop(); }
  mips_emit_jal(mips_absolute_offset(mips_code_written));
  mips_emit_addiu(reg_a1, reg_zero, bytes);
  mips_emit_nop();
  return translation_ptr;
}

#define fast_load_u8(rd, base, off)   translation_ptr = fast_load(translation_ptr, 0, false, rd, base, off)
#define fast_load_s8(rd, base, off)   translation_ptr = fast_load(translation_ptr, 0, true, rd, base, off)
#define fast_load_u16(rd, base, off)  translation_ptr = fast_load(translation_ptr, 1, false, rd, base, off)
#define fast_load_s16(rd, base, off)  translation_ptr = fast_load(translation_ptr, 1, true, rd, base, off)
#define fast_load_u32(rd, base, off)  translation_ptr = fast_load(translation_ptr, 2, false, rd, base, off)
#define fast_store_u8(rs, base, off)  translation_ptr = fast_store(translation_ptr, 0, rs, base, off)
#define fast_store_u16(rs, base, off) translation_ptr = fast_store(translation_ptr, 1, rs, base, off)
#define fast_store_u32(rs, base, off) translation_ptr = fast_store(translation_ptr, 2, rs, base, off)

/* ---------------------------------------------------------------- Thumb */
#define fast_address_pc_relative(offset, reg_rb, reg_ro)                      \
  generate_load_pc(reg_a0, (offset));                                         \
  _base = reg_a0                                                              \

#define fast_address_reg_imm(offset, reg_rb, reg_ro)                          \
  _base = arm_to_mips_reg[reg_rb];                                            \
  _off = (offset)                                                             \

#define fast_address_reg_imm_sp(offset, reg_rb, reg_ro)                       \
  _base = arm_to_mips_reg[reg_rb];                                            \
  _off = (offset) * 4                                                         \

#define fast_address_reg_reg(offset, reg_rb, reg_ro)                          \
  mips_emit_addu(reg_a0, arm_to_mips_reg[reg_rb], arm_to_mips_reg[reg_ro]);   \
  _base = reg_a0                                                              \

#define fast_cycles_load  2
#define fast_cycles_store 1

#undef thumb_access_memory
#define thumb_access_memory(access_type, op_type, reg_rd, reg_rb, reg_ro,     \
 address_type, offset, mem_type)                                              \
{                                                                             \
  u32 _base, _off = 0;                                                        \
  thumb_decode_##op_type();                                                   \
  fast_address_##address_type(offset, reg_rb, reg_ro);                        \
  cycle_count += fast_cycles_##access_type;                                   \
  fast_##access_type##_##mem_type(arm_to_mips_reg[reg_rd], _base, _off);      \
  if(!fast_is_load_##access_type && ram_region && _base != reg_r13)           \
  {                                                                           \
    translation_ptr = fast_watch(translation_ptr, _base, _off, 1);            \
  }                                                                           \
}                                                                             \

/* push, pop, stmia, ldmia. Returns with the address of a popped PC in a0. */
static u8 *fast_thumb_block(u8 *translation_ptr, bool load, u32 base_reg, u32 list, bool down, bool extra, bool watch)
{
  u32 base = arm_to_mips_reg[base_reg], bytes = (bit_count[list] + extra) * 4, old_base = base, i;
  s32 offset = 0;

  if (!load)
  {
    /* writeback first; the base itself is stored as it was if it is the first in the list */
    if (!down && (list & ((1 << base_reg) - 1)) == 0 && ((list >> base_reg) & 1))
    {
      generate_mov(reg_a2, base);
      old_base = reg_a2;
    }
    mips_emit_addiu(base, base, down ? -bytes : bytes);
    offset = down ? 0 : -bytes;
    for (i = 0; i < 8; i++)
    {
      if ((list >> i) & 1)
      {
        u32 value = i == base_reg ? old_base : arm_to_mips_reg[i];
        mips_emit_sw(value, base, offset);
        offset += 4;
      }
    }
    if (extra)
    {
      mips_emit_sw(reg_r14, base, offset);
    }
    if (watch && !down && bytes)
    {
      translation_ptr = fast_watch(translation_ptr, base, -bytes, bytes);
    }
  }
  else
  {
    if ((list >> base_reg) & 1)       /* the loaded value wins */
    {
      generate_mov(reg_a2, base);
      base = reg_a2;
    }
    for (i = 0; i < 8; i++)
    {
      if ((list >> i) & 1)
      {
        mips_emit_lw(arm_to_mips_reg[i], base, offset);
        offset += 4;
      }
    }
    if (extra)
    {
      mips_emit_lw(reg_a0, base, offset);
    }
    if (base != reg_a2)
    {
      mips_emit_addiu(base, base, bytes);
    }
  }
  return translation_ptr;
}

#define fast_block_down_store     true
#define fast_block_push_lr_store  true
#define fast_block_no_store       false
#define fast_block_no_load        false
#define fast_extra_no             false
#define fast_extra_up             false
#define fast_extra_down           false
#define fast_extra_push_lr        true
#define fast_extra_pop_pc         true
#define fast_leave_no()
#define fast_leave_up()
#define fast_leave_push_lr()
#define fast_leave_pop_pc() generate_indirect_branch_cycle_update(thumb)
#define fast_is_load_load  true
#define fast_is_load_store false

#undef thumb_block_memory
#define thumb_block_memory(access_type, pre_op, post_op, base_reg)            \
{                                                                             \
  thumb_decode_rlist();                                                       \
  cycle_count += bit_count[reg_list];                                         \
  translation_ptr = fast_thumb_block(translation_ptr,                         \
   fast_is_load_##access_type, base_reg, reg_list,                            \
   fast_block_##pre_op##_##access_type, fast_extra_##post_op, ram_region);    \
  fast_leave_##post_op();                                                     \
}                                                                             \

/* ---------------------------------------------------------------- ARM */
#define fast_wb_pre      false
#define fast_wb_pre_wb   true
#define fast_wb_post     true

/* An immediate offset without writeback goes into the instruction. */
#define fast_direct_pre(kind)     fast_direct_##kind
#define fast_direct_pre_wb(kind)  0
#define fast_direct_post(kind)    0
#define fast_direct_imm           1
#define fast_direct_half_imm      1
#define fast_direct_reg           0
#define fast_direct_half_reg      0
#define fast_offset_imm           offset
#define fast_offset_half_imm      offset
#define fast_offset_reg           0
#define fast_offset_half_reg      0
#define fast_sign_up              1
#define fast_sign_down            -1

#define fast_decode_imm()         arm_decode_data_trans_imm()
#define fast_decode_reg()         arm_decode_data_trans_reg()
#define fast_decode_half_imm()    arm_decode_half_trans_of()
#define fast_decode_half_reg()    arm_decode_half_trans_r()

#define fast_shift_imm(rm)
#define fast_shift_half_imm(rm)
#define fast_shift_reg(rm)        generate_load_offset_sh(rm)
#define fast_shift_half_reg(rm)

#define fast_adjust_imm(adjust_op, dir)      arm_access_memory_imm_##adjust_op(dir)
#define fast_adjust_half_imm(adjust_op, dir) arm_access_memory_imm_##adjust_op(dir)
#define fast_adjust_reg(adjust_op, dir)      arm_access_memory_reg_##adjust_op(dir)
#define fast_adjust_half_reg(adjust_op, dir) arm_access_memory_reg_##adjust_op(dir)

/* A literal in ROM does not change. */
#define fast_literal_store(mem_type, offset_type, dir)                        \
  false                                                                       \

#define fast_literal_load(mem_type, offset_type, dir)                         \
  (fast_direct_##offset_type && rn == REG_PC && !ram_region &&                 \
   ((pc + 8 + fast_sign_##dir * (s32)fast_offset_##offset_type) >> 15) ==     \
   (pc >> 15) && fast_can_fold_##mem_type)                                    \

#define fast_can_fold_u32 1
#define fast_can_fold_u16 0
#define fast_can_fold_s16 0
#define fast_can_fold_u8  0
#define fast_can_fold_s8  0

#define fast_value_load(writeback)                                            \
  _value = arm_to_mips_reg[rd]                                                \

#define fast_value_store(writeback)                                           \
  _value = arm_to_mips_reg[rd];                                               \
  if(rd == rn && (writeback))        /* store the base as it was */           \
  {                                                                           \
    generate_mov(reg_a2, arm_to_mips_reg[rn]);                                \
    _value = reg_a2;                                                          \
  }                                                                           \

#define fast_value_late_load()
#define fast_value_late_store()                                               \
  if(rd == REG_PC)                                                            \
  {                                                                           \
    generate_load_pc(reg_a1, (pc + 12));                                      \
    _value = reg_a1;                                                          \
  }                                                                           \

#define fast_pc_load()  check_store_reg_pc_no_flags(rd)
#define fast_pc_store()

#undef arm_access_memory
#define arm_access_memory(access_type, direction, adjust_op, mem_type,        \
 offset_type)                                                                 \
{                                                                             \
  u32 _base = reg_a0, _value, _off = 0;                                       \
  fast_decode_##offset_type();                                                \
  cycle_count += fast_cycles_##access_type;                                   \
  if(!fast_wb_##adjust_op &&                                                  \
   fast_literal_##access_type(mem_type, offset_type, direction))              \
  {                                                                           \
    u32 _at = pc + 8 + fast_sign_##direction *                                \
     (s32)fast_offset_##offset_type;                                          \
    generate_load_imm(arm_to_mips_reg[rd],                                    \
     fast_literal(pc_address_block, _at));                                    \
  }                                                                           \
  else                                                                        \
  {                                                                           \
    fast_value_##access_type(fast_wb_##adjust_op);                            \
    if(fast_direct_##adjust_op(offset_type) && rn != REG_PC)                  \
    {                                                                         \
      _base = arm_to_mips_reg[rn];                                            \
      _off = fast_sign_##direction * (s32)fast_offset_##offset_type;          \
    }                                                                         \
    else                                                                      \
    {                                                                         \
      fast_shift_##offset_type(rm);                                           \
      fast_adjust_##offset_type(adjust_op, direction);                        \
    }                                                                         \
    fast_value_late_##access_type();                                          \
    fast_##access_type##_##mem_type(_value, _base, _off);                     \
    if(!fast_is_load_##access_type && ram_region && _base != reg_r13)         \
    {                                                                         \
      translation_ptr = fast_watch(translation_ptr, _base, _off, 1);          \
    }                                                                         \
  }                                                                           \
  fast_pc_##access_type();                                                    \
}                                                                             \

static inline u32 fast_literal(u8 *block, u32 at)     /* unaligned literals rotate like any load */
{
  u32 v = readaddress32(block, (at & 0x7FFC)), r = (at & 3) * 8;
  return r ? (v >> r) | (v << (32 - r)) : v;
}

/* LDM/STM. start: first address relative to the base; move: what writeback adds. A loaded PC ends up in a0. */
static u8 *fast_arm_block(u8 *translation_ptr, bool load, u32 rn, u32 list, s32 start, s32 move, u32 pc, u32 stored_pc, bool watch)
{
  u32 base = arm_to_mips_reg[rn], old_base = base, i;
  bool listed = (list >> rn) & 1, down = move < 0;

  if (!load)
  {
    if (listed && move && (list & ((1 << rn) - 1)) == 0)
    {
      generate_mov(reg_a2, base);
      old_base = reg_a2;
    }
  }
  else if (listed)
  {
    generate_mov(reg_a2, base);
    base = reg_a2;
    move = 0;
  }
  if (!load && (list & 0x8000))
  {
    generate_load_pc(reg_a1, (pc + 12));
  }
  if (move)
  {
    mips_emit_addiu(base, base, move);
    start -= move;
  }
  for (i = 0; i < 16; i++)
  {
    if ((list >> i) & 1)
    {
      if (load)
      {
        mips_emit_lw(arm_to_mips_reg[i], base, start);          /* 15 is a0 */
      }
      else
      {
        u32 value = i == 15 ? reg_a1 : i == rn ? old_base : arm_to_mips_reg[i];
        mips_emit_sw(value, base, start);
      }
      start += 4;
    }
  }
  if (watch && !load && !(rn == REG_SP && down))
  {
    i = word_bit_count(list) * 4;
    translation_ptr = fast_watch(translation_ptr, base, start - i, i);
  }
  return translation_ptr;
}

#define fast_start_down_a  (4 - _bytes)
#define fast_start_down_b  (-_bytes)
#define fast_start_no      0
#define fast_start_up      4
#define fast_move_down     (-_bytes)
#define fast_move_up       _bytes
#define fast_move_no       0

#define fast_block_pc_no()   generate_indirect_branch_arm()
#define fast_block_pc_yes()                         /* and the CPSR back */   \
  generate_function_call(execute_spsr_restore);                               \
  generate_indirect_branch_dual()                                             \

#undef arm_block_memory
#define arm_block_memory(access_type, offset_type, writeback_type, s_bit)     \
{                                                                             \
  arm_decode_block_trans();                                                   \
  s32 _bytes = word_bit_count(reg_list) * 4;                                  \
  cycle_count += word_bit_count(reg_list);                                    \
  if(rn == REG_PC || !reg_list)                                               \
  {                                                                           \
    /* nonsense */                                                            \
  }                                                                           \
  else                                                                        \
  {                                                                           \
    translation_ptr = fast_arm_block(translation_ptr,                         \
     fast_is_load_##access_type, rn, reg_list, fast_start_##offset_type,      \
     fast_move_##writeback_type, pc, stored_pc, ram_region);                  \
    if(fast_is_load_##access_type && (reg_list & 0x8000))                     \
    {                                                                         \
      fast_block_pc_##s_bit();                                                \
    }                                                                         \
  }                                                                           \
}                                                                             \

/* ---------------------------------------------------------------- blocks and jumps */
#undef block_prologue_size
#define block_prologue_size   8

#undef generate_vram_interpreter
#define generate_vram_interpreter(type)                                       \
  mips_emit_nop();                                                            \
  mips_emit_nop();                                                            \
  generate_load_imm(reg_a0, pc);                                              \
  mips_emit_j(mips_absolute_offset(execute_vram_##type));                     \
  mips_emit_nop()                                                             \

/* Jumps to an address in a register. From ROM code they go through a small cache of recent targets, and into
 * RAM code only after checking that it has not changed; jumps within RAM code skip that check. */
void mips_indirect_branch_dual_thumb(u32 address);
void mips_indirect_branch_dual_arm(u32 address);
void mips_ram_branch_arm(u32 address);
void mips_ram_branch_thumb(u32 address);
void mips_ram_branch_dual_arm(u32 address);
void mips_ram_branch_dual_thumb(u32 address);

#define indirect_target_arm        (ram_region ? (u32)mips_ram_branch_arm : (u32)mips_indirect_branch_arm)
#define indirect_target_thumb      (ram_region ? (u32)mips_ram_branch_thumb : (u32)mips_indirect_branch_thumb)
#define indirect_target_dual       (ram_region ? (u32)mips_ram_branch_dual_arm : (u32)mips_indirect_branch_dual_arm)
#define indirect_target_dual_thumb (ram_region ? (u32)mips_ram_branch_dual_thumb : (u32)mips_indirect_branch_dual_thumb)
/* From RAM with jal: who jumps matters there, see find_from_ram() */
#define emit_indirect(target)                                                 \
  if (ram_region) { mips_emit_jal(mips_absolute_offset(target)); }            \
  else { mips_emit_j(mips_absolute_offset(target)); }                         \


#undef generate_indirect_branch_cycle_update
#define generate_indirect_branch_cycle_update(type)                           \
  emit_indirect(indirect_target_##type);                                      \
  generate_cycle_update_force()                                               \

#undef generate_indirect_branch_no_cycle_update
#define generate_indirect_branch_no_cycle_update(type)                        \
  emit_indirect(indirect_target_##type);                                      \
  mips_emit_nop()                                                             \

#undef thumb_bx
#define thumb_bx()                                                            \
{                                                                             \
  thumb_decode_hireg_op();                                                    \
  generate_load_reg_pc(reg_a0, rs, 4);                                        \
  generate_indirect_branch_cycle_update(dual_thumb);                          \
}                                                                             \
