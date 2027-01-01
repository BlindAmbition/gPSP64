/* ARM code to N64 code, in the same way as thumb_n64.c does it for Thumb: flags only where somebody looks at them, a
 * compare and its branch in one, the clock checked at the heads of loops. Games keep their sound mixer and interrupt
 * handler in ARM code. Rare instructions go through gpSP's general macros one at a time, see arm_other().
 *
 * The block layout, the lists of exits and the constant in $19 are those of thumb_n64.c. */

enum { A_PLAIN, A_B, A_BL, A_BX, A_EXIT, A_SWI };       /* A_EXIT: something else that loads the PC */

typedef struct
{
  u32 op;
  u8 cond, kind, entry, other;  /* other: arm_other() translates it */
  u8 uses, sets, kills;         /* flags: 8 N, 4 Z, 2 C, 1 V */
  u8 needs;                     /* the ones it uses other than for its condition */
  u8 live;                      /* flags that are looked at after this instruction */
  u8 leaves;                    /* the game may continue elsewhere after it (interrupt, DMA, halt, changed code) */
  s16 target;                   /* instruction in this block that it branches to, or -1 */
  u32 to;                       /* GBA address it branches to */
  u32 writes;                   /* registers */
} arm_op;

#define MAX_ARM_BLOCK (MAX_BLOCK_SIZE - 2)
static arm_op aops[MAX_ARM_BLOCK + 1];
static u32 track_reg;           /* N64 register whose value has the sign and zero of the N and Z flags, or 0 */

#define P(op) (translation_ptr = put(translation_ptr, (op)))
#define R(n) arm_to_mips_reg[n]
#define arm_ror(v, n) ((n) ? ((v) >> (n)) | ((v) << (32 - (n))) : (v))

/* ---------------------------------------------------------------- taking an instruction apart */
static void arm_look(u32 op, u32 pc, arm_op *t)
{
  u32 cond = op >> 28, s = op >> 20 & 1, alu = op >> 21 & 15, rd = op >> 12 & 15, rn = op >> 16 & 15, load = s;
  u32 uses = 0, sets = 0, kills = 0, writes = 0;
  bool imm = op >> 25 & 1, leaves = false;

  t->op = op;
  t->cond = cond;
  t->kind = A_PLAIN;
  t->entry = 0;
  t->other = 0;
  t->target = -1;
  t->to = 0;
  switch (op >> 25 & 7)
  {
    case 0:
      if ((op & 0x90) == 0x90)
      {
        if (op & 0x60)                                  /* halfwords and signed bytes */
        {
          bool wb = !(op >> 24 & 1) || (op >> 21 & 1);
          if (load) writes |= 1 << rd;
          if (wb) writes |= 1 << rn;
          if (load && rd == 15) t->kind = A_EXIT;
          leaves = !load;
          t->other = rd == 15 || rn == 15 || (!load && ((op & 0x60) != 0x20 || (wb && rd == rn))) || (!(op >> 24 & 1) && (op >> 21 & 1)) ||
                     (!(op >> 22 & 1) && (op & 15) == 15);
        }
        else if (!(op & 0x0FC00000))                    /* MUL, MLA */
        {
          writes = 1 << rn;
          if (s) sets = kills = 12;
          t->other = rn == 15 || rd == 15;
        }
        else if ((op & 0x0F800000) == 0x00800000)       /* 64-bit results */
        {
          writes = 1 << rn | 1 << rd;
          if (s) sets = kills = 12;
          t->other = 1;
        }
        else                                            /* SWP */
        {
          writes = 1 << rd;
          t->other = 1;
        }
        break;
      }
      /* fall through */
    case 1:
      if ((op & 0x01900000) == 0x01000000)
      {
        if ((op & 0x0FFFFFF0) == 0x012FFF10)
        {
          t->kind = A_BX;
          uses = 15;
        }
        else                                            /* MRS, MSR */
        {
          t->other = 1;
          uses = sets = 15;
          if (!(op >> 21 & 1)) writes = 1 << rd;
        }
        break;
      }
      {
        bool test = alu >> 2 == 2, logic = 0xF303 >> alu & 1, by_reg = !imm && (op >> 4 & 1), rrx = !imm && (op & 0xFF0) == 0x60;
        if (!test) writes = 1 << rd;
        if (logic)
        {
          sets = kills = 12;
          if (imm ? op >> 8 & 15 : by_reg || (op & 0xFF0)) sets |= 2;
          if (imm ? op >> 8 & 15 : !by_reg && (op & 0xFF0)) kills |= 2;
          if (by_reg) uses |= 2;                        /* a shift by nothing keeps the carry */
        }
        else
          sets = kills = 15;
        if (alu >= 5 && alu <= 7) uses |= 2;
        if (rrx) uses |= 2;
        if (!s) { sets = kills = 0; if (logic && by_reg) uses &= ~2; }
        t->other = by_reg || (alu >= 5 && alu <= 7 && (s || alu == 7)) || rd == 15 || (rrx && (op & 15) == 15);
        if (rd == 15)
        {
          uses = 15;
          if (!test) t->kind = A_EXIT;
          else sets = 15;
        }
      }
      break;
    case 2:
    case 3:                                             /* words and bytes */
    {
      bool pre = op >> 24 & 1, wb = !pre || (op >> 21 & 1);
      if (load) writes |= 1 << rd;
      if (wb) writes |= 1 << rn;
      if (load && rd == 15) t->kind = A_EXIT;
      leaves = !load;
      if (imm && (op & 0xFF0) == 0x60) uses |= 2;
      t->other = rd == 15 || (rn == 15 && (wb || !load || imm)) || (!load && wb && rd == rn) || (!pre && (op >> 21 & 1)) ||
                 (imm && ((op >> 4 & 1) || (op & 15) == 15 || (op & 0xFF0) == 0x60));
      break;
    }
    case 4:                                             /* LDM, STM */
      t->other = 1;
      if (load) writes = op & 0xFFFF;
      if (op >> 21 & 1) writes |= 1 << rn;
      if (load && (op & 0x8000)) t->kind = A_EXIT;
      if (op >> 22 & 1 || t->kind == A_EXIT) uses = 15;
      break;
    case 5:
      t->kind = op >> 24 & 1 ? A_BL : A_B;
      t->to = pc + 8 + ((s32)(op << 8) >> 6);
      if (op >> 24 & 1) { writes = 1 << 14; uses = 15; }
      break;
    case 6:                                             /* coprocessors: there are none */
      t->other = 1;
      break;
    case 7:
      if (!(op >> 24 & 1) || is_div_swi(op >> 16 & 0xFF) || is_copy_swi(op >> 16 & 0xFF, pc))
      {
        t->other = 1;
        writes = 0xFFFF;
      }
      else
      {
        t->kind = A_SWI;
        uses = 15;
        writes = 0xFFFF;
      }
      break;
  }
  if (t->kind == A_BX || t->kind == A_EXIT)
    uses = 15;
  t->needs = uses;
  if (cond == 15)                                       /* never */
  {
    t->kind = A_PLAIN;
    t->other = 0;
    uses = sets = kills = writes = t->needs = 0;
  }
  else if (cond < 14)
  {
    uses |= cond_uses[cond];
    kills = 0;
  }
  t->uses = uses;
  t->sets = sets;
  t->kills = kills;
  t->writes = writes;
  t->leaves = (leaves || t->other) && cond != 15;
}

