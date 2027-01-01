/* N64: what would the interrupt handler do if it were called now? Included by events.c.
 *
 * FireRed switches the interrupt after every line on for some of its battle transitions and never off again. For the rest of
 * the battle its handler is called 228 times a frame, only to find that nobody wants anything. A GBA spends an eighth of its
 * time on that, this player would spend a third.
 *
 * dry_follow() goes through the handler one instruction after the other without changing anything. If it gets to the end and
 * everything would be the same as before, except for the stack below the place where it began, the call can be left out:
 * only the time that it takes has to pass. The memory it has looked at is noted. As long as that has not changed, the answer
 * has not either.
 *
 * It knows the plain ARM and Thumb instructions, RAM and ROM, and the three interrupt registers. Whatever else a handler
 * uses, it does something then.
 *
 * What most handlers do is little: they look at which line it is, take a number for it from a table, and put that into a few
 * registers of the picture. While going through one, the instructions that have to do with the line are written down (line_op):
 * what a value is made of, which way a comparison has to go, what goes into which register. The rest of the handler, nine tenths
 * of it, is the same for every line. So the next lines only need these few steps, see calls_do(). */
#define DRY_SEEN  24
#define DRY_KEPT  32
#define DRY_STEPS 300                           /* instructions. It does something if it takes more */

typedef struct { u32 at, value; } word_at;
static word_at dry_seen[DRY_SEEN], dry_kept[DRY_KEPT];  /* words of RAM: read; written, but only here */
static u32 dry_seens, dry_kepts, dry_seen_ie;
static u32 dry_ie, dry_if, dry_ime;
static u32 dry_time;                            /* cycles, counted like the translator does */

/* ---------------------------------------------------------------- what depends on the line */
enum { LINE_READ, LINE_CALC, LINE_SHIFT, LINE_MULTIPLY, LINE_LOAD, LINE_STORE, LINE_WAY };
typedef struct { u8 kind, what, a, b; u32 va, vb; } line_op;    /* a, b: the step whose result it is, from 1; 0: the number va, vb */
#define LINE_OPS 40
#define TO_COLOUR 255                           /* LINE_STORE: not to this register, but to colour vb of the palette */
#define JUNK 255                                /* the flags have gone into this number: good for nothing but putting them back */
static line_op line_ops[LINE_OPS];
static u32 line_steps;
static u8 tags[16], tag_flags;                  /* where registers and flags come from, like a and b */
static bool flags_plain;                        /* they are from a calculation without a carry: only zero and minus count */
static u8 kept_tags[DRY_KEPT];
static u32 kept_bits[DRY_KEPT];                 /* the part of the word that is known */
static bool dry_noting;

static bool line_note(u32 kind, u32 what, u32 ta, u32 va, u32 tb, u32 vb)       /* its result has the number line_steps */
{
  if (!dry_noting || line_steps == LINE_OPS || ta == JUNK || tb == JUNK)
    return false;
  line_ops[line_steps++] = (line_op){ kind, what, ta, tb, va, vb };
  return true;
}
/* May an instruction that depends on the flags go the way it goes now? */
static bool line_way(u32 cond, bool yes)
{
  if (!tag_flags || cond >= 14)
    return true;
  if (flags_plain && (cond >> 1 == 1 || cond >> 1 == 3 || cond >> 1 >= 4))
    return false;
  return line_note(LINE_WAY, cond << 1 | yes, tag_flags, 0, 0, 0);
}
static struct { u32 r[16], cpsr, spsr, bank[2][2]; } cpu;       /* bank: r13 and r14 of system and interrupt mode */

static inline u32 dry_place(u32 address)        /* of the word, without mirrors */
{
  return address >> 24 == 2 ? address & 0x0203FFFC : address & 0x03007FFC;
}
static inline u32 ram_word(u32 place)
{
  return address32(memory_map_read[place >> 15], place & 0x7FFC);
}

/* The word that an address is in. False: this handler does something, or cannot be followed. */
static bool dry_word(u32 address, u32 *value)
{
  u32 i, region = address >> 24;
  if (region == 2 || region == 3)
  {
    u32 at = dry_place(address);
    for (i = 0; i < dry_kepts; i++)
      if (dry_kept[i].at == at)
      {
        *value = dry_kept[i].value;
        return true;
      }
    *value = ram_word(at);
    for (i = 0; i < dry_seens; i++)
      if (dry_seen[i].at == at)
        return true;
    if (dry_seens == DRY_SEEN)
      return false;
    dry_seen[dry_seens].at = at;
    dry_seen[dry_seens++].value = *value;
    return true;
  }
  if (region >= 8 && region <= 13)
  {
    *value = address32(gamepak_code(address), address & 0x7FFC);
    return true;
  }
  if ((address & ~3) == 0x04000200)
    *value = dry_ie | dry_if << 16;
  else if ((address & ~3) == 0x04000208)
    *value = dry_ime;
  else
    return false;
  return true;
}

static inline u32 line_load(u32 address, u32 size)      /* from RAM */
{
  u32 word = ram_word(dry_place(address)) >> (address & 3) * 8;
  return size < 4 ? word & ((1u << size * 8) - 1) : word;
}
static u32 line_now;                            /* the line whose interrupt it is */
static inline u32 line_read(u32 address, u32 size)
{
  u32 dispstat = read_ioreg(REG_DISPSTAT) & ~7;
  u32 word = dispstat | (line_now >= 160) | 2 | (line_now == dispstat >> 8) << 2 | line_now << 16;
  word >>= (address & 3) * 8;
  return word & ((1u << size * 8) - 1);
}
/* The registers of the picture that can be written from line to line without more ado */
static inline bool line_register(u32 address)
{
  return address - 0x04000010 < 0x10 || address - 0x04000040 < 0x16;
}

