/* Thumb code to N64 code. Nearly all of a game's own code is Thumb, so this is where the time goes; gpSP's
 * general translator (cpu_threaded.c, used for ARM code) needs about half as many instructions again.
 *
 *  - Flags are only worked out if somebody looks at them before they are overwritten, inside the block or, for
 *    code in ROM, a little way beyond its exits.
 *  - A compare and the branch after it become one N64 compare and branch.
 *  - The cycle counter is checked when a block is entered and at the head of a loop, and nowhere else. The
 *    counting happens in the delay slots of the branches.
 *  - Registers with a known value (addresses from the literal pool, mostly) save the instruction that flips
 *    the low address bits of byte and halfword accesses.
 *  - A loop that only waits for a memory location to change passes the time until the next event.
 *
 * Block layout:   -8  jal mips_update_entry; nop
 *             entry:  bltz cycles, -8
 *                     (first instruction, if it can be repeated, or nop) ...
 * While translated code runs, $19 holds 0x10000003: see thumb_store(). */

#define T_CHECK   1             /* a branch from later on comes here: head of a loop */
#define T_LABEL   2             /* a branch from earlier comes here */
enum { T_PLAIN, T_BL_FIRST, T_COND, T_B, T_BL, T_BLH, T_INDIRECT, T_SWI, T_ODD };
#define swi_is_copy(op) (((op) & 0xFF) == 0x0B || ((op) & 0xFF) == 0x0C)       /* CpuSet and CpuFastSet: swi_copy() */

typedef struct
{
  u16 op;
  u8 kind, entry;
  u8 sets, kills, uses;         /* flags: 8 N, 4 Z, 2 C, 1 V */
  u8 live;                      /* flags that are looked at after this instruction */
  s16 target;                   /* instruction in this block that it branches to, or -1 */
  s16 nothing;
  u32 to;                       /* GBA address it branches to */
} thumb_op;

typedef struct { u8 *site; u32 to; } thumb_exit;                /* at the end of the block, for link_exit_site() */
typedef struct { u8 *site; s16 target; } thumb_fix;
typedef struct { u8 *site; u32 pc; s32 bases; } thumb_wait;     /* clock run out at the head of a loop, or waiting */

#define MAX_THUMB_EXITS 48
static thumb_op tops[MAX_BLOCK_SIZE + 1];
static thumb_exit thumb_exits[MAX_THUMB_EXITS + 2];
static thumb_fix thumb_fixes[MAX_THUMB_EXITS + 2];
static u16 branches[MAX_THUMB_EXITS + 2];                       /* which ones are branches with an offset */
static thumb_wait thumb_waits[MAX_THUMB_EXITS * 2 + 2];
static u32 known_mask, known[16], thumb_scan_pc;

void mips_update_entry(void);
void mips_link_exit_site(void);

/* What has to be added to the lowest 15 bits of an address, for the KB of GBA memory around it; NULL if that is not loaded.
 * code_page() loads it. */
static inline const u8 *code_there(u32 address)
{
  const u8 *block = memory_map_read[address >> 15];
  return block ? block : gamepak_code_there(address);
}
static inline const u8 *code_page(u32 address)
{
  const u8 *block = memory_map_read[address >> 15];
  return block ? block : gamepak_code(address);
}

static const u8 cond_uses[16] = { 4, 4, 2, 2, 8, 8, 1, 1, 6, 6, 9, 9, 13, 13, 0, 0 };

/* What an instruction is, and which flags it uses, sets, and surely sets: bits 0-3 kind, 4-7, 8-11, 12-15. One entry for each
 * upper byte, then the calculations with two registers (0x4000 to 0x43FF). */
#define LOOKS_KIND(x)  ((x) & 15)
#define LOOKS_USES(x)  ((x) >> 4 & 15)
#define LOOKS_SETS(x)  ((x) >> 8 & 15)
#define LOOKS_KILLS(x) ((x) >> 12)
static u16 thumb_looks[256 + 16];

static void thumb_looks_init(void)
{
  /*                             and eor lsl lsr asr adc sbc ror tst neg cmp cmn orr mul bic mvn */
  static const u8 set[16]  = {  12, 12, 14, 14, 14, 15, 15, 14, 12, 15, 15, 15, 12, 12, 12, 12 };
  static const u8 kill[16] = {  12, 12, 12, 12, 12, 15, 15, 12, 12, 15, 15, 15, 12, 12, 12, 12 };
  u32 h;
  for (h = 0; h < 256; h++)
  {
    u32 kind = T_PLAIN, uses = 0, sets = 0;
    if (h < 0x18)
      sets = 14;
    else if (h < 0x20 || (h >= 0x28 && h < 0x40) || h == 0x45)
      sets = 15;
    else if (h < 0x28)
      sets = 12;
    if (h == 0 || h == 0x44 || h == 0x46 || h == 0xDF)
      kind = T_ODD;                     /* depends on the other half too */
    else if (h == 0x47 || h == 0xBD)
      kind = T_INDIRECT;
    else if (h >= 0xD0 && h < 0xDE)
    {
      kind = T_COND;
      uses = cond_uses[h & 15];
    }
    else if (h >= 0xE0 && h < 0xE8)
      kind = T_B;
    else if (h >= 0xF0)
      kind = h < 0xF8 ? T_BL_FIRST : T_BLH;
    thumb_looks[h] = kind | uses << 4 | sets << 8 | sets << 12;
  }
  for (h = 0; h < 16; h++)              /* a shift by nothing keeps the carry */
    thumb_looks[256 + h] = ((h >= 2 && h <= 7) ? 2 : 0) << 4 | set[h] << 8 | kill[h] << 12;
}

static inline u32 thumb_look(u32 op)
{
  u32 h = op >> 8, x = thumb_looks[h - 0x40 < 4 ? 256 + (op >> 6 & 15) : h];
  if (LOOKS_KIND(x) == T_ODD)
  {
    if (h == 0)
      return op & 0xC0 ? 0xEE00 : 0xCC00;
    if (h == 0xDF)
      return is_div_swi(op & 0xFF) ? T_PLAIN : T_SWI;
    return (op & 0x87) == 0x87 ? T_INDIRECT : T_PLAIN;
  }
  return x;
}