#define flags_into(t) (((t)->live & ~(t)->kills) | (t)->uses)   /* the ones that matter before it */

/* Is it enough to remember that N and Z are those of a value in register r (or in a flag register of their own, r < 0)? Only
 * if all that look at them do so by EQ, NE, MI or PL, in a straight line from here, while r still has that value. */
static bool arm_can_track(u32 i, u32 count, u32 want, s32 r)
{
  bool gone = false;
  u32 j;
  want &= 12;
  if (aops[i].cond < 14)
    return false;
  for (j = i + 1; j < count; j++)
  {
    const arm_op *t = &aops[j];
    if (!(flags_into(t) & want))
      return true;
    if (gone || t->entry || (t->needs & want) || (t->sets & want && !(t->kills & want)))
      return false;
    if (t->cond < 14 && cond_uses[t->cond] & want && (t->cond & 14) != 0 && (t->cond & 14) != 4)
      return false;
    if (t->kind == A_B)
    {
      if (t->target < 0 || flags_into(&aops[t->target]) & want)
        return false;
      if (t->cond == 14)
        return true;
    }
    else if (t->kind != A_PLAIN || (t->leaves && t->live & want))
      return false;
    if (r >= 0 && t->writes >> r & 1)
      gone = true;
  }
  return false;
}

/* ---------------------------------------------------------------- gpSP's way, for one instruction */
__attribute__((minsize)) static u8 *arm_other(u8 *translation_ptr, u32 pc, bool ram_region, u32 *cycles)
{
  u32 opcode, condition, last_condition = 0x0E, pc_region = pc >> 15, new_pc_region, cycle_count = *cycles, flag_status = 0xF;
  u32 stored_pc = pc + 0x10000000;                      /* far away, so that addresses are always loaded whole */
  u32 block_data_position = MAX_BLOCK_SIZE - 1, block_exit_position = 0;
  u8 *pc_address_block = (u8 *)code_page(pc), *backpatch_address = NULL, *update_trampoline = translation_ptr;

  block_data[block_data_position].condition = 0x0E;     /* the caller deals with it */
  translate_arm_instruction();
  (void)flag_status; (void)block_exit_position; (void)stored_pc; (void)backpatch_address;
  *cycles = cycle_count;
  return translation_ptr;
}

/* ---------------------------------------------------------------- data processing */
typedef struct { s32 reg; u32 imm; } operand;           /* an N64 register, or a number if that is negative */