/* ta: where the address comes from. *tag: where the value comes from */
static bool dry_load(u32 address, u32 size, u32 *value, u32 ta, u8 *tag)        /* size: bytes */
{
  u32 word, i;
  *tag = 0;
  if (address & (size - 1))
    return false;
  if (ta)                                       /* from a table */
  {
    if (address >> 25 != 1)
      return false;
    for (i = 0; i < dry_kepts; i++)
      if (dry_kept[i].at == dry_place(address))
        return false;
    if (!line_note(LINE_LOAD, size, ta, address, 0, 0))
      return false;
    *tag = line_steps;
    *value = line_load(address, size);
    return true;
  }
  if ((address & ~3) == 0x04000004 && size < 4) /* DISPSTAT, VCOUNT */
  {
    if (!line_note(LINE_READ, size, 0, address, 0, 0))
      return false;
    *tag = line_steps;
    *value = line_read(address, size);
    return true;
  }
  if (!dry_word(address, &word))
    return false;
  for (i = 0; i < dry_kepts; i++)
    if (dry_kept[i].at == dry_place(address) && address >> 25 == 1)
    {
      u32 bits = (size < 4 ? (1u << size * 8) - 1 : ~0u) << (address & 3) * 8;
      if (kept_tags[i] ? kept_bits[i] != bits : bits & ~kept_bits[i])
        return false;
      *tag = kept_tags[i];
    }
  word >>= (address & 3) * 8;
  *value = size < 4 ? word & ((1u << size * 8) - 1) : word;
  return true;
}

static bool dry_store(u32 address, u32 size, u32 value, u32 ta, u32 tag)
{
  u32 i, at, shift = (address & 3) * 8, mask = size == 4 ? ~0u : ((1u << size * 8) - 1) << shift, old = 0;
  if (address & (size - 1) || ta)
    return false;
  if (address >> 24 == 4)
  {
    if (size == 1)
      return false;
    if (line_register(address) && line_register(address + size - 2))
    {
      if (!line_note(LINE_STORE, (address & 0xFF) >> 1, tag, value, 0, 0))
        return false;
      if (size == 2)
        return true;
      if (tag)                                  /* the upper half */
      {
        if (!line_note(LINE_SHIFT, 1, tag, value, 0, 16))
          return false;
        tag = line_steps;
      }
      return line_note(LINE_STORE, ((address & 0xFF) >> 1) + 1, tag, value >> 16, 0, 0);
    }
    if (tag)
      return false;
    if ((address & ~3) == 0x04000200)
    {
      if (mask & 0xFFFF)
        dry_ie = value & 0x3FFF;
      if (mask >> 16)
        dry_if &= ~(value << shift >> 16);
      return true;
    }
    dry_ime = value & 1;
    return address == 0x04000208;
  }
  if (address >> 24 == 5 && size > 1)           /* a colour, or two */
  {
    if (!line_note(LINE_STORE, TO_COLOUR, tag, value, 0, (address & 0x3FF) >> 1))
      return false;
    if (size == 2)
      return true;
    if (tag)
    {
      if (!line_note(LINE_SHIFT, 1, tag, value, 0, 16))
        return false;
      tag = line_steps;
    }
    return line_note(LINE_STORE, TO_COLOUR, tag, value >> 16, 0, ((address & 0x3FF) >> 1) + 1);
  }
  if (address >> 25 != 1)
    return false;
  if (tag && dry_place(address) - (cpu.bank[1][0] - 128) >= 128 && dry_place(address) - (cpu.bank[0][0] - 128) >= 128)
    return false;                               /* only on the stacks */
  if (tag && size < 4)                          /* what does not fit gets lost */
  {
    if (!line_note(LINE_CALC, 0, tag, value, 0, (1u << size * 8) - 1))
      return false;
    tag = line_steps;
  }
  at = dry_place(address);
  for (i = 0; i < dry_kepts; i++)
    if (dry_kept[i].at == at)
      break;
  if (i == DRY_KEPT)
    return false;
  if (i < dry_kepts)
  {
    old = dry_kept[i].value;
    if ((tag || kept_tags[i]) && kept_bits[i] & ~mask)
      return false;                             /* two halves from different places */
  }
  else
  {
    kept_bits[i] = 0;
    if (at - (cpu.bank[1][0] - 128) >= 128 && at - (cpu.bank[0][0] - 128) >= 128)       /* on the stack nobody cares what was there */
    {
      if (!dry_word(address, &old))
        return false;
      kept_bits[i] = ~0u;
    }
    dry_kept[dry_kepts++].at = at;
  }
  kept_bits[i] |= mask;
  kept_tags[i] = tag;
  dry_kept[i].value = (old & ~mask) | (value << shift & mask);
  return true;
}

static bool dry_mode(u32 psr)                   /* only between system and interrupt mode */
{
  u32 was = (cpu.cpsr & 0x1F) == 0x12, now = (psr & 0x1F) == 0x12;
  if ((!now && (psr & 0x1F) != 0x1F) || tags[13] || tags[14])
    return false;
  if (was != now)
  {
    cpu.bank[was][0] = cpu.r[13];
    cpu.bank[was][1] = cpu.r[14];
    cpu.r[13] = cpu.bank[now][0];
    cpu.r[14] = cpu.bank[now][1];
  }
  return true;
}