/* Which flags does the code at pc look at before it has set them itself? Only for ROM, which does not change. */
static u32 flags_wanted(u32 pc, u32 depth)
{
  u32 want = 0, open = 15, n;
  for (n = 0; n < 24; n++, pc += 2)
  {
    const u8 *block;
    u32 op, x;
    if (pc >> 24 < 8 || pc >> 24 > 13 || !(block = code_there(pc)))
      break;
    op = address16(block, pc & 0x7FFE);
    x = thumb_look(op);
    want |= LOOKS_USES(x) & open;
    if (LOOKS_KIND(x) != T_PLAIN)
    {
      if (LOOKS_KIND(x) == T_COND)
      {
        u32 to = pc + 4 + ((s8)op) * 2;
        if (!depth)
          break;
        want |= flags_wanted(to, depth - 1) & open;
        continue;
      }
      if (LOOKS_KIND(x) == T_B)
      {
        pc += 2 + ((s32)(op << 21) >> 20);
        continue;
      }
      if (LOOKS_KIND(x) == T_BL_FIRST && (pc & 0x7FFE) != 0x7FFE)
      {
        u32 second = address16(block, (pc & 0x7FFE) + 2);
        if (second < 0xF800 || !depth)
          break;
        return want | (flags_wanted(pc + 4 + ((s32)(op << 21) >> 9) + (second & 0x7FF) * 2, depth - 1) & open);
      }
      break;
    }
    if (op >> 11 == 0x1D)               /* there is no such instruction */
      break;
    open &= ~LOOKS_KILLS(x);
    if (!open)
      return want;
  }
  return want | open;
}

/* ---------------------------------------------------------------- emitting */
#define reg_watch mips_reg_s3                           /* 0x10000003 */
static inline u8 *put(u8 *p, u32 op) { *(u32 *)p = op; return p + 4; }
#define P(op) (translation_ptr = put(translation_ptr, (op)))
#define OP_I(o, rs, rt, imm) ((u32)(o) << 26 | (rs) << 21 | (rt) << 16 | ((imm) & 0xFFFF))
enum { B_EQ, B_NE, B_LEZ, B_GTZ, B_LTZ, B_GEZ, B_ALWAYS };
typedef struct { u32 type, rs, rt; } test;

static u32 branch_word(test t, s32 offset)
{
  switch (t.type)
  {
    case B_EQ:  return OP_I(mips_opcode_beq, t.rs, t.rt, offset);
    case B_NE:  return OP_I(mips_opcode_bne, t.rs, t.rt, offset);
    case B_LEZ: return OP_I(mips_opcode_blez, t.rs, 0, offset);
    case B_GTZ: return OP_I(mips_opcode_bgtz, t.rs, 0, offset);
    case B_LTZ: return OP_I(mips_opcode_regimm, t.rs, 0, offset);
    case B_GEZ: return OP_I(mips_opcode_regimm, t.rs, 1, offset);
    default:    return OP_I(mips_opcode_beq, 0, 0, offset);
  }
}
static test test_not(test t) { static const u8 no[6] = { B_NE, B_EQ, B_GTZ, B_LEZ, B_GEZ, B_LTZ }; t.type = no[t.type]; return t; }

/* The branch condition, from the flags in their registers. */
static u8 *test_flags(u8 *translation_ptr, u32 cond, test *t)
{
  u32 n = reg_n_cache, z = reg_z_cache, c = reg_c_cache, v = reg_v_cache;
  t->type = B_NE;
  t->rt = 0;
  switch (cond & 14)
  {
    case 0: t->rs = z; break;
    case 2: t->rs = c; break;
    case 4: t->rs = n; break;
    case 6: t->rs = v; break;
    case 8: mips_emit_sltu(reg_temp, z, c); t->rs = reg_temp; break;            /* hi: C and not Z */
    case 10: t->type = B_EQ; t->rs = n; t->rt = v; break;
    default: mips_emit_xor(reg_temp, n, v); mips_emit_or(reg_temp, reg_temp, z); t->type = B_EQ; t->rs = reg_temp; break;
  }
  if (cond & 1)
    *t = test_not(*t);
  return translation_ptr;
}

/* Flags of a - b, before a or b is overwritten. b: a register, or an immediate if b_reg < 0. r: register with the
 * result, or -1 if it still has to be worked out. */
static u8 *flags_of_sub(u8 *translation_ptr, u32 want, u32 a, s32 b_reg, u32 b, s32 r)
{
  if (b_reg < 0 && b == 0)
  {
    if (want & 8) { mips_emit_srl(reg_n_cache, a, 31); }
    if (want & 4) { mips_emit_sltiu(reg_z_cache, a, 1); }
    if (want & 2) { mips_emit_addiu(reg_c_cache, reg_zero, 1); }
    if (want & 1) { mips_emit_addu(reg_v_cache, reg_zero, reg_zero); }
    return translation_ptr;
  }
  if (want & 2)
  {
    if (b_reg < 0) { mips_emit_sltiu(reg_c_cache, a, b); } else { mips_emit_sltu(reg_c_cache, a, b_reg); }
    mips_emit_xori(reg_c_cache, reg_c_cache, 1);
  }
  if (want & 1)
  {
    if (b_reg < 0) { mips_emit_slti(reg_v_cache, a, b); } else { mips_emit_slt(reg_v_cache, a, b_reg); }
  }
  if ((want & 13) && r < 0)
  {
    r = reg_temp;
    if (b_reg < 0) { mips_emit_addiu(r, a, -b); } else { mips_emit_subu(r, a, b_reg); }
  }
  if (want & 4)
  {
    mips_emit_sltiu(reg_z_cache, r, 1);
  }
  if (want & 9)
  {
    u32 n = want & 8 ? reg_n_cache : reg_temp;
    mips_emit_srl(n, r, 31);
    if (want & 1)
    {
      mips_emit_xor(reg_v_cache, reg_v_cache, n);
    }
  }
  return translation_ptr;
}

static u8 *flags_of_result(u8 *translation_ptr, u32 want, u32 r)
{
  if (want & 8) { mips_emit_srl(reg_n_cache, r, 31); }
  if (want & 4) { mips_emit_sltiu(reg_z_cache, r, 1); }
  return translation_ptr;
}

/* rd = a + b with flags. rd may be a or b. */
static u8 *add_with_flags(u8 *translation_ptr, u32 want, u32 rd, u32 a, s32 b_reg, u32 b)
{
  u32 keep = a;
  if ((want & 3) && rd == a)
  {
    generate_mov(reg_a2, a);
    keep = reg_a2;
  }
  if (b_reg < 0)
  {
    mips_emit_addiu(rd, a, b);
    if (want & 1) { mips_emit_slt(reg_v_cache, rd, keep); }
  }
  else
  {
    if (want & 1) { mips_emit_slt(reg_v_cache, b_reg, reg_zero); }
    mips_emit_addu(rd, a, b_reg);
    if (want & 1)
    {
      mips_emit_slt(reg_temp, rd, keep);
      mips_emit_xor(reg_v_cache, reg_v_cache, reg_temp);
    }
  }
  if (want & 2) { mips_emit_sltu(reg_c_cache, rd, keep); }
  return flags_of_result(translation_ptr, want, rd);
}