/* The second operand. carry: C is wanted. to: a register that can be used for the result. */
static u8 *arm_operand(u8 *translation_ptr, u32 op, u32 pc, bool carry, u32 to, operand *o)
{
  u32 rm = op & 15, type = op >> 5 & 3, n = op >> 7 & 31, r = R(rm);
  if (op >> 25 & 1)
  {
    n = (op >> 8 & 15) * 2;
    o->reg = -1;
    o->imm = arm_ror(op & 0xFF, n);
    if (carry && n) { mips_emit_addiu(reg_c_cache, reg_zero, o->imm >> 31); }
    return translation_ptr;
  }
  if (rm == 15)
  {
    generate_load_imm(reg_a0, (pc + 8));
    r = reg_a0;
  }
  o->reg = r;
  if (!type && !n)
    return translation_ptr;
  o->reg = to;
  if (type == 3 && !n)                                  /* RRX */
  {
    mips_emit_sll(reg_temp, reg_c_cache, 31);
    if (carry) { mips_emit_andi(reg_c_cache, r, 1); }
    mips_emit_srl(to, r, 1);
    mips_emit_or(to, to, reg_temp);
    return translation_ptr;
  }
  if (carry)
  {
    u32 bit = type == 0 ? 32 - n : n ? n - 1 : 31;
    mips_emit_srl(reg_c_cache, r, bit);
    if (bit != 31) { mips_emit_andi(reg_c_cache, reg_c_cache, 1); }
  }
  switch (type)
  {
    case 0: mips_emit_sll(to, r, n); break;
    case 1: if (n) { mips_emit_srl(to, r, n); } else { generate_mov(to, reg_zero); } break;
    case 2: mips_emit_sra(to, r, n ? n : 31); break;
    default:
      mips_emit_sll(reg_temp, r, 32 - n);
      mips_emit_srl(to, r, n);
      mips_emit_or(to, to, reg_temp);
      break;
  }
  return translation_ptr;
}

/* A number that does not fit into an instruction goes to a register. */
static u8 *operand_reg(u8 *translation_ptr, operand *o, u32 to)
{
  if (o->reg < 0)
  {
    if (!o->imm)
      o->reg = reg_zero;
    else
    {
      generate_load_imm(to, o->imm);
      o->reg = to;
    }
  }
  return translation_ptr;
}
#define fits(o) ((o)->reg >= 0 || (s32)(o)->imm + 32767u <= 65534u)

static u8 *arm_and(u8 *translation_ptr, u32 d, u32 a, u32 k)
{
  u32 top = 0;
  if (k == 0xFFFFFFFF) { if (d != a) { generate_mov(d, a); } return translation_ptr; }
  if (k <= 0xFFFF) { mips_emit_andi(d, a, k); return translation_ptr; }
  while (top < 32 && !(k >> (31 - top) & 1)) top++;
  if (k == 0xFFFFFFFF >> top)                           /* the lower bits */
  {
    mips_emit_sll(d, a, top);
    mips_emit_srl(d, d, top);
    return translation_ptr;
  }
  if (!(~k & (~k + 1)))                                 /* the upper bits */
  {
    u32 low = 0;
    while (!(k >> low & 1)) low++;
    if (low > 15)
    {
      mips_emit_lui(reg_temp, k >> 16);
      mips_emit_and(d, a, reg_temp);
      return translation_ptr;
    }
    mips_emit_addiu(reg_temp, reg_zero, k);
    mips_emit_and(d, a, reg_temp);
    return translation_ptr;
  }
  mips_emit_lui(reg_temp, k >> 16);
  if (k & 0xFFFF) { mips_emit_ori(reg_temp, reg_temp, k & 0xFFFF); }
  mips_emit_and(d, a, reg_temp);
  return translation_ptr;
}

/* AND, EOR, ORR, MOV, BIC, MVN, TST and TEQ, without the flags */
static u8 *arm_logic(u8 *translation_ptr, u32 alu, u32 d, u32 a, operand *o)
{
  if (o->reg < 0)
  {
    u32 k = o->imm;
    switch (alu)
    {
      case 0: case 8: return arm_and(translation_ptr, d, a, k);
      case 14: return arm_and(translation_ptr, d, a, ~k);
      case 13: generate_load_imm(d, k); return translation_ptr;
      case 15: k = ~k; generate_load_imm(d, k); return translation_ptr;
      default:                                          /* EOR, TEQ, ORR */
        if (k > 0xFFFF)
        {
          mips_emit_lui(reg_temp, k >> 16);
          if (k & 0xFFFF) { mips_emit_ori(reg_temp, reg_temp, k & 0xFFFF); }
          if (alu == 12) { mips_emit_or(d, a, reg_temp); } else { mips_emit_xor(d, a, reg_temp); }
        }
        else if (alu == 12) { mips_emit_ori(d, a, k); }
        else { mips_emit_xori(d, a, k); }
        return translation_ptr;
    }
  }
  switch (alu)
  {
    case 0: case 8: mips_emit_and(d, a, o->reg); break;
    case 1: case 9: mips_emit_xor(d, a, o->reg); break;
    case 12: mips_emit_or(d, a, o->reg); break;
    case 13: if ((s32)d != o->reg) { generate_mov(d, o->reg); } break;
    case 14: mips_emit_nor(reg_temp, o->reg, reg_zero); mips_emit_and(d, a, reg_temp); break;
    default: mips_emit_nor(d, o->reg, reg_zero); break;
  }
  return translation_ptr;
}