static inline bool dry_condition(u32 cond)
{
  u32 n = cpu.cpsr >> 31, z = cpu.cpsr >> 30 & 1, c = cpu.cpsr >> 29 & 1, v = cpu.cpsr >> 28 & 1, yes;
  switch (cond >> 1)
  {
    case 0: yes = z; break;
    case 1: yes = c; break;
    case 2: yes = n; break;
    case 3: yes = v; break;
    case 4: yes = c && !z; break;
    case 5: yes = n == v; break;
    case 6: yes = n == v && !z; break;
    default: return !(cond & 1);
  }
  return yes ^ (cond & 1);
}

static u32 dry_shift(u32 kind, u32 value, u32 by, u32 *carry)   /* by: 1 to 32, or 0 for nothing */
{
  if (!by)
    return value;
  if (kind == 3)
  {
    by &= 31;
    value = by ? value >> by | value << (32 - by) : value;
    *carry = value >> 31;
    return value;
  }
  if (by > 32)
    by = kind == 2 ? 32 : 33;
  if (kind == 0)
  {
    *carry = by > 32 ? 0 : value >> (32 - by) & 1;
    return by > 31 ? 0 : value << by;
  }
  *carry = by > 32 ? 0 : value >> (by - 1) & 1;
  if (kind == 1)
    return by > 31 ? 0 : value >> by;
  return (u32)((s32)value >> MIN(by, 31));
}

static inline void dry_nz(u32 value)
{
  cpu.cpsr = (cpu.cpsr & 0x3FFFFFFF) | (value & 0x80000000) | (u32)!value << 30;
}
/* a + b + carry with all four flags. A subtraction is a + ~b + 1. */
static u32 dry_add(u32 a, u32 b, u32 carry, bool flags)
{
  u64 sum = (u64)a + b + carry;
  u32 result = (u32)sum;
  if (flags)
  {
    dry_nz(result);
    cpu.cpsr = (cpu.cpsr & 0xCFFFFFFF) | (u32)(sum >> 32) << 29 | ((~(a ^ b) & (a ^ result)) >> 31) << 28;
  }
  return result;
}

/* What follows is the arithmetic itself; the steps of a line use it, too.
 * The sixteen calculations of ARM, which Thumb has under other numbers. False: no result to be kept */
static bool dry_calculate(u32 what, u32 a, u32 b, u32 carry, bool flags, u32 *result)
{
  u32 c = cpu.cpsr >> 29 & 1;
  switch (what)
  {
    case 0: case 8:   *result = a & b; break;
    case 1: case 9:   *result = a ^ b; break;
    case 2: case 10:  *result = dry_add(a, ~b, 1, flags); return what == 2;
    case 3:           *result = dry_add(b, ~a, 1, flags); return true;
    case 4: case 11:  *result = dry_add(a, b, 0, flags); return what == 4;
    case 5:           *result = dry_add(a, b, c, flags); return true;
    case 6:           *result = dry_add(a, ~b, c, flags); return true;
    case 7:           *result = dry_add(b, ~a, c, flags); return true;
    case 12:          *result = a | b; break;
    case 13:          *result = b; break;
    case 14:          *result = a & ~b; break;
    default:          *result = ~b; break;
  }
  if (flags)
  {
    dry_nz(*result);
    cpu.cpsr = (cpu.cpsr & ~(1u << 29)) | carry << 29;
  }
  return what != 8 && what != 9;
}

/* The same, and a note of where it comes from. *tag gets where the result comes from; *failed: it cannot be noted */
static bool dry_calculate_tagged(u32 what, u32 a, u32 ta, u32 b, u32 tb, u32 carry, bool flags, u32 *result, u32 *tag, bool *failed)
{
  bool keep;
  *tag = 0;
  if (what == 13 || what == 15)                 /* no first operand */
    ta = 0;
  if (ta | tb)
  {
    if ((ta == JUNK || tb == JUNK) && !flags && (what == 14 || what == 12 || what == 13 || what == 0))
      *tag = JUNK;
    else
    {
      if ((what >= 5 && what <= 7) || !line_note(LINE_CALC, what | flags << 4, ta, a, tb, b))
      {
        *failed = true;
        return false;
      }
      *tag = line_steps;
    }
  }
  else if (what >= 5 && what <= 7 && tag_flags) /* with the carry */
    *failed = true;
  keep = dry_calculate(what, a, b, carry, flags, result);
  if (flags)
  {
    bool plain = !(what >= 2 && what <= 7) && what != 10 && what != 11;
    if (*tag == 0 && plain && tag_flags && tag_flags != JUNK)
      tag_flags = JUNK;                         /* a mixture of old and new ones: simply not to be used */
    else
      tag_flags = *tag;
    flags_plain = plain;
  }
  return keep;
}
static u32 dry_shift_tagged(u32 kind, u32 value, u32 tv, u32 by, u32 tb, u32 *carry, u32 *tag, bool *failed)
{
  *tag = 0;
  if (tv | tb && (tb || by))
  {
    if (!line_note(LINE_SHIFT, kind, tv, value, tb, by))
      *failed = true;
    *tag = line_steps;
  }
  else if (tv)
    *tag = tv;
  return dry_shift(kind, value, by, carry);
}

static bool dry_several(u32 list, u32 at, bool load)
{
  u32 i;
  for (i = 0; i < 16; i++)
    if (list >> i & 1)
    {
      if (!(load ? dry_load(at, 4, &cpu.r[i], 0, &tags[i]) : dry_store(at, 4, cpu.r[i], 0, tags[i])))
        return false;
      at += 4;
    }
  return true;
}