/* rd = a - b with flags. rd may be a or b. */
static u8 *sub_with_flags(u8 *translation_ptr, u32 want, u32 rd, u32 a, s32 b_reg, u32 b)
{
  if ((want & 3) == 0)
  {
    if (b_reg < 0) { mips_emit_addiu(rd, a, -b); } else { mips_emit_subu(rd, a, b_reg); }
    return flags_of_result(translation_ptr, want, rd);
  }
  if (rd != a && (s32)rd != b_reg)
  {
    if (b_reg < 0) { mips_emit_addiu(rd, a, -b); } else { mips_emit_subu(rd, a, b_reg); }
    return flags_of_sub(translation_ptr, want, a, b_reg, b, rd);
  }
  if (b_reg < 0 && b == 0)
    return flags_of_sub(translation_ptr, want, a, b_reg, b, rd);        /* rd is a, and stays */
  /* carry and overflow first, from the operands */
  translation_ptr = flags_of_sub(translation_ptr, want & 2, a, b_reg, b, -1);
  if (want & 1)
  {
    if (b_reg < 0) { mips_emit_slti(reg_v_cache, a, b); } else { mips_emit_slt(reg_v_cache, a, b_reg); }
  }
  if (b_reg < 0) { mips_emit_addiu(rd, a, -b); } else { mips_emit_subu(rd, a, b_reg); }
  if (want & 1)
  {
    u32 n = want & 8 ? reg_n_cache : reg_temp;
    mips_emit_srl(n, rd, 31);
    mips_emit_xor(reg_v_cache, reg_v_cache, n);
    want &= ~8;
  }
  return flags_of_result(translation_ptr, want, rd);
}

/* ---------------------------------------------------------------- memory */
/* low: what is known of the base register's lowest two bits, or -1 */
static u8 *thumb_load(u8 *translation_ptr, u32 size, bool sign, u32 rd, u32 base, s32 offset, s32 low)
{
  if (size == 2 || low < 0)
    return fast_load(translation_ptr, size, sign, rd, base, offset);
  offset = (s32)(((low + offset) ^ word_order_flip(size)) - low);
  if (size == 1)
  {
    if (sign) { mips_emit_lh(rd, base, offset); } else { mips_emit_lhu(rd, base, offset); }
  }
  else
  {
    if (sign) { mips_emit_lb(rd, base, offset); } else { mips_emit_lbu(rd, base, offset); }
  }
  return translation_ptr;
}

static u8 *thumb_store(u8 *translation_ptr, u32 size, u32 rs, u32 base, s32 offset, s32 low)
{
  if (size == 2)
  {
    mips_emit_sw(rs, base, offset);
    return translation_ptr;
  }
  if (size == 1)
  {
    if (low < 0)
      return fast_store(translation_ptr, size, rs, base, offset);
    offset = (s32)(((low + offset) ^ 2) - low);
    mips_emit_sh(rs, base, offset);
    return translation_ptr;
  }
  /* bytes go to the alias 0x10000000 higher; the constant in reg_watch flips the address bits in the same go */
  if (low >= 0)
    offset = (s32)(((low + offset) ^ 3) - (low ^ 3));
  else if (offset & 3)
  {
    mips_emit_addiu(reg_a0, base, offset);
    base = reg_a0;
    offset = 0;
  }
  mips_emit_xor(reg_temp, base, reg_watch);
  mips_emit_sb(rs, reg_temp, offset);
  return translation_ptr;
}

/* A call to the stub (mips_emit.h) that deals with one kind of memory. */
static u8 *memory_call(u8 *translation_ptr, u32 region, u32 size, bool store, bool sign, u32 alignment, u32 base, s32 offset,
 u32 reg, u32 pc, u32 next_pc)
{
  mips_emit_addiu(reg_a0, base, offset);
  if (store)
  {
    generate_load_imm(reg_rv, next_pc);
    generate_mov(reg_a1, reg);
    mips_emit_jal(mips_absolute_offset(tmemst[size][region]));
    generate_mov(reg_a2, reg_rv);
  }
  else
  {
    u32 stub = size == 0 ? tmemld[sign ? 1 : 0][region] : size == 1 ? tmemld[(sign ? 4 : 2) + alignment][region] :
               tmemld[6 + alignment][region];
    generate_load_imm(reg_a1, pc);
    mips_emit_jal(mips_absolute_offset(stub));
    mips_emit_nop();
    generate_mov(reg, reg_rv);
  }
  return translation_ptr;
}

/* ---------------------------------------------------------------- waiting loops */
/* Does the loop from instruction h to the branch b do nothing but look at memory until something changes? It must
 * not store, call or carry anything over from one round to the next. Returns -1 if not, otherwise which registers
 * hold the addresses: the skip must not happen for I/O registers, some of which change by themselves. */
static s32 thumb_waits_only(u32 h, u32 b)
{
  u32 i, written = 0, read_first = 0, loads = 0, flags = 0, bases = 0, literal = 0;
  if (h == b)
    return 0;                           /* a branch to itself */
  if (b - h > 12)
    return -1;
  for (i = h; i <= b; i++)
  {
    const thumb_op *t = &tops[i];
    u32 op = t->op, hi = op >> 8, reads = 0, writes = 0;
    if ((i != h && t->entry) || (t->uses & ~flags))
      return -1;
    if (i == b)
      break;
    if (t->kind == T_COND && (t->target < 0 || t->target > (s32)b))
      continue;
    if (t->kind != T_PLAIN)
      return -1;
    if (hi < 0x18) { reads = 1 << (op >> 3 & 7); writes = 1 << (op & 7); }
    else if (hi < 0x1C) { reads = 1 << (op >> 3 & 7) | 1 << (op >> 6 & 7); writes = 1 << (op & 7); }
    else if (hi < 0x20) { reads = 1 << (op >> 3 & 7); writes = 1 << (op & 7); }
    else if (hi < 0x28) writes = 1 << (hi & 7);
    else if (hi < 0x30) reads = 1 << (hi & 7);
    else if (hi < 0x40) { reads = 1 << (hi & 7); writes = 1 << (hi & 7); }
    else if (hi < 0x44)
    {
      u32 k = op >> 6 & 15;
      reads = 1 << (op >> 3 & 7) | (k == 9 || k == 15 ? 0 : 1 << (op & 7));
      writes = k == 8 || k == 10 || k == 11 ? 0 : 1 << (op & 7);
    }
    else if (hi >= 0x48 && hi < 0x50)
    {
      /* an address: it had better be in RAM */
      u32 at = (thumb_scan_pc + i * 2) & ~2;
      const u8 *block = code_there(at + 4 + (op & 0xFF) * 4);
      if (!block || (address32(block, (at + 4 + (op & 0xFF) * 4) & 0x7FFC) >> 25) != 1)
        return -1;
      writes = 1 << (hi & 7);
      literal |= writes;
      written |= writes;
      continue;
    }
    else if ((hi >= 0x68 && hi < 0x70) || (hi >= 0x78 && hi < 0x80) || (hi >= 0x88 && hi < 0x90))
    {
      reads = 1 << (op >> 3 & 7);
      writes = 1 << (op & 7);
      loads++;
      if (reads & written)
      {
        if (!(reads & literal))
          return -1;
      }
      else
        bases |= reads;
    }
    else if (hi >= 0x98 && hi < 0xA0) { reads = 1 << 13; writes = 1 << (hi & 7); loads++; }
    else
      return -1;
    read_first |= reads & ~written;
    written |= writes;
    literal &= ~writes;
    flags |= t->kills;
  }
  return loads && !(read_first & written) ? (s32)bases : -1;
}