/* The outcome of a - b as a condition, worked out before a or b changes. x: a register to use. */
static u8 *test_of_sub(u8 *translation_ptr, u32 cond, u32 a, const operand *b, u32 x, test *q)
{
  bool zero = b->reg < 0 && !b->imm;
  s32 k = (s32)b->imm;
  q->rt = 0;
  q->rs = x;
  switch (cond & 14)
  {
    case 0:
      q->type = B_EQ;
      if (zero) q->rs = a;
      else if (b->reg >= 0) { q->rs = a; q->rt = b->reg; }
      else { mips_emit_addiu(x, a, -k); }
      break;
    case 2:
      q->type = B_EQ;
      if (zero) q->rs = 0;
      else if (b->reg < 0) { mips_emit_sltiu(x, a, k); } else { mips_emit_sltu(x, a, b->reg); }
      break;
    case 4:
      q->type = B_LTZ;
      if (zero) q->rs = a;
      else if (b->reg < 0) { mips_emit_addiu(x, a, -k); } else { mips_emit_subu(x, a, b->reg); }
      break;
    case 8:
      q->type = B_NE;
      if (zero) q->rs = a;
      else if (b->reg < 0 && k != -1) { q->type = B_EQ; mips_emit_sltiu(x, a, k + 1); }
      else if (b->reg < 0) q->rs = 0;                   /* nothing is above that */
      else { mips_emit_sltu(x, b->reg, a); }
      break;
    case 10:
      q->type = B_EQ;
      if (zero) { q->type = B_GEZ; q->rs = a; }
      else if (b->reg < 0) { mips_emit_slti(x, a, k); } else { mips_emit_slt(x, a, b->reg); }
      break;
    default:
      q->type = B_NE;
      if (zero) { q->type = B_GTZ; q->rs = a; }
      else if (b->reg < 0) { q->type = B_EQ; mips_emit_slti(x, a, k + 1); }
      else { mips_emit_slt(x, b->reg, a); }
      break;
  }
  if (cond & 1)
    *q = test_not(*q);
  return translation_ptr;
}

/* fuse: the condition (0-13) of a branch right behind this instruction, or -1. If it could be worked out, *q has it. */
static u8 *arm_data(u8 *translation_ptr, u32 i, u32 count, u32 pc, u32 want, s32 fuse, test *q, bool *fused)
{
  const arm_op *t = &aops[i];
  u32 op = t->op, alu = op >> 21 & 15, rn = op >> 16 & 15, rd = op >> 12 & 15, a = R(rn), d = R(rd), res;
  bool logic = 0xF303 >> alu & 1, only_test = alu >> 2 == 2, one = alu == 13 || alu == 15;
  operand b;

  *fused = false;
  /* MOV and MVN can use the destination on the way; the others must not touch it before they have read rn */
  translation_ptr = arm_operand(translation_ptr, op, pc, logic && want & 2, one ? d : reg_a1, &b);
  if (rn == 15 && !one)
  {
    generate_load_imm(reg_a2, (pc + 8));
    a = reg_a2;
  }
  if (logic)
  {
    u32 kind = fuse >= 0 ? (u32)fuse & 14 : 0;
    bool use = fuse >= 0 && (kind == 0 || kind == 4);   /* the branch can look at the result */
    res = d;
    if (only_test)
    {
      if (!use && !(want & 12))
        return translation_ptr;                         /* nobody cares */
      res = use && !(want & 12) ? reg_a1 : !use && arm_can_track(i, count, want, -1) ? reg_z_cache : reg_a1;
    }
    translation_ptr = arm_logic(translation_ptr, alu, res, a, &b);
    if (use)
    {
      q->type = kind == 0 ? B_EQ : B_LTZ;
      q->rs = res;
      q->rt = 0;
      if (fuse & 1) *q = test_not(*q);
      *fused = true;
    }
    if (want & 12)
    {
      if (res == reg_z_cache || (!only_test && fuse < 0 && arm_can_track(i, count, want, rd)))
        track_reg = res;
      else
        translation_ptr = flags_of_result(translation_ptr, want, res);
    }
    return translation_ptr;
  }

  switch (alu)
  {
    case 2: case 3: case 10:                            /* SUB, RSB, CMP */
    {
      u32 kind = fuse >= 0 ? (u32)fuse & 14 : 0;
      operand x = { (s32)a, 0 };
      if (!fits(&b)) translation_ptr = operand_reg(translation_ptr, &b, reg_a1);
      if (alu == 3)                                     /* the other way round */
      {
        operand y = x;
        translation_ptr = operand_reg(translation_ptr, &b, reg_a1);
        x = b;
        b = y;
      }
      a = x.reg;
      if (fuse >= 0 && kind != 6)
      {
        *fused = true;
        if (alu != 10 && (kind == 0 || kind == 4))      /* from the result, below */
          q->type = kind == 0 ? B_EQ : B_LTZ, q->rs = d, q->rt = 0, *q = fuse & 1 ? test_not(*q) : *q;
        else
          translation_ptr = test_of_sub(translation_ptr, fuse, a, &b, reg_rv, q);
      }
      if (alu == 10)
      {
        if (want == (want & 12) && want && fuse < 0 && arm_can_track(i, count, want, -1))
        {
          if (b.reg < 0) { mips_emit_addiu(reg_z_cache, a, -b.imm); } else { mips_emit_subu(reg_z_cache, a, b.reg); }
          track_reg = reg_z_cache;
          return translation_ptr;
        }
        return flags_of_sub(translation_ptr, want, a, b.reg, b.imm, -1);
      }
      if (want && !(want & 3) && fuse < 0 && arm_can_track(i, count, want, rd))
      {
        want = 0;
        track_reg = d;
      }
      return sub_with_flags(translation_ptr, want, d, a, b.reg, b.imm);
    }
    case 4: case 11:                                    /* ADD, CMN */
    {
      u32 kind = fuse >= 0 ? (u32)fuse & 14 : 0, before = want;
      res = alu == 11 ? reg_a0 : d;
      if (!fits(&b)) translation_ptr = operand_reg(translation_ptr, &b, reg_a1);
      if (fuse >= 0 && (kind == 0 || kind == 4 || kind == 2))
      {
        *fused = true;
        if (kind == 2) before |= 2;
        q->type = kind == 0 ? B_EQ : kind == 4 ? B_LTZ : B_NE;
        q->rs = kind == 2 ? reg_c_cache : res;
        q->rt = 0;
        if (fuse & 1) *q = test_not(*q);
      }
      else if (alu == 4 && want && !(want & 3) && fuse < 0 && arm_can_track(i, count, want, rd))
      {
        before = 0;
        track_reg = d;
      }
      if ((before & 3) == 2 && b.reg >= 0 && b.reg != (s32)res && res == a)     /* the carry needs only one that stays */
      {
        mips_emit_addu(res, a, b.reg);
        mips_emit_sltu(reg_c_cache, res, b.reg);
        return flags_of_result(translation_ptr, before, res);
      }
      return add_with_flags(translation_ptr, before, res, a, b.reg, b.imm);
    }
    case 5:                                             /* ADC, SBC without flags */
      if (b.reg < 0 && fits(&b)) { mips_emit_addiu(reg_temp, a, b.imm); }
      else { translation_ptr = operand_reg(translation_ptr, &b, reg_a1); mips_emit_addu(reg_temp, a, b.reg); }
      mips_emit_addu(d, reg_temp, reg_c_cache);
      return translation_ptr;
    default:
      if (b.reg < 0 && fits(&b)) { mips_emit_addiu(reg_temp, a, -b.imm); }
      else { translation_ptr = operand_reg(translation_ptr, &b, reg_a1); mips_emit_subu(reg_temp, a, b.reg); }
      mips_emit_addu(reg_temp, reg_temp, reg_c_cache);
      mips_emit_addiu(d, reg_temp, -1);
      return translation_ptr;
  }
}