/* The step that adds two numbers of which at least one depends on the line. 0: not possible */
static u32 line_sum(u32 a, u32 ta, u32 b, u32 tb, bool minus)
{
  if (ta == JUNK || tb == JUNK || !line_note(LINE_CALC, minus ? 2 : 4, ta, a, tb, b))
    return 0;
  return line_steps;
}
static bool dry_transfer(u32 op, u32 offset, u32 to, u32 size)  /* ARM: one load or store. to: where the offset comes from */
{
  u32 *r = cpu.r, rn = op >> 16 & 15, rd = op >> 12 & 15;
  u32 moved = r[rn] + (op >> 23 & 1 ? offset : -offset), at = op >> 24 & 1 ? moved : r[rn], value = r[rd], ta = 0;
  bool load = op >> 20 & 1, back = !(op >> 24 & 1) || op >> 21 & 1;
  u8 tag = 0;
  if (tags[rn] | to)
  {
    if (back || !(ta = offset || to ? line_sum(r[rn], tags[rn], offset, to, !(op >> 23 & 1)) : tags[rn]))
      return false;
  }
  if (!(load ? dry_load(at, size, &value, ta, &tag) : dry_store(at, size, size < 4 ? value & ((1u << size * 8) - 1) : value, ta, tags[rd])))
    return false;
  if (back)
    r[rn] = moved;
  if (load)
  {
    r[rd] = value;
    tags[rd] = tag;
  }
  dry_time += load ? 2 : 1;
  return true;
}

/* One instruction. r[15] is already where the instruction would see it, and `next` where it goes on. False: it does something,
 * and nothing has been done. */
static bool dry_arm(u32 op, u32 *next)
{
  u32 *r = cpu.r, rn = op >> 16 & 15, rd = op >> 12 & 15, value, carry = cpu.cpsr >> 29 & 1, tag = 0;
  bool yes = dry_condition(op >> 28), failed = false;
  if (!line_way(op >> 28, yes))
    return false;
  if (!yes)
    return true;
  if ((op & 0x0FFFFFF0) == 0x012FFF10)                          /* bx */
  {
    *next = r[op & 15];
    return !tags[op & 15];
  }
  if ((op & 0x0FBF0FFF) == 0x010F0000)                          /* mrs */
  {
    r[rd] = op >> 22 & 1 ? cpu.spsr : cpu.cpsr;
    tags[rd] = !(op >> 22 & 1) && tag_flags ? JUNK : 0;
    return rd != 15;
  }
  if ((op & 0x0FB0FFF0) == 0x0120F000)                          /* msr */
  {
    u32 mask = (op >> 16 & 1 ? 0xFF : 0) | (op >> 19 & 1 ? 0xFF000000 : 0);
    value = r[op & 15];
    if (tags[op & 15] && tags[op & 15] != JUNK)
      return false;
    if (op >> 22 & 1)
    {
      if (tags[op & 15])
        return false;
      cpu.spsr = (cpu.spsr & ~mask) | (value & mask);
      return (cpu.cpsr & 0x1F) == 0x12;
    }
    if (mask & 0xFF && (value & 0x20 || !dry_mode(value)))
      return false;
    if (mask >> 24)
      tag_flags = tags[op & 15];
    cpu.cpsr = (cpu.cpsr & ~mask) | (value & mask);
    return true;
  }
  switch (op >> 25 & 7)
  {
    case 0:
      if ((op & 0x90) == 0x90)                                  /* halfwords. No multiplications */
      {
        u32 offset = op >> 22 & 1 ? (op >> 4 & 0xF0) | (op & 15) : r[op & 15];
        if ((op & 0x60) != 0x20 || rd == 15)
          return false;
        return dry_transfer(op, offset, op >> 22 & 1 ? 0 : tags[op & 15], 2);
      }
      if ((op & 0x01900000) == 0x01000000)                      /* other oddities among the comparisons */
        return false;
      value = r[op & 15];
      if (op >> 4 & 1)                                          /* (r15 would be 4 more) */
      {
        if ((op & 15) == 15 || rn == 15)
          return false;
        if (tags[op >> 8 & 15])
          return false;
        value = dry_shift_tagged(op >> 5 & 3, value, tags[op & 15], r[op >> 8 & 15] & 0xFF, 0, &carry, &tag, &failed);
      }
      else
      {
        u32 by = op >> 7 & 31, kind = op >> 5 & 3;
        if (!by && kind == 3)                                   /* rrx */
          return false;
        value = dry_shift_tagged(kind, value, tags[op & 15], by || !kind ? by : 32, 0, &carry, &tag, &failed);
      }
      break;
    case 1:
      if ((op & 0x01900000) == 0x01000000)
        return false;
      value = dry_shift(3, op & 0xFF, op >> 7 & 30, &carry);
      break;
    case 2: case 3:
    {
      u32 offset = op & 0xFFF;
      if (op >> 25 & 1)
      {
        if (op & 0xFF0)                                         /* no shifted offsets */
          return false;
        offset = r[op & 15];
        tag = tags[op & 15];
      }
      return rd != 15 && dry_transfer(op, offset, tag, op >> 22 & 1 ? 1 : 4);
    }
    case 4:
    {
      u32 n = 0, list = op & 0xFFFF, base = r[rn], from;
      for (value = list; value; value &= value - 1)
        n += 4;
      if (op >> 22 & 1 || !list || rn == 15 || list >> 15 || tags[rn])
        return false;
      from = op >> 23 & 1 ? base + (op >> 24 & 1 ? 4 : 0) : base - n + (op >> 24 & 1 ? 0 : 4);
      dry_time += n / 4;
      if (!dry_several(list, from, op >> 20 & 1))
        return false;
      if (op >> 21 & 1 && !(op >> 20 & 1 && list >> rn & 1))
        r[rn] = op >> 23 & 1 ? base + n : base - n;
      return true;
    }
    case 5:                                                     /* b, bl */
      if (op >> 24 & 1)
      {
        r[14] = r[15] - 4;
        tags[14] = 0;
      }
      *next = r[15] + ((s32)(op << 8) >> 6);
      return true;
    default:
      return false;
  }
  if (rd == 15 && (op >> 21 & 15) - 8 > 3)
    return false;
  if (dry_calculate_tagged(op >> 21 & 15, r[rn], tags[rn], value, tag, carry, op >> 20 & 1, &value, &tag, &failed))
  {
    r[rd] = value;
    tags[rd] = tag;
  }
  return !failed;
}