/* ---------------------------------------------------------------- the translator */

__attribute__((noinline)) bool translate_block_thumb(u32 pc, bool ram_region)       /* find_block() has better things to do */
{
  u32 start_pc = pc & ~1, count = 0, exits = 0, fixes = 0, waits = 0, cycle_count = 0, region = pc >> 24, i, k;
  u8 *translation_ptr, *limit, *start, *code_end, *slot = NULL;
  u32 load_cycles = pc >> 24 >= 8 ? rom_load_cycles : 2, turns = 0;
  bool closed = false, again, loops;
  const u8 *block;

  pc &= ~1;
  thumb_scan_pc = pc;
  translate_vram_entry(thumb);          /* code in video memory is interpreted */

  /* what is there? */
  block = code_page(pc);
  while (1)
  {
    thumb_op *t = &tops[count];
    u32 op = address16(block, pc & 0x7FFE), x = thumb_look(op), kind = LOOKS_KIND(x);
    /* the whole entry: op, kind, no entry; sets, kills, uses, all flags live; no target */
    ((u32 *)t)[0] = op << 16 | kind << 8;
    ((u32 *)t)[1] = (x & 0xF00) << 16 | (x & 0xF000) << 4 | (x & 0xF0) << 4 | 15;
    ((u32 *)t)[2] = 0xFFFF0000;
    pc += 2;
    count++;
    if (kind > T_BL_FIRST)
    {
      if (kind == T_COND)
      {
        t->to = pc + 2 + (s8)op * 2;
        branches[turns++] = count - 1;
        exits++;
      }
      else
      {
        if (kind == T_B)
        {
          t->to = pc + 2 + ((s32)(op << 21) >> 20);
          branches[turns++] = count - 1;
          exits++;
        }
        else if (kind == T_BLH)
        {
          if (count > 1 && t[-1].kind == T_BL_FIRST)
          {
            t->kind = T_BL;
            t->to = pc + ((s32)((u32)t[-1].op << 21) >> 9) + (op & 0x7FF) * 2;
            exits++;
          }
        }
        else if (kind == T_SWI && swi_is_copy(op))
          exits++;
        /* go on if something further up jumps right behind this */
        for (i = 0; i < turns; i++)
          if (tops[branches[i]].to == pc && branches[i] + 1 != count)
            break;
        if (i == turns)
        {
          closed = true;
          break;
        }
      }
      if (exits >= MAX_THUMB_EXITS)
        break;
    }
    if (count == MAX_BLOCK_SIZE || (ram_region && (pc == 0x3007FF0 || pc == 0x203FFFF0 || ram_split(pc, 2))))
      break;
    if (!(pc & 0x3FE))
      block = code_page(pc);
  }
  tops[count].live = 15;

  /* where do the branches go? */
  again = false;
  for (i = 0; i < turns; i++)
  {
    thumb_op *t = &tops[branches[i]];
    k = (t->to - start_pc) >> 1;
    if (k < count && !(k && tops[k].kind == T_BL && tops[k - 1].kind == T_BL_FIRST))
    {
      t->target = k;
      if (k <= branches[i])
        again = true;
      tops[k].entry |= k <= branches[i] ? T_CHECK : T_LABEL;
    }
  }

  /* which flags matter? Loops need a second look. */
  loops = again;
  for (k = 0; k == 0 || (again && k < 4); k++)
  {
    u32 live = closed || ram_region ? 15 : flags_wanted(pc, 2);
    again = false;
    for (i = count; i-- > 0; )
    {
      thumb_op *t = &tops[i];
      if (t->kind > T_BL_FIRST)
      {
        if (t->kind <= T_B)
        {
          u32 there = t->target >= 0 ? (tops[t->target].live & ~tops[t->target].kills) | tops[t->target].uses :
                      k ? t->nothing : ram_region ? 15 : flags_wanted(t->to, 2);
          if (t->target < 0)
            t->nothing = there;
          live = t->kind == T_B ? there : live | there;
        }
        else if (t->kind == T_BL)
        {
          if (!k)
            t->nothing = ram_region ? 15 : flags_wanted(t->to, 2);
          live = t->nothing;
        }
        else
          live = 15;
      }
      if (ram_region && (t->op >> 12 == 5 || t->op >> 12 == 6 || t->op >> 12 == 7 || t->op >> 12 == 8 || t->op >> 12 == 12))
        live = 15;                      /* a store may change the code that follows */
      if (t->live != live)
      {
        t->live = live;
        again = loops;
      }
      live = (live & ~t->kills) | t->uses;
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

#define FLUSH_CYCLES() do { if (cycle_count) { mips_emit_addiu(reg_cycles, reg_cycles, -cycle_count); cycle_count = 0; } } while (0)
/* the delay slot of every branch does the counting */
#define SLOT_CYCLES()  do { mips_emit_addiu(reg_cycles, reg_cycles, -cycle_count); cycle_count = 0; } while (0)
#define EXIT_TO(address) do {                                                 \
    thumb_exits[exits].site = translation_ptr;                                \
    thumb_exits[exits++].to = (address);                                      \
    mips_emit_jal(mips_absolute_offset(mips_link_exit_site));                 \
  } while (0)
/* a branch inside the block; if it closes a loop that only waits, it goes to the waiting room at the end */
#define INSIDE(index, condition) do {                                         \
    s32 bases_ = (index) <= (s32)i ? thumb_waits_only((index), i) : -1;       \
    if (bases_ >= 0)                                                          \
    {                                                                         \
      thumb_waits[waits].site = translation_ptr;                              \
      thumb_waits[waits].bases = bases_;                                      \
      thumb_waits[waits++].pc = start_pc + (index) * 2;                       \
    }                                                                         \
    else                                                                      \
    {                                                                         \
      thumb_fixes[fixes].site = translation_ptr;                              \
      thumb_fixes[fixes++].target = (index);                                  \
    }                                                                         \
    P(branch_word((condition), 0));                                           \
  } while (0)
#define R(n) arm_to_mips_reg[n]
#define KNOW(r, v)   (known_mask |= 1 << (r), known[r] = (v))
#define FORGET(r)    (known_mask &= ~(1 << (r)))
#define KNOWS(r)     (known_mask >> (r) & 1)
#define LOW(r)       (KNOWS(r) ? (s32)(known[r] & 3) : -1)

  exits = 0;
  for (i = 0, pc = start_pc; i < count; i++, pc += 2)
  {
    thumb_op *t = &tops[i];
    u32 op = t->op, h = op >> 8, want = t->live & t->sets;
    u32 rd = op & 7, rs = op >> 3 & 7, rn = op >> 6 & 7, r8 = h & 7;
    u8 *first;

    if (t->entry)
    {
      FLUSH_CYCLES();
      known_mask = 0;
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
    cycle_count += code_cycles[pc >> 24][0];

    /* a flag setter with a conditional branch right behind it */
    if (i + 1 < count && tops[i + 1].kind == T_COND && !tops[i + 1].entry && t->kind == T_PLAIN && t->sets &&
        (h < 0x40 || h == 0x45 || (h < 0x44 && ((1 << (op >> 6 & 15)) & 0xD703))))
    {
      thumb_op *b = &tops[i + 1];
      u32 cond = b->op >> 8 & 15, alu = op >> 6 & 15;
      u32 there = b->target >= 0 ? (tops[b->target].live & ~tops[b->target].kills) | tops[b->target].uses : b->nothing;
      u32 after = i + 2 < count ? (tops[i + 2].live & ~tops[i + 2].kills) | tops[i + 2].uses : b->live;
      u32 a = 0, d = 0, r = 0, imm = 0, before, later;
      s32 b_reg = -1;
      bool sub = false, add = false, fused = true, result = true, spoilt = false;
      test q = { B_NE, 0, 0 };

      if (h >= 0x18 && h < 0x20)
      {
        a = R(rs); d = R(rd);
        if (h & 4) imm = rn; else b_reg = R(rn);
        sub = h & 2; add = !sub;
      }
      else if (h >= 0x28 && h < 0x30) { a = R(r8); imm = op & 0xFF; sub = true; result = false; }
      else if (h >= 0x30 && h < 0x38) { a = d = R(r8); imm = op & 0xFF; add = true; }
      else if (h >= 0x38 && h < 0x40) { a = d = R(r8); imm = op & 0xFF; sub = true; }
      else if (h == 0x42 && alu == 10) { a = R(rd); b_reg = R(rs); sub = true; result = false; }
      else if (h == 0x42 && alu == 9) { a = 0; b_reg = R(rs); d = R(rd); sub = true; }
      else if (h == 0x45)
      {
        u32 x = rd | (op >> 4 & 8), y = op >> 3 & 15;
        if (x == 15 || y == 15) fused = false;
        a = R(x); b_reg = R(y); sub = true; result = false;
      }

      if (sub)
        fused = fused && cond < 14 && (cond & 14) != 6;
      else if (add)
        fused = (cond & 14) == 0 || (cond & 14) == 4 || (cond & 14) == 2;
      else
        fused = (cond & 14) == 0 || (cond & 14) == 4;

      if (fused)
      {
        before = there & t->sets;                       /* needed where it jumps to */
        later = after & t->sets & ~before;              /* only needed if it does not jump */
        spoilt = result && (d == a || (s32)d == b_reg); /* the operands are gone after the operation */
        if (!sub || (spoilt && !(d == a && b_reg < 0)))
        {
          before |= later;
          later = 0;
        }
        if (sub)
        {
          bool early = spoilt && !(cond < 2 || (cond & 14) == 4);
          u32 x = reg_a1;                               /* the flag code uses reg_temp */
          /* the comparison, from the operands, before they are overwritten */
          #define COMPARE()                                                                                     \
          {                                                                                                     \
            bool zero = b_reg < 0 && imm == 0;                                                                  \
            q.rt = 0;                                                                                           \
            switch (cond & 14)                                                                                  \
            {                                                                                                   \
              case 0:                                                                                           \
                q.type = B_EQ;                                                                                  \
                if (result) q.rs = d;                                                                           \
                else if (zero) q.rs = a;                                                                        \
                else if (b_reg >= 0) { q.rs = a; q.rt = b_reg; }                                                \
                else { mips_emit_addiu(x, a, -imm); q.rs = x; }                                                 \
                break;                                                                                          \
              case 2:                                                                                           \
                q.type = B_EQ; q.rs = x;                                                                        \
                if (zero) q.rs = 0;                                                                             \
                else if (b_reg < 0) { mips_emit_sltiu(x, a, imm); } else { mips_emit_sltu(x, a, b_reg); }       \
                break;                                                                                          \
              case 4:                                                                                           \
                q.type = B_LTZ;                                                                                 \
                if (result) q.rs = d;                                                                           \
                else if (zero) q.rs = a;                                                                        \
                else { q.rs = x; if (b_reg < 0) { mips_emit_addiu(x, a, -imm); } else { mips_emit_subu(x, a, b_reg); } }  \
                break;                                                                                          \
              case 8:                                                                                           \
                q.rs = x;                                                                                       \
                if (zero) { q.type = B_NE; q.rs = a; }                                                          \
                else if (b_reg < 0) { q.type = B_EQ; mips_emit_sltiu(x, a, imm + 1); }                          \
                else { q.type = B_NE; mips_emit_sltu(x, b_reg, a); }                                            \
                break;                                                                                          \
              case 10:                                                                                          \
                q.type = B_EQ; q.rs = x;                                                                        \
                if (zero) { q.type = B_GEZ; q.rs = a; }                                                         \
                else if (b_reg < 0) { mips_emit_slti(x, a, imm); } else { mips_emit_slt(x, a, b_reg); }         \
                break;                                                                                          \
              default:                                                                                          \
                q.rs = x;                                                                                       \
                if (zero) { q.type = B_GTZ; q.rs = a; }                                                         \
                else if (b_reg < 0) { q.type = B_EQ; mips_emit_slti(x, a, imm + 1); }                           \
                else { q.type = B_NE; mips_emit_slt(x, b_reg, a); }                                             \
                break;                                                                                          \
            }                                                                                                   \
            if (cond & 1) q = test_not(q);                                                                      \
          }
          if (early && q.rs == 0)
          {
            COMPARE();
            if (q.rs == a)                              /* a register that is about to change */
            {
              generate_mov(x, a);
              q.rs = x;
            }
          }
          if (result)
            translation_ptr = sub_with_flags(translation_ptr, before, d, a, b_reg, imm);
          else
            translation_ptr = flags_of_sub(translation_ptr, before, a, b_reg, imm, -1);
          if (!early)
            COMPARE();
        }
        else
        {
          if (add)
          {
            if ((cond & 14) == 2)
              before |= 2;
            translation_ptr = add_with_flags(translation_ptr, before, d, a, b_reg, imm);
            r = d;
          }
          else if (h < 0x18)
          {
            u32 shift = op >> 6 & 31, kind = h >> 3;
            r = R(rd);
            if (before & 2 && !(kind == 0 && shift == 0))
            {
              mips_emit_srl(reg_c_cache, R(rs), kind == 0 ? 32 - shift : (shift ? shift - 1 : 31));
              if (!(kind == 0 ? shift == 1 : shift == 0)) { mips_emit_andi(reg_c_cache, reg_c_cache, 1); }
            }
            if (kind == 0) { if (shift || rd != rs) { mips_emit_sll(r, R(rs), shift); } }
            else if (kind == 1) { if (shift) { mips_emit_srl(r, R(rs), shift); } else { generate_mov(r, reg_zero); } }
            else { mips_emit_sra(r, R(rs), shift ? shift : 31); }
            translation_ptr = flags_of_result(translation_ptr, before, r);
          }
          else if (h < 0x28)
          {
            r = R(r8);
            mips_emit_addiu(r, reg_zero, op & 0xFF);
            translation_ptr = flags_of_result(translation_ptr, before, r);
          }
          else
          {
            r = R(rd);
            switch (alu)
            {
              case 0: mips_emit_and(r, r, R(rs)); break;
              case 1: mips_emit_xor(r, r, R(rs)); break;
              case 8: r = reg_a1; mips_emit_and(r, R(rd), R(rs)); break;
              case 12: mips_emit_or(r, r, R(rs)); break;
              case 14: mips_emit_nor(reg_temp, R(rs), reg_zero); mips_emit_and(r, r, reg_temp); break;
              default: mips_emit_nor(r, R(rs), reg_zero); break;
            }
            translation_ptr = flags_of_result(translation_ptr, before, r);
          }
          q.rt = 0;
          q.type = cond < 2 ? B_EQ : (cond & 14) == 4 ? B_LTZ : B_NE;
          q.rs = (cond & 14) == 2 ? reg_c_cache : r;
          if (cond & 1)
            q = test_not(q);
        }

        /* the branch */
        if (h < 0x20 || (h >= 0x40 && h < 0x44 && alu != 8 && alu != 10)) FORGET(rd);
        else if (h < 0x28 || (h >= 0x30 && h < 0x40)) FORGET(r8);
        i++;
        pc += 2;
        block_data[i].block_offset = translation_ptr;
        cycle_count += code_cycles[pc >> 24][0];
        goto branch;

        if (0)
        {
      branch:
          if (b->target >= 0)
          {
            INSIDE(b->target, q);
            SLOT_CYCLES();
          }
          else
          {
            P(branch_word(test_not(q), 3));
            SLOT_CYCLES();
            EXIT_TO(b->to);
            mips_emit_nop();
          }
        }
        if (later)                      /* flags that only matter on this side */
        {
          if (spoilt)
          {
            mips_emit_addiu(reg_a2, d, imm);
            a = reg_a2;
          }
          translation_ptr = flags_of_sub(translation_ptr, later, a, b_reg, imm, result ? (s32)d : -1);
        }
        goto next;
      }
    }

    if (t->kind == T_COND)
    {
      thumb_op *b = t;
      test q;
      translation_ptr = test_flags(translation_ptr, h & 15, &q);
      if (b->target >= 0)
      {
        INSIDE(b->target, q);
        SLOT_CYCLES();
      }
      else
      {
        P(branch_word(test_not(q), 3));
        SLOT_CYCLES();
        EXIT_TO(b->to);
        mips_emit_nop();
      }
      goto next;
    }

    switch (h >> 3)
    {
    case 0: case 1: case 2:             /* shifts by a constant */
    {
      u32 shift = op >> 6 & 31, kind = h >> 3;
      if (want & 2)
      {
        mips_emit_srl(reg_c_cache, R(rs), kind == 0 ? 32 - shift : (shift ? shift - 1 : 31));
        if (!(kind == 0 ? shift == 1 : shift == 0)) { mips_emit_andi(reg_c_cache, reg_c_cache, 1); }
      }
      if (KNOWS(rs))
      {
        u32 v = known[rs];
        v = kind == 0 ? v << shift : kind == 1 ? (shift ? v >> shift : 0) : (u32)((s32)v >> (shift ? shift : 31));
        KNOW(rd, v);
        if (!(v & 0xFFFF)) { mips_emit_lui(R(rd), v >> 16); goto shifted; }
      }
      else
        FORGET(rd);
      if (kind == 0) { if (shift || rd != rs) { mips_emit_sll(R(rd), R(rs), shift); } }
      else if (kind == 1) { if (shift) { mips_emit_srl(R(rd), R(rs), shift); } else { generate_mov(R(rd), reg_zero); } }
      else { mips_emit_sra(R(rd), R(rs), shift ? shift : 31); }
    shifted:
      translation_ptr = flags_of_result(translation_ptr, want, R(rd));
      break;
    }
    case 3:                             /* three operands */
    {
      s32 b_reg = h & 4 ? -1 : (s32)R(rn);
      u32 v = 0, imm = h & 4 ? rn : 0;
      bool sure = KNOWS(rs) && (h & 4 || KNOWS(rn));
      if (sure)
      {
        u32 x = h & 4 ? rn : known[rn];
        v = h & 2 ? known[rs] - x : known[rs] + x;
      }
      if (h & 2) translation_ptr = sub_with_flags(translation_ptr, want, R(rd), R(rs), b_reg, imm);
      else translation_ptr = add_with_flags(translation_ptr, want, R(rd), R(rs), b_reg, imm);
      if (sure) KNOW(rd, v); else FORGET(rd);
      break;
    }
    case 4:
      mips_emit_addiu(R(r8), reg_zero, op & 0xFF);
      KNOW(r8, op & 0xFF);
      if (want & 8) { mips_emit_addu(reg_n_cache, reg_zero, reg_zero); }
      if (want & 4) { mips_emit_addiu(reg_z_cache, reg_zero, !(op & 0xFF)); }
      break;
    case 5:
      translation_ptr = flags_of_sub(translation_ptr, want, R(r8), -1, op & 0xFF, -1);
      break;
    case 6:
      translation_ptr = add_with_flags(translation_ptr, want, R(r8), R(r8), -1, op & 0xFF);
      if (KNOWS(r8)) known[r8] += op & 0xFF;
      break;
    case 7:
      translation_ptr = sub_with_flags(translation_ptr, want, R(r8), R(r8), -1, op & 0xFF);
      if (KNOWS(r8)) known[r8] -= op & 0xFF;
      break;
    case 8: if (h < 0x44)
    {
      u32 opcode = op, flag_status = want, alu = op >> 6 & 15, stored_pc = 0;       /* what gpSP's macros use */
      switch (alu)
      {
        case 0x0: mips_emit_and(R(rd), R(rd), R(rs)); translation_ptr = flags_of_result(translation_ptr, want, R(rd)); break;
        case 0x1: mips_emit_xor(R(rd), R(rd), R(rs)); translation_ptr = flags_of_result(translation_ptr, want, R(rd)); break;
        case 0x2: { thumb_shift(alu_op, lsl, reg); } break;
        case 0x3: { thumb_shift(alu_op, lsr, reg); } break;
        case 0x4: { thumb_shift(alu_op, asr, reg); } break;
        case 0x5: { thumb_data_proc(alu_op, adcs, reg, rd, rd, rs); } break;
        case 0x6: { thumb_data_proc(alu_op, sbcs, reg, rd, rd, rs); } break;
        case 0x7: { thumb_shift(alu_op, ror, reg); } break;
        case 0x8:
          if (want)
          {
            mips_emit_and(reg_temp, R(rd), R(rs));
            translation_ptr = flags_of_result(translation_ptr, want, reg_temp);
          }
          break;
        case 0x9: translation_ptr = sub_with_flags(translation_ptr, want, R(rd), reg_zero, R(rs), 0); break;
        case 0xA: translation_ptr = flags_of_sub(translation_ptr, want, R(rd), R(rs), 0, -1); break;
        case 0xB: translation_ptr = add_with_flags(translation_ptr, want, reg_a0, R(rd), R(rs), 0); break;
        case 0xC: mips_emit_or(R(rd), R(rd), R(rs)); translation_ptr = flags_of_result(translation_ptr, want, R(rd)); break;
        case 0xD:
          mips_emit_multu(R(rd), R(rs));
          mips_emit_mflo(R(rd));
          translation_ptr = flags_of_result(translation_ptr, want, R(rd));
          cycle_count += 2;
          break;
        case 0xE:
          mips_emit_nor(reg_temp, R(rs), reg_zero);
          mips_emit_and(R(rd), R(rd), reg_temp);
          translation_ptr = flags_of_result(translation_ptr, want, R(rd));
          break;
        default: mips_emit_nor(R(rd), R(rs), reg_zero); translation_ptr = flags_of_result(translation_ptr, want, R(rd)); break;
      }
      if (alu < 8 || alu == 9 || alu > 11)
        FORGET(rd);
    }
    else                                /* all sixteen registers, and BX */
    {
      u32 x = rd | (op >> 4 & 8), y = op >> 3 & 15, rx, ry = R(y);
      if (y == 15)
      {
        generate_load_imm(reg_a0, ((pc + 4) & (h == 0x47 ? ~2 : ~0)));
        ry = reg_a0;
      }
      rx = R(x);
      if (x == 15 && h != 0x46 && h != 0x47)
      {
        generate_load_imm(reg_a1, (pc + 4));
        rx = reg_a1;
      }
      if (h == 0x45)
        translation_ptr = flags_of_sub(translation_ptr, want, rx, ry, 0, -1);
      else if (h == 0x47)
      {
        if (ry != reg_a0) { generate_mov(reg_a0, ry); }
        emit_indirect(indirect_target_dual_thumb);
        SLOT_CYCLES();
      }
      else if (x == 15)
      {
        if (h == 0x44) { mips_emit_addu(reg_a0, rx, ry); }
        else if (ry != reg_a0) { generate_mov(reg_a0, ry); }
        emit_indirect(indirect_target_thumb);
        SLOT_CYCLES();
      }
      else if (h == 0x44)
      {
        mips_emit_addu(rx, rx, ry);
        if (KNOWS(x) && y != 15 && KNOWS(y)) KNOW(x, known[x] + known[y]); else FORGET(x);
      }
      else
      {
        generate_mov(rx, ry);
        if (y == 15) KNOW(x, pc + 4); else if (KNOWS(y)) KNOW(x, known[y]); else FORGET(x);
      }
    }
    break;
    case 9:                             /* literals */
    {
      u32 at = (pc & ~2) + 4 + (op & 0xFF) * 4;
      if (!ram_region && region)
      {
        u32 v = address32(code_page(at), at & 0x7FFC);
        generate_load_imm(R(r8), v);
        KNOW(r8, v);
        cycle_count += load_cycles;
      }
      else
      {
        generate_load_imm(reg_a0, at);
        mips_emit_lw(R(r8), reg_a0, 0);
        FORGET(r8);
        cycle_count += load_cycles;
      }
      break;
    }
    case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19:   /* single loads and stores */
    {
      /*                             str strh strb ldsb ldr ldrh ldrb ldsh */
      static const u8 form[8]   = {   2,   1,   0,   0,  2,   1,   0,   1 };
      u32 base = R(rs), reg = R(rd), size, rt = rd;
      s32 offset = 0, low = -1;
      bool load, sign = false, stack = false;
      if (h < 0x60)
      {
        u32 k = h >> 1 & 7;
        size = form[k];
        load = k >= 3;
        sign = k == 3 || k == 7;
        if (KNOWS(rs) && (u32)(known[rs] + 0x7F00) < 0xFE00)   /* an offset, and the other one is the base */
        {
          base = R(rn);
          offset = (s32)known[rs];
          low = LOW(rn);
        }
        else if (KNOWS(rn) && (u32)(known[rn] + 0x7F00) < 0xFE00)
        {
          offset = (s32)known[rn];
          low = LOW(rs);
        }
        else
        {
          mips_emit_addu(reg_a0, R(rs), R(rn));
          base = reg_a0;
        }
      }
      else if (h < 0x80)
      {
        size = h & 0x10 ? 0 : 2;
        load = h >> 3 & 1;
        offset = (op >> 6 & 31) << size;
        low = LOW(rs);
      }
      else if (h < 0x90)
      {
        size = 1;
        load = h >> 3 & 1;
        offset = (op >> 6 & 31) << 1;
        low = LOW(rs);
      }
      else
      {
        size = 2;
        load = h >> 3 & 1;
        base = reg_r13;
        rt = r8;
        reg = R(r8);
        offset = (op & 0xFF) * 4;
        stack = true;
      }
      if (h >= 0x60 && h < 0x90 && KNOWS(rs) && (0x40B0 >> MIN((known[rs] + offset) >> 24, 15) & 1) &&
          !((known[rs] + offset) & ((1 << size) - 1)))
      {
        /* I/O, palette, sprite table or save chip, and we know it: straight to the routine for that */
        u32 at = known[rs] + offset;
        cycle_count += load ? load_cycles : 1;
        translation_ptr = memory_call(translation_ptr, at >> 24, size, !load, sign, 0, base, offset, reg, pc, pc + 2);
        if (load) FORGET(rt);
      }
      else if (load)
      {
        translation_ptr = thumb_load(translation_ptr, size, sign, reg, base, offset, low);
        cycle_count += load_cycles;
        FORGET(rt);
      }
      else
      {
        translation_ptr = thumb_store(translation_ptr, size, reg, base, offset, low);
        cycle_count += 1;
        if (ram_region && !stack)
          translation_ptr = fast_watch(translation_ptr, base, offset, 1);
      }
      break;
    }
    case 20:                            /* address of something near */
    {
      u32 v = (pc & ~2) + 4 + (op & 0xFF) * 4;
      generate_load_imm(R(r8), v);
      KNOW(r8, v);
      break;
    }
    case 21:
      mips_emit_addiu(R(r8), reg_r13, (op & 0xFF) * 4);
      FORGET(r8);
      break;
    case 22: case 23: if (h < 0xB4)
    {
      s32 by = (op & 0x7F) * 4;
      mips_emit_addiu(reg_r13, reg_r13, op & 0x80 ? -by : by);
    }
    else if (h == 0xB4 || h == 0xB5)
    {
      cycle_count += bit_count[op & 0xFF];
      translation_ptr = fast_thumb_block(translation_ptr, false, 13, op & 0xFF, true, h & 1, false);
    }
    else if (h == 0xBC || h == 0xBD)
    {
      cycle_count += bit_count[op & 0xFF];
      translation_ptr = fast_thumb_block(translation_ptr, true, 13, op & 0xFF, false, h & 1, false);
      known_mask &= ~(op & 0xFF);
      if (h & 1)
      {
        emit_indirect(indirect_target_thumb);
        SLOT_CYCLES();
      }
    }
    break;
    case 24: case 25:
      cycle_count += bit_count[op & 0xFF];
      if (op & 0xFF)
        translation_ptr = fast_thumb_block(translation_ptr, h >> 3 & 1, r8, op & 0xFF, false, false, ram_region);
      if (h & 8)
        known_mask &= ~(op & 0xFF);
      FORGET(r8);
      break;
    case 27: if (h == 0xDF)
    {
      if (t->kind == T_SWI)
      {
        if (swi_is_copy(op) && !ram_region)     /* RAM code might be copying over itself */
        {
          test failed = { B_EQ, reg_rv, 0 };
          FLUSH_CYCLES();
          mips_emit_jal(mips_absolute_offset(mips_swi_copy));
          mips_emit_addiu(reg_a0, reg_zero, op & 0xFF);
          P(branch_word(failed, 3));
          mips_emit_nop();
          EXIT_TO(pc + 2);
          mips_emit_nop();
        }
        mips_emit_lui(reg_a0, (pc + 2) >> 16);
        mips_emit_jal(mips_absolute_offset(execute_swi));
        mips_emit_ori(reg_a0, reg_a0, (pc + 2) & 0xFFFF);
        mips_emit_j(mips_absolute_offset(bios_swi_entrypoint));
        SLOT_CYCLES();
      }
      else
      {
        cycle_count += 64;
        if ((op & 0xFF) == 6)
        {
          arm_hle_div(thumb);
        }
        else
        {
          arm_hle_div_arm(thumb);
        }
        known_mask &= ~0xB;
      }
    }
    break;
    case 28:
      if (t->target < 0)
      {
        EXIT_TO(t->to);
      }
      else
      {
        test q = { B_ALWAYS, 0, 0 };
        INSIDE(t->target, q);
      }
      SLOT_CYCLES();
      break;
    case 30:
      if (i + 1 == count || tops[i + 1].kind != T_BL)   /* half of a call, on its own */
      {
        generate_load_imm(reg_r14, (pc + 4 + ((s32)(op << 21) >> 9)));
      }
      KNOW(14, pc + 4 + ((s32)(op << 21) >> 9));
      break;
    case 31: if (t->kind == T_BL)
    {
      u32 back = (pc + 2) | 1;
      mips_emit_lui(reg_r14, back >> 16);
      mips_emit_ori(reg_r14, reg_r14, back & 0xFFFF);
      EXIT_TO(t->to);
      SLOT_CYCLES();
    }
    else
    {
      u32 back = (pc + 2) | 1;
      mips_emit_addiu(reg_a0, reg_r14, (op & 0x7FF) * 2);
      generate_load_imm(reg_r14, back);
      emit_indirect(indirect_target_thumb);
      SLOT_CYCLES();
    }
    }

  next:
    /* Fill the slot after a check with the first word of this instruction if running it twice does no harm: a
     * calculation whose result is not one of its own inputs. */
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
        if (block_data[i].block_offset > first)
          block_data[i].block_offset -= 4;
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

  /* branches inside the block; to the head of a loop means to the check in front of it */
  #define PLACE_OF(index) (block_data[index].block_offset - (tops[index].entry & T_CHECK ? 8 : 0))
  for (k = 0; k < fixes; k++)
  {
    u8 *site = thumb_fixes[k].site;
    *((u16 *)site + 1) = ((s32)(PLACE_OF(thumb_fixes[k].target) - site) >> 2) - 1;
  }
  /* loops whose time has run out (bases -1), or that are waiting for something */
  for (k = 0; k < waits; k++)
  {
    thumb_wait *w = &thumb_waits[k];
    u8 *head = PLACE_OF((w->pc - start_pc) >> 1), *io[8];
    u32 ios = 0;
    *((u16 *)w->site + 1) = ((translation_ptr - w->site) >> 2) - 1;
    if (w->bases >= 0)
    {
      for (i = 0; i < 8; i++)
        if (w->bases >> i & 1)
        {
          mips_emit_srl(reg_temp, arm_to_mips_reg[i], 24);
          mips_emit_xori(reg_temp, reg_temp, 4);
          io[ios++] = translation_ptr;
          mips_emit_b(beq, reg_temp, reg_zero, 0);
          mips_emit_nop();
        }
      mips_emit_addu(reg_cycles, reg_zero, reg_zero);
    }
    mips_emit_lui(reg_a0, w->pc >> 16);
    mips_emit_jal(mips_absolute_offset(mips_update_gba));
    mips_emit_ori(reg_a0, reg_a0, w->pc & 0xFFFF);
    for (i = 0; i < ios; i++)
      *((u16 *)io[i] + 1) = ((translation_ptr - io[i]) >> 2) - 1;
    P(OP_I(mips_opcode_beq, 0, 0, ((s32)(head - translation_ptr) >> 2) - 1));
    mips_emit_nop();
  }

  translation_ptr = finish_block(translation_ptr, code_end, count, 2, exits, start_pc, start);
  if (ram_region)
    ram_translation_ptr = translation_ptr;
  else
    rom_translation_ptr = translation_ptr;
  return true;
}
#undef P
#undef R