/* ---------------------------------------------------------------- memory */
static u8 *arm_memory(u8 *translation_ptr, const arm_op *t, u32 pc, bool ram_region, u32 *cycles)
{
  u32 op = t->op, rn = op >> 16 & 15, rd = op >> 12 & 15, base = R(rn), value = R(rd), size, off_reg = 0;
  bool half = !(op >> 26 & 1), load = op >> 20 & 1, up = op >> 23 & 1, pre = op >> 24 & 1, wb = !pre || (op >> 21 & 1), sign = false;
  s32 offset = 0, low = LOW(rn);

  if (half)
  {
    u32 k = op >> 5 & 3;
    size = k == 2 ? 0 : 1;
    sign = k != 1;
    if (op >> 22 & 1) offset = (op >> 4 & 0xF0) | (op & 15);
    else off_reg = R(op & 15);
  }
  else
  {
    size = op >> 22 & 1 ? 0 : 2;
    if (op >> 25 & 1)
    {
      operand o;
      translation_ptr = arm_operand(translation_ptr, op & ~(1 << 25), pc, false, reg_a1, &o);
      off_reg = o.reg;
    }
    else
      offset = op & 0xFFF;
  }
  if (!up) offset = -offset;
  *cycles += load ? 2 : 1;

  if (rn == 15)                                         /* loads only: something in the code */
  {
    u32 at = pc + 8 + offset;
    if (!off_reg && !ram_region && size == 2 && at >> 15 == pc >> 15)
    {
      generate_load_imm(value, fast_literal((u8 *)code_page(at), at));
      return translation_ptr;
    }
    if (off_reg)
    {
      generate_load_imm(reg_a0, (pc + 8));
      if (up) { mips_emit_addu(reg_a0, reg_a0, off_reg); } else { mips_emit_subu(reg_a0, reg_a0, off_reg); }
    }
    else
    {
      generate_load_imm(reg_a0, at);
    }
    return fast_load(translation_ptr, size, sign, value, reg_a0, 0);
  }

  if (off_reg)
  {
    if (!pre)                                           /* the offset is for later */
    {
      if (load && (rd == rn || (off_reg != value && off_reg != reg_a1)))        /* a load may use up reg_a1 */
      {
        translation_ptr = thumb_load(translation_ptr, size, sign, value, base, 0, low);
        if (rd != rn)
        {
          if (up) { mips_emit_addu(base, base, off_reg); } else { mips_emit_subu(base, base, off_reg); }
        }
        return translation_ptr;
      }
      generate_mov(reg_a0, base);
      if (up) { mips_emit_addu(base, base, off_reg); } else { mips_emit_subu(base, base, off_reg); }
      base = reg_a0;
    }
    else
    {
      u32 to = wb && !(load && rd == rn) ? base : reg_a0;
      if (up) { mips_emit_addu(to, base, off_reg); } else { mips_emit_subu(to, base, off_reg); }
      base = to;
      low = -1;
    }
    offset = 0;
  }
  else if (!pre)
  {
    if (load)
    {
      translation_ptr = thumb_load(translation_ptr, size, sign, value, base, 0, low);
      if (rd != rn && offset) { mips_emit_addiu(base, base, offset); }
      return translation_ptr;
    }
    if (size == 2)                                      /* the store comes last, see mips_fast.h */
    {
      mips_emit_addiu(base, base, offset);
      offset = -offset;
    }
    else
    {
      generate_mov(reg_a0, base);
      mips_emit_addiu(base, base, offset);
      base = reg_a0;
      offset = 0;
    }
  }
  else if (wb && !(load && rd == rn) && offset)
  {
    mips_emit_addiu(base, base, offset);
    if (low >= 0) low = (low + offset) & 3;
    offset = 0;
  }

  if (load)
    return thumb_load(translation_ptr, size, sign, value, base, offset, low);
  translation_ptr = thumb_store(translation_ptr, size, value, base, offset, low);
  if (ram_region && base != reg_r13)
    translation_ptr = fast_watch(translation_ptr, base, offset, 1);
  return translation_ptr;
}