static bool dry_thumb_memory(u32 base, u32 tb, u32 offset, u32 to, u32 size, bool load, u32 rd)
{
  u32 value = cpu.r[rd], at = base + offset, ta = 0;
  if (tb | to && !(ta = offset || to ? line_sum(base, tb, offset, to, false) : tb))
    return false;
  if (!(load ? dry_load(at, size, &cpu.r[rd], ta, &tags[rd]) : dry_store(at, size, size < 4 ? value & ((1u << size * 8) - 1) : value, ta, tags[rd])))
    return false;
  dry_time += !load ? 1 : cpu.r[15] >> 24 >= 8 ? rom_load_cycles : 2;
  return true;
}

static bool dry_thumb(u32 op, u32 *next)
{
  u32 *r = cpu.r, rd = op & 7, rs = op >> 3 & 7, rn = op >> 6 & 7, value, carry = cpu.cpsr >> 29 & 1, tag;
  bool failed = false;
#define CALC(what, a, ta, b, tb) do { if (dry_calculate_tagged(what, a, ta, b, tb, carry, true, &value, &tag, &failed)) { r[rd] = value; tags[rd] = tag; } } while (0)
  switch (op >> 11)
  {
    case 0: case 1: case 2:                                     /* shifts */
      value = op >> 6 & 31;
      value = dry_shift_tagged(op >> 11, r[rs], tags[rs], value || op >> 11 == 0 ? value : 32, 0, &carry, &tag, &failed);
      CALC(13, 0, 0, value, tag);
      return !failed;
    case 3:
    {
      u32 b = op >> 10 & 1 ? rn : r[rn], tb = op >> 10 & 1 ? 0 : tags[rn];
      CALC(op >> 9 & 1 ? 2 : 4, r[rs], tags[rs], b, tb);
      return !failed;
    }
    case 4: case 5: case 6: case 7:
    {
      static const u8 what[4] = { 13, 10, 4, 2 };
      rd = op >> 8 & 7;
      CALC(what[op >> 11 & 3], r[rd], tags[rd], op & 0xFF, 0);
      return !failed;
    }
    case 8:
      if (op >> 10 & 1)                                         /* with all registers, bx */
      {
        rd = (op & 7) | (op >> 4 & 8);
        rs = op >> 3 & 15;
        switch (op >> 8 & 3)
        {
          case 0:
            value = r[rd] + r[rs];
            tag = 0;
            if (tags[rd] | tags[rs] && !(tag = line_sum(r[rd], tags[rd], r[rs], tags[rs], false)))
              return false;
            break;
          case 1: CALC(10, r[rd], tags[rd], r[rs], tags[rs]); return !failed;
          case 2: value = r[rs]; tag = tags[rs]; break;
          default: *next = r[rs]; return !(op & 0x80) && !tags[rs];
        }
        if (rd == 15)
        {
          *next = value | 1;
          return !tag;
        }
        r[rd] = value;
        tags[rd] = tag;
        return true;
      }
      else
      {
        static const s8 what[16] = { 0, 1, -1, -2, -3, 5, 6, -4, 8, -5, 10, 11, 12, -6, 14, 15 };
        s32 w = what[op >> 6 & 15];
        if (w >= 0)
        {
          CALC(w, r[rd], tags[rd], r[rs], tags[rs]);
          return !failed;
        }
        if (w == -5)                                            /* neg */
        {
          CALC(2, 0, 0, r[rs], tags[rs]);
          return !failed;
        }
        if (w == -6)                                            /* mul */
        {
          tag = 0;
          if (tags[rd] | tags[rs])
          {
            if (!line_note(LINE_MULTIPLY, 1, tags[rd], r[rd], tags[rs], r[rs]))
              return false;
            tag = line_steps;
          }
          dry_nz(r[rd] *= r[rs]);
          tags[rd] = tag_flags = tag;
          flags_plain = true;
          dry_time += 2;
          return true;
        }
        if (tags[rs])
          return false;
        value = dry_shift_tagged(-w - 1, r[rd], tags[rd], r[rs] & 0xFF, 0, &carry, &tag, &failed);
        CALC(13, 0, 0, value, tag);
        return !failed;
      }
    case 9:
      return dry_thumb_memory((r[15] & ~3) + (op & 0xFF) * 4, 0, 0, 0, 4, true, op >> 8 & 7);
    case 10: case 11:                                           /* with an offset in a register */
    {
      static const u8 size[4] = { 4, 2, 1, 0 };
      u32 what = op >> 9 & 7;
      return what != 3 && what != 7 && dry_thumb_memory(r[rs], tags[rs], r[rn], tags[rn], size[what & 3], what >> 2, rd);
    }
    case 12: case 13: return dry_thumb_memory(r[rs], tags[rs], op >> 4 & 0x7C, 0, 4, op >> 11 & 1, rd);
    case 14: case 15: return dry_thumb_memory(r[rs], tags[rs], op >> 6 & 31, 0, 1, op >> 11 & 1, rd);
    case 16: case 17: return dry_thumb_memory(r[rs], tags[rs], op >> 5 & 0x3E, 0, 2, op >> 11 & 1, rd);
    case 18: case 19: return dry_thumb_memory(r[13], tags[13], (op & 0xFF) * 4, 0, 4, op >> 11 & 1, op >> 8 & 7);
    case 20: r[op >> 8 & 7] = (r[15] & ~3) + (op & 0xFF) * 4; tags[op >> 8 & 7] = 0; return true;
    case 21: r[op >> 8 & 7] = r[13] + (op & 0xFF) * 4; tags[op >> 8 & 7] = tags[13]; return true;
    case 22: case 23:
    {
      u32 list = op & 0xFF, n = 0;
      if ((op & 0xFF00) == 0xB000)
      {
        r[13] += op & 0x80 ? -(op & 0x7F) * 4 : (op & 0x7F) * 4;
        return true;
      }
      if ((op & 0x0600) != 0x0400 || tags[13])
        return false;
      for (value = list; value; value &= value - 1)
        n += 4;
      dry_time += n / 4;
      if (op >> 11 & 1)                                         /* pop */
      {
        if (!dry_several(list, r[13], true))
          return false;
        r[13] += n;
        if (op >> 8 & 1)
        {
          u8 from;
          if (!dry_load(r[13], 4, &value, 0, &from) || from)
            return false;
          *next = value | 1;
          r[13] += 4;
        }
        return true;
      }
      if (op >> 8 & 1)
      {
        list |= 1 << 14;
        n += 4;
      }
      if (!dry_several(list, r[13] - n, false))
        return false;
      r[13] -= n;
      return true;
    }
    case 26: case 27:                                           /* conditional branches */
    {
      bool yes = dry_condition(op >> 8 & 15);
      if ((op >> 8 & 15) > 13 || !line_way(op >> 8 & 15, yes))
        return false;
      if (yes)
        *next = r[15] + (s32)(s8)op * 2 + 1;
      return true;
    }
    case 28:
      *next = r[15] + ((s32)(op << 21) >> 20) + 1;
      return true;
    case 30:                                                    /* bl: first half, second half */
      r[14] = r[15] + ((s32)(op << 21) >> 9);
      tags[14] = 0;
      return true;
    case 31:
      if (tags[14])
        return false;
      value = r[14] + (op & 0x7FF) * 2;
      r[14] = (r[15] - 2) | 1;
      *next = value | 1;
      return true;
    default:
      return false;
  }
#undef CALC
}

/* The CPU as it is when the BIOS calls the game's handler. Returns where that is. */
static u32 dry_begin(void)
{
  u32 vector = 0;
  dry_seens = dry_kepts = 0;
  line_steps = tag_flags = 0;
  memset(tags, 0, sizeof tags);
  dry_ie = dry_seen_ie = read_ioreg(REG_IE);
  dry_if = IRQ_HBLANK;
  dry_ime = 1;
  dry_time = 13;                                /* the BIOS on the way in */
  memcpy(cpu.r, reg, sizeof cpu.r);
  cpu.bank[0][0] = reg[REG_SP];
  cpu.bank[0][1] = reg[REG_LR];
  cpu.bank[1][0] = REG_MODE(MODE_IRQ)[5];
  cpu.r[13] = cpu.bank[1][0] - 24;
  cpu.r[14] = 0x30;
  cpu.r[0] = 0x04000000;
  cpu.cpsr = 0x92;
  cpu.spsr = reg[REG_CPSR];
  dry_word(0x03007FFC, &vector);
  return vector;
}

/* From there on until it does something. Does it get back to the BIOS (0x30) without? */
static bool dry_follow(u32 next)
{
  u32 steps;
  for (steps = 0; steps < DRY_STEPS && next != 0x30; steps++)
  {
    u32 pc = next & ~1, region = pc >> 24;
    const u8 *block;
    if (region == 2 || region == 3)
      block = memory_map_read[pc >> 15];
    else if (region >= 8 && region <= 13)
      block = gamepak_code(pc);
    else
      return false;
    dry_time += code_cycles[region][~next & 1];
    if (next & 1)
    {
      cpu.r[15] = pc + 4;
      next += 2;
      if (!dry_thumb(address16(block, pc & 0x7FFE), &next))
        return false;
    }
    else
    {
      cpu.r[15] = pc + 8;
      next += 4;
      if (pc & 3 || !dry_arm(address32(block, pc & 0x7FFC), &next))
        return false;
    }
  }
  return next == 0x30;
}

/* Has the game's memory the words in it that the handler has written? The stacks do not count. */
static bool dry_same_memory(void)
{
  u32 i, irq = REG_MODE(MODE_IRQ)[5], sys = reg[REG_SP];
  for (i = 0; i < dry_kepts; i++)
    if (dry_kept[i].at - (irq - 128) >= 128 && dry_kept[i].at - (sys - 128) >= 128 && ram_word(dry_kept[i].at) != dry_kept[i].value)
      return false;
  return true;
}

/* It is back at the BIOS. Is everything as it was? */
static bool dry_same(void)
{
  u32 i;
  for (i = 4; i < 15; i++)
    if (tags[i])
      return false;
  return (cpu.cpsr & 0x1F) == 0x12 && cpu.r[13] == REG_MODE(MODE_IRQ)[5] - 24 && cpu.spsr == reg[REG_CPSR] &&
         cpu.bank[0][0] == reg[REG_SP] && cpu.bank[0][1] == reg[REG_LR] && !memcmp(cpu.r + 4, reg + 4, 8 * 4) &&
         dry_ie == dry_seen_ie && dry_ime == 1 && !dry_if && dry_same_memory();
}

static bool words_same(const word_at *w, u32 n)
{
  for (; n--; w++)
    if (ram_word(w->at) != w->value)
      return false;
  return true;
}