/* ---------------------------------------------------------------- the translator */
__attribute__((noinline)) bool translate_block_arm(u32 pc, bool ram_region)
{
  u32 start_pc = pc & ~3, count = 0, exits = 0, fixes = 0, waits = 0, cycle_count = 0, i, k;
  u8 *translation_ptr, *limit, *start, *code_end, *slot = NULL;
  bool closed = false, again;

  pc &= ~3;
  translate_vram_entry(arm);            /* code in video memory is interpreted */

  /* what is there? */
  while (1)
  {
    arm_op *t = &aops[count];
    arm_look(address32(code_page(pc), pc & 0x7FFC), pc, t);
    pc += 4;
    count++;
    if (t->kind == A_B || t->kind == A_BL)
      exits++;
    if (t->kind != A_PLAIN && t->cond == 14)
    {
      /* go on if something further up jumps right behind this */
      for (i = 0; i + 1 < count; i++)
        if (aops[i].kind == A_B && aops[i].to == pc)
          break;
      if (i + 1 >= count)
      {
        closed = true;
        break;
      }
    }
    if (count == MAX_ARM_BLOCK || exits >= MAX_THUMB_EXITS || pc == 0x3007FF0 || pc == 0x203FFFF0 || (ram_region && ram_split(pc, 4)))
      break;
  }

  /* where do the branches go? */
  for (i = 0; i < count; i++)
  {
    arm_op *t = &aops[i];
    if (t->kind != A_B)
      continue;
    k = (t->to - start_pc) >> 2;
    if (k < count)
    {
      t->target = k;
      aops[k].entry |= k <= i ? T_CHECK : T_LABEL;
    }
  }

  /* Which flags matter? Loops need a second look. A store might change the code behind it, but not in a way that suddenly
   * makes use of flags the old code had no use for. */
  for (i = 0; i <= count; i++)
    aops[i].live = 15;
  for (k = 0, again = true; again && k < 5; k++)
  {
    u32 live = 15;
    again = false;
    for (i = count; i-- > 0; )
    {
      arm_op *t = &aops[i];
      if (t->kind == A_B)
      {
        u32 there = t->target >= 0 ? flags_into(&aops[t->target]) : 15;
        live = t->cond == 14 ? there : live | there;
      }
      else if (t->kind != A_PLAIN)
        live = 15;
      if (t->live != live)
      {
        t->live = live;
        again = true;
      }
      live = flags_into(t);
    }
  }

  if (ram_region)
  {
    translation_ptr = ram_translation_ptr;
    limit = &ram_translation_cache[RAM_TRANSLATION_CACHE_SIZE - TRANSLATION_CACHE_LIMIT_THRESHOLD];
  }
  else
  {
    translation_ptr = rom_translation_ptr;
    limit = rom_part_limit;
  }

  start = translation_ptr;
  mips_emit_jal(mips_absolute_offset(mips_update_entry));
  mips_emit_nop();
  P(OP_I(mips_opcode_regimm, reg_cycles, 0, -3));       /* bltz, back to the jal */
  slot = translation_ptr;
  mips_emit_nop();
  known_mask = 0;
  track_reg = 0;

#define ARM_INSIDE(index, condition) do {                                     \
    thumb_fixes[fixes].site = translation_ptr;                                \
    thumb_fixes[fixes++].target = (index);                                    \
    P(branch_word((condition), 0));                                           \
  } while (0)

  exits = 0;
  for (i = 0, pc = start_pc; i < count; i++, pc += 4)
  {
    arm_op *t = &aops[i];
    u32 op = t->op, want = t->live & t->sets;
    u8 *first;

    if (t->entry)
    {
      FLUSH_CYCLES();
      known_mask = 0;
      track_reg = 0;
      slot = NULL;
      if (t->entry & T_CHECK)           /* time to stop? (the way out is at the end of the block) */
      {
        thumb_waits[waits].site = translation_ptr;
        thumb_waits[waits].bases = -1;
        thumb_waits[waits++].pc = pc;
        P(OP_I(mips_opcode_regimm, reg_cycles, 0, 0));
        slot = translation_ptr;
        mips_emit_nop();
      }
    }
    first = translation_ptr;
    block_data[i].block_offset = translation_ptr;
    cycle_count += code_cycles[pc >> 24][1];
    if (t->cond == 15)
      goto next;

    if (t->kind == A_B || (t->kind == A_BL && t->cond == 14))
    {
      if (t->kind == A_BL)
      {
        u32 back = pc + 4;
        mips_emit_lui(reg_r14, back >> 16);
        mips_emit_ori(reg_r14, reg_r14, back & 0xFFFF);
      }
      if (t->cond == 14)
      {
        if (t->target >= 0 && t->kind == A_B)
        {
          test q = { B_ALWAYS, 0, 0 };
          ARM_INSIDE(t->target, q);
        }
        else
          EXIT_TO(t->to);
        SLOT_CYCLES();
      }
      else
      {
        test q;
        if (track_reg && ((t->cond & 14) == 0 || (t->cond & 14) == 4))
        {
          q.type = (t->cond & 14) == 0 ? B_EQ : B_LTZ;
          q.rs = track_reg;
          q.rt = 0;
          if (t->cond & 1) q = test_not(q);
        }
        else
          translation_ptr = test_flags(translation_ptr, t->cond, &q);
      branch:
        if (t->target >= 0)
        {
          ARM_INSIDE(t->target, q);
          SLOT_CYCLES();
        }
        else
        {
          P(branch_word(test_not(q), 3));
          SLOT_CYCLES();
          EXIT_TO(t->to);
          mips_emit_nop();
        }
        goto next;

        if (0)
        {
      fuse:                             /* a flag setter with a conditional branch right behind it */
          {
            arm_op *b = &aops[i + 1];
            u32 there = b->target >= 0 ? flags_into(&aops[b->target]) : 15;
            bool fused;
            want = t->sets & (there | b->live);
            track_reg = 0;
            translation_ptr = arm_data(translation_ptr, i, count, pc, want, b->cond, &q, &fused);
            known_mask &= ~t->writes;
            i++;
            pc += 4;
            t = b;
            op = t->op;
            block_data[i].block_offset = translation_ptr;
            cycle_count += code_cycles[pc >> 24][1];
            if (!fused)
              fatal("RECOMPILER", "branch at %08x", pc);
            goto branch;
          }
        }
      }
      goto next;
    }

    /* plain ones, one after the other as long as the condition is the same */
    {
      u8 *skip = NULL, *body;
      u32 cond = t->cond, first_cond = i;
      test q;

      if (cond < 14)
      {
        if (track_reg && ((cond & 14) == 0 || (cond & 14) == 4))
        {
          q.type = (cond & 14) == 0 ? B_EQ : B_LTZ;
          q.rs = track_reg;
          q.rt = 0;
          if (cond & 1) q = test_not(q);
        }
        else
          translation_ptr = test_flags(translation_ptr, cond, &q);
        skip = translation_ptr;
        P(branch_word(test_not(q), 0));
        if (t->kind != A_PLAIN) { SLOT_CYCLES(); } else { mips_emit_nop(); }
      }
      body = translation_ptr;
      while (1)
      {
        bool data = !t->other && (op >> 26 & 3) == 0 && ((op & 0x90) != 0x90 || op >> 25 & 1) && t->kind == A_PLAIN;
        u32 knows = 0, value = 0;

        if (data && cond == 14 && t->sets && i + 1 < count && aops[i + 1].kind == A_B && aops[i + 1].cond < 14 && !aops[i + 1].entry)
        {
          u32 alu = op >> 21 & 15, c = aops[i + 1].cond & 14;
          bool logic = 0xF303 >> alu & 1;
          if (alu < 5 || alu >= 8)
            if (logic ? c == 0 || c == 4 : alu == 4 || alu == 11 ? c == 0 || c == 4 || c == 2 : c != 6)
              goto fuse;
        }
        if (t->sets && !(cond < 14))
          track_reg = 0;
        want = t->live & t->sets;
        if (data)
        {
          u32 alu = op >> 21 & 15;
          bool fused;
          if (cond == 14 && op >> 25 & 1)
          {
            u32 v = arm_ror(op & 0xFF, (op >> 8 & 15) * 2), rn = op >> 16 & 15, x = rn == 15 ? pc + 8 : known[rn];
            knows = alu == 13 || ((alu == 4 || alu == 2) && (rn == 15 || KNOWS(rn)));
            value = alu == 13 ? v : alu == 4 ? x + v : x - v;
          }
          translation_ptr = arm_data(translation_ptr, i, count, pc, want, -1, &q, &fused);
        }
        else if (t->other)
        {
          track_reg = 0;
          if (t->kind == A_EXIT && cond == 14) FLUSH_CYCLES();
          translation_ptr = arm_other(translation_ptr, pc, ram_region, &cycle_count);
          if (t->kind == A_EXIT) cycle_count = 0;
        }
        else if (t->kind == A_BX)
        {
          if ((op & 15) == 15) { generate_load_imm(reg_a0, (pc + 8)); } else { generate_mov(reg_a0, R(op & 15)); }
          emit_indirect(indirect_target_dual);
          SLOT_CYCLES();
        }
        else if (t->kind == A_BL)       /* a conditional one */
        {
          u32 back = pc + 4;
          mips_emit_lui(reg_r14, back >> 16);
          mips_emit_ori(reg_r14, reg_r14, back & 0xFFFF);
          EXIT_TO(t->to);
          mips_emit_nop();
        }
        else if (t->kind == A_SWI)
        {
          mips_emit_lui(reg_a0, (pc + 4) >> 16);
          mips_emit_jal(mips_absolute_offset(execute_swi));
          mips_emit_ori(reg_a0, reg_a0, (pc + 4) & 0xFFFF);
          mips_emit_j(mips_absolute_offset(bios_swi_entrypoint));
          SLOT_CYCLES();
        }
        else if ((op >> 25 & 7) == 0 && !(op & 0x60) && (op & 0x90) == 0x90)      /* MUL, MLA */
        {
          u32 d = R(op >> 16 & 15);
          mips_emit_multu(R(op & 15), R(op >> 8 & 15));
          if (op >> 21 & 1)
          {
            mips_emit_mflo(reg_temp);
            mips_emit_addu(d, reg_temp, R(op >> 12 & 15));
          }
          else
          {
            mips_emit_mflo(d);
          }
          cycle_count += op >> 21 & 1 ? 3 : 2;
          translation_ptr = flags_of_result(translation_ptr, want, d);
        }
        else
        {
          if (cond == 14 && (op >> 16 & 15) == 15 && !(op >> 25 & 1) && (op >> 26 & 1) && !(op >> 22 & 1) && !ram_region)
          {
            u32 at = pc + 8 + (op >> 23 & 1 ? (s32)(op & 0xFFF) : -(s32)(op & 0xFFF));
            knows = at >> 15 == pc >> 15;
            value = knows ? fast_literal((u8 *)code_page(at), at) : 0;
          }
          translation_ptr = arm_memory(translation_ptr, t, pc, ram_region, &cycle_count);
        }
        known_mask &= ~t->writes;
        if (knows)
          KNOW(op >> 12 & 15, value);
        if (track_reg && track_reg != reg_z_cache)
          for (k = 0; k < 15; k++)
            if (t->writes >> k & 1 && R(k) == track_reg && !(data && t->sets && cond == 14))
              track_reg = 0;

        if (cond == 14 || i + 1 >= count || t->sets || t->kind != A_PLAIN || aops[i + 1].cond != cond || aops[i + 1].entry ||
            aops[i + 1].kind != A_PLAIN || translation_ptr - body > 400)
          break;
        i++;
        pc += 4;
        t = &aops[i];
        op = t->op;
        block_data[i].block_offset = translation_ptr;
        cycle_count += code_cycles[pc >> 24][1];
      }

      if (skip)
      {
        if (translation_ptr == body + 4 && i == first_cond && !t->other && t->kind == A_PLAIN && *(u32 *)body >> 26 < 0x20)
        {
          /* a single calculation: into the slot of a branch that skips it if it is not taken */
          u32 w = branch_word(q, 1), o = w >> 26;
          *(u32 *)skip = o == mips_opcode_regimm ? w | 2 << 16 : w | 0x14 << 26;
          *(u32 *)(skip + 4) = *(u32 *)body;
          translation_ptr -= 4;
        }
        else
        {
          if (t->kind == A_PLAIN && cycle_count)
          {
            *(u32 *)(skip + 4) = OP_I(mips_opcode_addiu, reg_cycles, reg_cycles, -cycle_count);
            cycle_count = 0;
          }
          *((u16 *)skip + 1) = ((translation_ptr - skip) >> 2) - 1;
        }
        cycle_count = t->kind == A_PLAIN ? cycle_count : 0;
      }
    }

  next:
    /* the slot after a check, as in thumb_n64.c */
    if (slot && slot == first - 4 && translation_ptr > first)
    {
      u32 w = *(u32 *)first, o = w >> 26, s = w >> 21 & 31, tt = w >> 16 & 31, d = w >> 11 & 31, f = w & 63;
      bool ok = o == mips_opcode_lui || (o >= mips_opcode_addiu && o <= mips_opcode_xori && tt != s) ||
                (o == 0 && ((f < 8 && (f & 3) != 1) || (f >= 0x20 && f < 0x2C)) && d != s && d != tt);
      if (ok && w)
      {
        u32 *q = (u32 *)slot;
        for (; (u8 *)(q + 1) < translation_ptr; q++)
          q[0] = q[1];
        translation_ptr -= 4;
        for (k = 0; k < fixes; k++) if (thumb_fixes[k].site >= first) thumb_fixes[k].site -= 4;
        for (k = 0; k < exits; k++) if (thumb_exits[k].site >= first) thumb_exits[k].site -= 4;
        for (k = 0; k < waits; k++) if (thumb_waits[k].site >= first) thumb_waits[k].site -= 4;
        for (k = 0; k <= i; k++) if (block_data[k].block_offset > first) block_data[k].block_offset -= 4;
      }
    }
    slot = NULL;
    if (translation_ptr > limit)
    {
      if (ram_region)
        flush_translation_cache_ram();
      return false;                     /* rom_block() knows what to do */
    }
  }

  if (!closed)
  {
    EXIT_TO(pc);
    SLOT_CYCLES();
  }
  code_end = translation_ptr;

  #define ARM_PLACE(index) (block_data[index].block_offset - (aops[index].entry & T_CHECK ? 8 : 0))
  for (k = 0; k < fixes; k++)
  {
    u8 *site = thumb_fixes[k].site;
    *((u16 *)site + 1) = ((s32)(ARM_PLACE(thumb_fixes[k].target) - site) >> 2) - 1;
  }
  for (k = 0; k < waits; k++)           /* loops whose time has run out */
  {
    thumb_wait *w = &thumb_waits[k];
    u8 *head = ARM_PLACE((w->pc - start_pc) >> 2);
    *((u16 *)w->site + 1) = ((translation_ptr - w->site) >> 2) - 1;
    mips_emit_lui(reg_a0, w->pc >> 16);
    mips_emit_jal(mips_absolute_offset(mips_update_gba));
    mips_emit_ori(reg_a0, reg_a0, w->pc & 0xFFFF);
    P(OP_I(mips_opcode_beq, 0, 0, ((s32)(head - translation_ptr) >> 2) - 1));
    mips_emit_nop();
  }

  translation_ptr = finish_block(translation_ptr, code_end, count, 4, exits, start_pc, start);
  if (ram_region)
    ram_translation_ptr = translation_ptr;
  else
    rom_translation_ptr = translation_ptr;
  return true;
}
#undef P
#undef R