/* ---------------------------------------------------------------- the answer, and how long it holds */
static bool call_idle;                          /* the last answer: nothing would happen */
static u32 call_cost;                           /* how long a call takes that does nothing */
static u32 dry_tries, dry_pause, dry_busy;      /* left in this frame; frames without any; how often it was in vain */
static u32 ways_pause;                          /* the same for way_find() */

static void dry_new_frame(void)
{
  if (dry_pause)
    dry_pause--;
  if (ways_pause)
    ways_pause--;
  dry_tries = dry_pause ? 0 : 8;
}

static bool calls_idle(void)
{
  if (reg[CPU_MODE] & 0xF || read_ioreg(REG_IF) & read_ioreg(REG_IE) & ~IRQ_HBLANK)
    return false;                               /* the game is in the BIOS, or another interrupt is on its way: a bad moment */
  if (dry_seens && read_ioreg(REG_IE) == dry_seen_ie && words_same(dry_seen, dry_seens))
    return call_idle;
  call_idle = false;
  if (!dry_tries)
    return false;
  dry_tries--;
  dry_noting = false;
  call_idle = dry_follow(dry_begin()) && dry_same();
  if (call_idle)
  {
    dry_busy = 0;
    call_cost = dry_time + 8;                   /* the BIOS on the way out */
  }
  else                                          /* that will not change soon, so ask less and less often */
  {
    dry_busy = MIN(dry_busy + 1, 16);
    dry_pause = dry_busy;
    dry_tries = 0;
  }
  return call_idle;
}

/* The game sleeps in the BIOS's Halt. Would it only look at something after this interrupt and go to sleep again at the same place?
 * (Crystal Advance Redux waits for the end of a picture like this.) The answer holds as long as its registers and what it looks at are the same. */
static bool sleeps_again(void)
{
  static struct { u32 regs[15], seens; word_at seen[DRY_SEEN]; bool again; } nap;
  u32 i, svc = REG_MODE(MODE_SUPERVISOR)[5], frame[6], next, start[15];
  if (address32(bios_rom, 0x3E0) != 0xE5C32301 || address32(bios_rom, 0x94) != 0xE8BD4004 || reg[REG_LR] != 0x94 ||
      reg[REG_SP] >> 25 != 1 || svc >> 25 != 1 || (reg[REG_SP] | svc) & 3)
    return false;
  if (nap.seens && !memcmp(nap.regs, reg, sizeof nap.regs) && words_same(nap.seen, nap.seens))
    return nap.again;
  for (i = 0; i < 6; i++)                       /* what swi_vector in core/bios-source/core.s has put on the stacks */
    frame[i] = ram_word(dry_place(i < 2 ? reg[REG_SP] + i * 4 : svc + (i - 2) * 4));
  next = frame[5] | (frame[2] >> 5 & 1);
  nap.again = next & 1;
  dry_noting = false;
  for (i = 0; i < 2 && nap.again; i++)          /* twice, with opposite flags: they must not matter */
  {
    u32 word, swi;
    dry_begin();
    dry_seens = 0;
    dry_if = 0;
    memcpy(cpu.r, reg, sizeof cpu.r);
    cpu.r[2] = frame[0];
    cpu.r[14] = frame[1];
    cpu.r[13] += 8;
    cpu.r[11] = frame[3];
    cpu.r[12] = frame[4];
    cpu.cpsr = (i ? ~frame[2] & 0xF0000000 : frame[2] & 0xF0000000) | 0x1F;
    memcpy(start, cpu.r, sizeof start);
    nap.again = !dry_follow(next) && dry_seens && cpu.r[15] - 2 == (next & ~1) && dry_same_memory() && dry_ie == dry_seen_ie && dry_ime == 1;
    cpu.r[3] = start[3];                        /* the BIOS's Halt does not keep this one */
    swi = cpu.r[15] - 4;
    nap.again = nap.again && !memcmp(start, cpu.r, sizeof start) && dry_word(swi, &word) && (word >> (swi & 2) * 8 & 0xFFFF) == 0xDF02;
  }
  for (i = 0; i < 6 && dry_seens < DRY_SEEN; i++)               /* they decide, too */
  {
    dry_seen[dry_seens].at = dry_place(i < 2 ? reg[REG_SP] + i * 4 : svc + (i - 2) * 4);
    dry_seen[dry_seens++].value = frame[i];
  }
  memcpy(nap.regs, reg, sizeof nap.regs);
  memcpy(nap.seen, dry_seen, sizeof nap.seen);
  nap.seens = dry_seens;
  dry_seens = 0;                                /* calls_idle() has to begin anew */
  return nap.again;
}

/* May the calls be left out? While the game sleeps, only if it does so in the BIOS's own loop (IntrWait, from 0x49C), which looks
 * whether the interrupt it waits for has come and goes back to sleep, or in one of its own that is like that. */
static bool cpu_waits_well(void)
{
  if (reg[CPU_HALT_STATE] == CPU_ACTIVE)
    return true;
  if (reg[REG_PC] == 0x3E4)
    return sleeps_again();
  return !(reg[REG_PC] - 0x49C >= 0x38 || address32(bios_rom, 0x49C) != 0xE5C25301 || reg[0] & ram_word(0x03007FF8) & 0xFFFF);
}
static bool calls_useless(void) { return cpu_waits_well() && calls_idle(); }

/* ---------------------------------------------------------------- the calls of a row of lines
 * A way through the handler: what it needs, and what it does with the line. */
typedef struct
{
  line_op op[LINE_OPS];
  word_at seen[DRY_SEEN];
  u32 steps, seens, ie, cost;                   /* steps 0: free */
} line_way_through;
#define WAYS 4
static line_way_through ways[WAYS];
static u32 ways_next, ways_vain;

/* Takes this way for line_now. False: it goes another way at some place, and nothing has been done. */
static bool way_take(const line_way_through *w)
{
  u32 result[LINE_OPS + 1], i, stores = 0;
  struct { u32 to, value, colour; } store[LINE_OPS];
  const line_op *o = w->op;
  for (i = 1; i <= w->steps; i++, o++)
  {
    u32 a = o->a ? result[o->a] : o->va, b = o->b ? result[o->b] : o->vb, carry = 0, value = 0;
    switch (o->kind)
    {
      case LINE_READ:  value = line_read(o->va, o->what); break;
      case LINE_LOAD:
        if (a >> 25 != 1 || a & (o->what - 1))
          return false;
        value = line_load(a, o->what);
        break;
      case LINE_MULTIPLY: value = a * b; dry_nz(value); break;
      case LINE_SHIFT: value = dry_shift(o->what, a, b, &carry); break;
      case LINE_CALC:
        if (o->what == 4) value = a + b;        /* the usual ones */
        else if (o->what == 0x1D) { value = b; dry_nz(b); }
        else dry_calculate(o->what & 15, a, b, 0, o->what >> 4, &value);
        break;
      case LINE_STORE:
        store[stores].to = o->what;
        store[stores].colour = o->vb;
        store[stores++].value = a & 0xFFFF;
        break;
      default:
        if (dry_condition(o->what >> 1) != (o->what & 1))
          return false;
    }
    result[i] = value;
  }
  for (i = 0; i < stores; i++)                  /* the line itself was drawn before */
  {
    static const u16 masks[11] = { ~0, ~0, ~0, ~0, 0x3F3F, 0x3F3F, ~0, ~0, 0x3FFF, 0x1F1F, 0x1F };        /* from WIN0H on, as in write_io_now */
    u32 to = store[i].to, value = store[i].value, scroll = to < 0x10;
    if (to == TO_COLOUR)
    {
      u32 at = store[i].colour * 2;
      if (readaddress16(palette_ram, at) == value)
        continue;
      if (line_now < 160 && !calls_dma)
        record_lines(line_now + 1);
      reg[PAL_UPDATED] = 1;
      PAL_NOTED(at);
      address16(palette_ram, at) = eswap16(value);
      palette_ram_converted[at >> 1] = convert_palette(value);
      continue;
    }
    if (scroll)
      value &= 0x1FF;
    else
      value &= masks[to - 0x20];
    if (value == (scroll ? read_ioreg(to) & 0x1FFu : read_ioreg(to)))
      continue;
    if (line_now < 160 && !calls_dma)
      record_lines(line_now + 1);
    write_ioreg(to, value);
    video_dirty |= scroll ? 1 : to == REG_WIN0H || to == REG_WIN1H ? 4 : to == REG_BLDY ? 16 : 2;
  }
  return true;
}
static bool way_open(const line_way_through *w) { return w->steps && w->ie == read_ioreg(REG_IE) && words_same(w->seen, w->seens); }

static const line_way_through *way_find(const line_way_through *not_this)
{
  u32 i;
  line_way_through *w;
  if (ways_pause)
    return NULL;
  dry_noting = true;
  i = dry_follow(dry_begin()) && dry_same() && line_steps;
  dry_noting = false;
  if (!i)
  {
    ways_vain = MIN(ways_vain + 1, 60);
    ways_pause = ways_vain;
    dry_seens = 0;
    return NULL;
  }
  ways_vain = 0;
  w = &ways[ways_next];
  ways_next = (ways_next + 1) % WAYS;
  memcpy(w->op, line_ops, line_steps * sizeof *line_ops);
  memcpy(w->seen, dry_seen, dry_seens * sizeof *dry_seen);
  w->steps = line_steps;
  w->seens = dry_seens;
  w->ie = dry_seen_ie;
  w->cost = dry_time + 8;
  dry_seens = 0;                                /* calls_idle() has to begin anew */
  return w;
}

/* The calls of the lines up to, but without, `end`, one after the other. What it could not do is left: calls_from says from where.
 * Returns the time that they take. */
static u32 calls_do(u32 end)
{
  const line_way_through *w = NULL;
  u32 time = 0, i;
  bool ram = false;                             /* a DMA that could change what the handler reads */
  if (reg[CPU_MODE] & 0xF || read_ioreg(REG_IF) & read_ioreg(REG_IE) & ~IRQ_HBLANK || !cpu_waits_well())
    return 0;
  for (i = 0; calls_dma && i < 4; i++)
    ram |= dma[i].start_type == DMA_START_HBLANK && dma[i].dest_address >> 24 != 4;
  for (; calls_from < end; calls_from++)
  {
    line_now = calls_from;
    if (calls_dma && line_now < 160)
      time += hdma_lines(line_now + 1);
    if (!w || (ram && !way_open(w)) || !way_take(w))
    {
      const line_way_through *was = w;
      for (w = NULL, i = 0; i < WAYS && !w; i++)
        if (&ways[i] != was && way_open(&ways[i]) && way_take(&ways[i]))
          w = &ways[i];
      if (!w && !((w = way_find(was)) && way_take(w)))
        break;
    }
    time += w->cost;
  }
  return time;
}

/* A save state has been loaded: nothing that was found out before is true any more. */
void dry_forget(void)
{
  memset(ways, 0, sizeof(ways));
  ways_next = ways_vain = ways_pause = 0;
  dry_tries = dry_pause = dry_busy = dry_seens = dry_kepts = 0;
  call_idle = false;
}
