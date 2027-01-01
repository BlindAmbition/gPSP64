/* N64: translated blocks, and GBA memory seen through the TLB. Included by cpu_threaded.c.
 *
 * The TLB maps work RAM, video memory and the ROM pages that are loaded at their GBA addresses. Everything
 * else is left out, so touching it causes an exception, and mem_fault() decides:
 *  - a ROM page that is still on the cartridge gets loaded, and the instruction runs again;
 *  - the first write to video memory since the beam moved on first draws what is pending;
 *  - anything else (I/O, palette, sprite table, save chip, BIOS, unaligned, nowhere) will probably happen
 *    again at the same place, so the instruction is replaced by a jump to a small piece of code made for it,
 *    a "detour", that calls the right stub from mips_emit.h.
 */

#define KSEG(p)       ((u32)(p))
#define PHYSICAL(p)   ((u32)(p) & 0x1FFFFFFF)
#define TLB_LO(p, w)  (PHYSICAL(p) >> 12 << 6 | 3 << 3 | (w) << 2 | 3)      /* cached, writable or not, valid, global */

u32 tlb_pages[0x20000000 >> 15] __attribute__((aligned(16)));
u32 fault_regs[32];

void tlb_set(u32 index, u32 page_mask, u32 entry_hi, u32 lo0, u32 lo1);
void tlb_ready(u32 wired);
void tlb_forget(u32 address);
void tlb_put(u32 address, u32 lo0, u32 lo1);
extern u32 rom_tlb[][2];
extern u8 vec_refill[], vec_refill_end[], vec_general[], vec_general_end[];

/* ---------------------------------------------------------------- blocks */
typedef struct
{
  u32 key;              /* GBA address, bit 0 set for Thumb; NO_BLOCK for a detour */
  u32 next;             /* same hash value: offset in the ROM cache, or address of a ram_head */
  u32 total;            /* from here to the next head */
  u16 instructions;     /* at the end is a byte for each, how many N64 words it took */
  u8 first;             /* the word where the first one starts */
  u8 exits;             /* Thumb: in front of that list is one of branches out of the block, see thumb_n64.c */
} block_head;

#define list_bytes(n) (((n) + 7) & ~7)

/* Places that can jump to each other without anybody looking, and so are compared together. */
#define UNIT_RANGES 16
typedef struct ram_unit
{
  struct ram_unit *into;      /* has become part of this one */
  struct ram_place *places;
  u32 epoch;                  /* when it was last compared */
  u32 ranges;                 /* the pieces of GBA memory it was made from, all of them; 0: not known */
  struct { const u32 *from; u32 words; } range[UNIT_RANGES];
  u32 sum[2];                 /* of the words in there */
} ram_unit;

/* A GBA address in RAM (and Thumb or ARM) where a block starts. The code there may change, so there can be
 * several versions of the block. Direct jumps always go to the first one, which passes them on. */
typedef struct ram_place
{
  struct ram_unit *unit;      /* see unit_of() */
  struct ram_place *mate;     /* the next one in the unit */
  struct ram_place *next;     /* same hash value */
  u32 key;
  struct ram_head *now;       /* the version in use, if any */
  struct ram_head *first;
  u32 opening[2];             /* the first two words of the first version, which may be hidden by a jump */
  u32 cells;                  /* how many cells are known to ram_cells */
} ram_place;

typedef struct ram_head       /* one version */
{
  struct ram_head *next;      /* same hash value in ram_versions */
  ram_place *place;
  const u32 *source;          /* where the GBA code is */
  const u32 *copy;            /* what it was when it was translated */
  u32 words;
  u32 unused;
  block_head b;               /* key: NO_BLOCK for detours and places */
} ram_head;

typedef struct ram_cell       /* 16 bytes of RAM that belong to a place */
{
  struct ram_cell *next;
  ram_place *place;
  u32 cell;
} ram_cell;

#define NO_BLOCK      0xFFFFFFFF
#define RAM_HASH      256
#define CHUNK_SHIFT   12

#define RAM_CHUNK_SHIFT 10
#define RAM_CELLS     256
#define PATCHED       128

static ram_place *ram_hash[RAM_HASH];
static ram_head *ram_versions[RAM_HASH];
static ram_cell *ram_cells[RAM_CELLS];
static u32 ram_chunk[(RAM_TRANSLATION_CACHE_SIZE >> RAM_CHUNK_SHIFT) + 1];
static u32 ram_epoch;                           /* goes up each time RAM code is entered from outside */
static u32 patched[PATCHED], patched_count;     /* addresses of instructions that get changed while running */
extern u8 code_map[0x4010];                     /* mips_stub.S: where translated code came from, for fast_watch() */
u32 words_differ(const u32 *a, const u32 *b, u32 words);
void words_sum(const u32 *from, u32 words, u32 *sum);
void mips_ram_stale(void);

static u32 rom_chunk[(ROM_TRANSLATION_CACHE_SIZE >> CHUNK_SHIFT) + 1];      /* the block at or before each 4 KB step */
static u32 rom_first_block;

/* When there is no room for new blocks, those that were made first have to go: the cache is filled round and round, and
 * emptied a part at a time. */
#define ROM_PARTS       16
#define ROM_PART        (ROM_TRANSLATION_CACHE_SIZE / ROM_PARTS)
#define ROM_PART_ROOM   0x2000          /* left at the end of a part, for the end of its last block and for detours */
#define ROM_LINKS       0x6000
#define unlinked_exit   ((u32)mips_opcode_jal << 26 | (mips_absolute_offset(mips_link_exit_site) & 0x3FFFFFF))
static u32 rom_part;                    /* the one that is being filled */
static u32 rom_part_used[ROM_PARTS];    /* offset where the others end, or 0 */
static u32 rom_links[ROM_LINKS];        /* direct jumps between blocks: offset of the jump, and the part it goes to from bit 25 */
static u32 rom_link_count;
static u32 done_instructions, done_first, done_exits, done_start, done_end;             /* the block just translated */

typedef struct { u32 key, target; } jump_entry;
extern jump_entry jump_cache[1024][2];                                      /* mips_stub.S; the newer one first */
#define jump_slot(key) (((key) >> 1) & 1023)

/* Appends the list of instruction lengths to a finished block. */
static u8 *append_lengths(u8 *list, u8 *code_end, u32 count, u32 start_pc)
{
  u32 i;
  for (i = 0; i < count; i++)
  {
    u8 *next = i + 1 < count ? block_data[i + 1].block_offset : code_end;
    u32 words = (next - block_data[i].block_offset) >> 2;
    if (words > 255)
      fatal("RECOMPILER", "%d words for one instruction at %08x", words, start_pc);
    list[i] = words;
  }
  return list + list_bytes(count);
}
static u8 *finish_block(u8 *end, u8 *code_end, u32 count, u32 width, u32 exits, u32 start_pc, u8 *start)
{
  thumb_exit *table = (thumb_exit *)(((u32)end + 7) & ~7);
  u32 i;
  for (i = 0; i < exits; i++)
    table[i] = thumb_exits[i];
  done_instructions = count;
  done_first = (block_data[0].block_offset - start) >> 2;
  done_exits = exits;
  done_start = start_pc;
  done_end = start_pc + count * width;
  return append_lengths((u8 *)(table + exits), code_end, count, start_pc);
}

static void rom_note_block(u32 offset, u32 total)
{
  u32 c;
  for (c = ((offset - 1) >> CHUNK_SHIFT) + 1; c <= (offset + total - 1) >> CHUNK_SHIFT; c++)
    rom_chunk[c] = offset;
}

#define rom_hash(key) (((key) * 2654435761U) >> (32 - ROM_BRANCH_HASH_BITS))

static void rom_part_start(u32 part)
{
  rom_part = part;
  rom_translation_ptr = &rom_translation_cache[part ? part * ROM_PART : rom_cache_watermark];
  last_rom_translation_ptr = rom_translation_ptr;
  rom_part_limit = &rom_translation_cache[(part + 1) * ROM_PART - ROM_PART_ROOM];
}
static void rom_parts_reset(void)
{
  memset(rom_chunk, 0, sizeof(rom_chunk));
  memset(rom_part_used, 0, sizeof(rom_part_used));
  rom_link_count = 0;
  rom_part_start(0);
}

/* On to the next part. If it is not empty, nothing may lead to its blocks any more. */
__attribute__((noinline)) void rom_next_part(void)
{
  u32 at, i, n, from, to;
  jump_entry *j = jump_cache[0];

  rom_part_used[rom_part] = rom_translation_ptr - rom_translation_cache;
  rom_part_start((rom_part + 1) % ROM_PARTS);
  from = ((rom_translation_ptr - rom_translation_cache) + 7) & ~7;
  to = rom_part_used[rom_part];
  if (!to)
    return;
  rom_part_used[rom_part] = 0;
  rom_cache_flushes++;
  for (at = from; at < to; )
  {
    block_head *h = (block_head *)&rom_translation_cache[at];
    if (h->key != NO_BLOCK)
    {
      u32 *link = &rom_branch_hash[rom_hash(h->key)];
      while (*link != at)
        link = &((block_head *)&rom_translation_cache[*link])->next;
      *link = h->next;
    }
    at += h->total;
  }
  memset(&rom_chunk[rom_part * ROM_PART >> CHUNK_SHIFT], 0, (ROM_PART >> CHUNK_SHIFT) * sizeof(rom_chunk[0]));
  for (i = n = 0; i < rom_link_count; i++)
  {
    u32 site = rom_links[i] & 0x1FFFFFF;
    if (site >= from && site < to)
      continue;
    if (rom_links[i] >> 25 == rom_part)
    {
      u32 *jump = (u32 *)&rom_translation_cache[site];
      *jump = unlinked_exit;
      platform_cache_sync(jump, jump + 1);
    }
    else
      rom_links[n++] = rom_links[i];
  }
  rom_link_count = n;
  for (i = 0; i < sizeof(jump_cache) / sizeof(jump_entry); i++)
    if (j[i].target - (u32)rom_translation_cache - from < to - from)
      j[i].key = NO_BLOCK;
}

static u8 *rom_block(u32 pc, u32 thumb)
{
  u32 key = pc | thumb, tries;

  for (tries = 0; tries < 4; tries++)
  {
    u32 *link = &rom_branch_hash[rom_hash(key)];
    block_head *h;

    while (*link)
    {
      h = (block_head *)&rom_translation_cache[*link];
      if (h->key == key)
        return (u8 *)(h + 1) + block_prologue_size;
      link = &h->next;
    }

    if (rom_translation_ptr > rom_part_limit)
    {
      rom_next_part();
      continue;
    }
    h = (block_head *)(((u32)rom_translation_ptr + 7) & ~7);
    rom_translation_ptr = (u8 *)(h + 1);
    done_instructions = done_first = done_exits = 0;
    if (thumb ? translate_block_thumb(pc, false) : translate_block_arm(pc, false))
    {
      rom_translation_ptr = (u8 *)(((u32)rom_translation_ptr + 7) & ~7);
      h->key = key;
      h->next = 0;
      h->total = rom_translation_ptr - (u8 *)h;
      h->instructions = done_instructions;
      h->first = done_first;
      h->exits = done_exits;
      *link = (u8 *)h - rom_translation_cache;
      rom_note_block(*link, h->total);
      return (u8 *)(h + 1) + block_prologue_size;
    }
    rom_translation_ptr = (u8 *)h;      /* it did not fit */
    rom_next_part();
  }
  fatal("RECOMPILER", "no room for the block at %08x", pc);
}

/* ---------------------------------------------------------------- code in RAM
 * Games copy routines into RAM, replace them with others, and some change instructions of a routine while it
 * runs. So every block keeps a copy of the GBA code it was made from:
 *  - Code in ROM stores freely. But when RAM code is entered from outside, all blocks that can be reached from
 *    there by jumps (a "unit") are first compared with what is in memory now. As that is nearly always the same,
 *    comparing one sum for the whole unit comes first.
 *  - Code in RAM looks at code_map after its stores (fast_watch() in mips_fast.h). Where translated code has
 *    changed, ram_code_written() retires the blocks made from it.
 *  - A retired block is kept, and used again when the same code is back.
 *  - An instruction that gets changed by a routine nearby is given a block of its own, which leaves only that
 *    little block to be exchanged the next time. */
#define ram_entry(h)  ((u8 *)((h) + 1) + block_prologue_size)
#define ram_base(pc)  ((pc) < 0x03000000 ? ewram : iwram + 0x8000)
#define ram_mask(pc)  ((pc) < 0x03000000 ? 0x3FFFFu : 0x7FFFu)
#define ram_fold(pc)  ((pc) < 0x03000000 ? 0x02000000 | ((pc) & 0x3FFFF) : 0x03000000 | ((pc) & 0x7FFF))   /* mirrors */
#define ram_slot(key) (((key) >> 1) & (RAM_HASH - 1))
#define cell_bit(c)   ((c) < (0x03000000 >> 4) ? 1 : 2)

static u32 version_slot(u32 key, u32 opcode)
{
  return ((key ^ opcode * 2654435761U) * 2654435761U) >> 24;
}

static u32 patched_slot(u32 word)
{
  u32 i = ((word >> 2) * 2654435761U) >> 25;
  while (patched[i] && patched[i] != word)
    i = (i + 1) & (PATCHED - 1);
  return i;
}
static void patched_add(u32 word)
{
  u32 i = patched_slot(word);
  if (!patched[i] && patched_count < PATCHED / 2)
  {
    patched[i] = word;
    patched_count++;
  }
}
/* Should a block end before pc? width: size of the instruction before it */
static bool ram_split(u32 pc, u32 width)
{
  pc = ram_fold(pc);
  return patched_count && (patched[patched_slot(pc & ~3)] || patched[patched_slot((pc - width) & ~3)]);
}

/* What direct jumps to a place find: the first version itself, a jump to another one, or a call for help */
static void ram_open(ram_place *p, u32 op0, u32 op1)
{
  u32 *entry = (u32 *)ram_entry(p->first);
  entry[0] = op0;
  entry[1] = op1;
  platform_cache_sync(entry, entry + 2);
}
static ram_unit *unit_of(ram_place *p)
{
  ram_unit *u = p->unit;
  while (u->into)
    u = u->into;
  return p->unit = u;
}
static void ram_retire(ram_place *p)
{
  p->now = NULL;
  unit_of(p)->ranges = 0;
  ram_open(p, mips_opcode_jal << 26 | (mips_absolute_offset(mips_ram_stale) & 0x3FFFFFF), 0);
}
static void ram_use(ram_place *p, ram_head *h)
{
  p->now = h;
  unit_of(p)->ranges = 0;
  if (h == p->first)
    ram_open(p, p->opening[0], p->opening[1]);
  else
    ram_open(p, mips_opcode_j << 26 | (mips_absolute_offset(ram_entry(h)) & 0x3FFFFFF), 0);
}
static void ram_join(ram_place *a, ram_place *b)
{
  ram_unit *u = unit_of(a), *v = unit_of(b);
  ram_place *p = v->places;
  if (u == v)
    return;
  while (p->mate)
    p = p->mate;
  p->mate = u->places;
  u->places = v->places;
  v->into = u;
  u->ranges = 0;
  if (v->epoch != u->epoch)
    u->epoch = 0;
}
/* The sum over everything the unit was made from, piece by piece */
static void unit_sum(const ram_unit *u, u32 *sum)
{
  u32 i;
  sum[0] = sum[1] = 0;
  for (i = 0; i < u->ranges; i++)
    words_sum(u->range[i].from, u->range[i].words, sum);
}
static void unit_ranges(ram_unit *u)
{
  const ram_place *p;
  u32 n = 0, i, k;
  for (p = u->places; p; p = p->mate)
  {
    const u32 *from, *to;
    if (!p->now)
      continue;
    from = p->now->source;
    to = from + p->now->words;
    for (i = 0; i < n; )                              /* put it together with all that touch it */
    {
      const u32 *a = u->range[i].from, *b = a + u->range[i].words;
      if (a > to || b < from)
      {
        i++;
        continue;
      }
      from = MIN(from, a);
      to = MAX(to, b);
      n--;
      for (k = i; k < n; k++)
        u->range[k] = u->range[k + 1];
      i = 0;
    }
    if (n == UNIT_RANGES)                             /* too many: compare one by one */
    {
      u->ranges = 0;
      return;
    }
    u->range[n].from = from;
    u->range[n++].words = to - from;
  }
  u->ranges = n;
  unit_sum(u, u->sum);
}
static void ram_verify(ram_unit *u)
{
  ram_place *p;
  bool same = true;
  if (u->epoch == ram_epoch)
    return;
  u->epoch = ram_epoch;
  if (u->ranges)
  {
    u32 sum[2];
    unit_sum(u, sum);
    if (sum[0] == u->sum[0] && sum[1] == u->sum[1])
      return;
  }
  for (p = u->places; p; p = p->mate)
    if (p->now && words_differ(p->now->source, p->now->copy, p->now->words))
    {
      ram_retire(p);
      same = false;
    }
  if (same)
    unit_ranges(u);
}

static void ram_note(u32 at, u32 total)
{
  u32 c, offset = at - (u32)ram_translation_cache;
  for (c = ((offset - 1) >> RAM_CHUNK_SHIFT) + 1; c <= (offset + total - 1) >> RAM_CHUNK_SHIFT; c++)
    ram_chunk[c] = offset;
}

/* Everything in the RAM translation cache starts with a ram_head, so that ram_head_at() can walk through it. */
static ram_head *ram_other(u32 bytes)                 /* not a block, but something of this size */
{
  ram_head *h = (ram_head *)(((u32)ram_translation_ptr + 7) & ~7);
  h->b.key = NO_BLOCK;
  h->b.next = h->b.instructions = h->b.first = h->b.exits = 0;
  h->b.total = (sizeof(ram_head) + bytes + 7) & ~7;
  ram_translation_ptr = (u8 *)h + h->b.total;
  ram_note((u32)h, h->b.total);
  return h;
}

static bool ram_full(u32 bytes)
{
  if (ram_translation_ptr + bytes <= ram_translation_cache + RAM_TRANSLATION_CACHE_SIZE - TRANSLATION_CACHE_LIMIT_THRESHOLD)
    return false;
  flush_translation_cache_ram();
  return true;
}

static ram_head *ram_translate(ram_place *p)          /* NULL: the cache was full and has been emptied */
{
  ram_head *h = (ram_head *)(((u32)ram_translation_ptr + 7) & ~7);
  u32 pc = p->key & ~1, from, words, i, slot, *copy;
  const u32 *source;

  ram_translation_ptr = (u8 *)(h + 1);
  if (!(p->key & 1 ? translate_block_thumb(pc, true) : translate_block_arm(pc, true)))
    return NULL;
  from = done_start & ~3;
  words = (((done_end + 3) & ~3) - from) >> 2;
  source = (const u32 *)(ram_base(from) + (from & ram_mask(from)));
  copy = (u32 *)(ram_translation_ptr + ((u32)source & 4));      /* words_differ() takes two at a time */
  for (i = 0; i < words; i++)
    copy[i] = source[i];
  h->place = p;
  h->source = source;
  h->copy = copy;
  h->words = words;
  h->b.key = p->key;
  h->b.instructions = done_instructions;
  h->b.first = done_first;
  h->b.exits = done_exits;
  slot = version_slot(p->key, copy[0]);
  h->next = ram_versions[slot];
  ram_versions[slot] = h;
  if (!p->first)
  {
    p->first = h;
    p->opening[0] = ((u32 *)ram_entry(h))[0];
    p->opening[1] = ((u32 *)ram_entry(h))[1];
  }
  ram_translation_ptr = (u8 *)(((u32)(copy + words) + 7) & ~7);
  h->b.total = ram_translation_ptr - (u8 *)h;
  ram_note((u32)h, h->b.total);

  /* cells: 16 bytes each, all versions of a place start in the same one */
  i = ((from & 15) + words * 4 + 15) >> 4;
  if (i > p->cells)
  {
    ram_cell *cell = (ram_cell *)(ram_other((i - p->cells) * sizeof(ram_cell)) + 1);
    for (; p->cells < i; p->cells++, cell++)
    {
      u32 c = (from >> 4) + p->cells;
      cell->place = p;
      cell->cell = c;
      cell->next = ram_cells[c & (RAM_CELLS - 1)];
      ram_cells[c & (RAM_CELLS - 1)] = cell;
    }
  }
  return h;
}

static ram_place *ram_block(u32 pc, u32 thumb, bool outside)
{
  u32 key, tries;

  pc = ram_fold(pc);
  key = pc | thumb;
  if (outside && call_running < 2)      /* nobody else had a turn between two of a row of line interrupts */
    ram_epoch++;
  for (tries = 0; tries < 6; tries++)
  {
    ram_place *p;
    ram_head *h;
    u32 c, n;

    for (p = ram_hash[ram_slot(key)]; p && p->key != key; p = p->next) {}
    if (!p)
    {
      ram_unit *u;
      if (ram_full(sizeof(ram_unit) + sizeof(ram_place) + sizeof(ram_head)))
        continue;
      p = (ram_place *)(ram_other(sizeof(ram_place) + sizeof(ram_unit)) + 1);
      u = p->unit = (ram_unit *)(p + 1);
      u->into = NULL;
      u->places = p;
      u->epoch = ram_epoch;
      u->ranges = 0;
      p->mate = NULL;
      p->next = ram_hash[ram_slot(key)];
      ram_hash[ram_slot(key)] = p;
      p->key = key;
      p->now = p->first = NULL;
      p->cells = 0;
    }
    ram_verify(unit_of(p));
    if (p->now)
      return p;

    for (h = ram_versions[version_slot(key, address32(ram_base(pc), pc & ram_mask(pc) & ~3))]; h; h = h->next)
      if (h->place == p && !words_differ(h->source, h->copy, h->words))
        break;
    if (!h)
      h = ram_translate(p);
    if (!h)
      continue;
    ram_use(p, h);
    c = pc >> 4;
    for (n = ((pc & 12) + h->words * 4 + 15) >> 4; n; n--, c++)
      code_map[c & 0x3FFF] |= cell_bit(c);
    return p;
  }
  fatal("RECOMPILER", "no room for the block at %08x", pc);
}

/* The version of a block (or whatever else) that this N64 address belongs to. */
static ram_head *ram_head_at(u32 address)
{
  u32 at = (u32)ram_translation_cache + ram_chunk[(address - (u32)ram_translation_cache) >> RAM_CHUNK_SHIFT];
  while (1)
  {
    ram_head *h = (ram_head *)at;
    if (address < at + h->b.total)
      return h;
    at += h->b.total;
  }
}

static u32 instruction_at(const block_head *b, const u8 *lengths, u32 site)
{
  u32 i, words = ((site - (u32)(b + 1)) >> 2) - b->first;
  for (i = 0; i < b->instructions && words >= lengths[i]; i++)
    words -= lengths[i];
  return i;
}
#define ram_lengths(h) ((const u8 *)((u32)(h)->copy & ~7) - list_bytes((h)->b.instructions))

/* A store by code in RAM went to a place that translated code came from (mips_code_written in mips_stub.S).
 * Returns where to go on if the running block is out of date now. */
u8 *ram_code_written(u32 address, u32 bytes, u32 ra)
{
  u32 first = ram_fold(address & ~3), last = (first + bytes - 1) & ~3, c;
  ram_head *me = NULL;
  bool leave = false;

  if (address >> 25 != 1)               /* not RAM at all, it just has the same spot in the map */
    return NULL;
  for (c = first >> 4; c <= last >> 4; c++)
  {
    bool code = false;
    ram_cell *n;
    for (n = ram_cells[c & (RAM_CELLS - 1)]; n; n = n->next)
    {
      ram_place *p = n->place;
      ram_head *h = p->now;
      u32 a, to, start = p->key & ~3;
      bool changed = false;
      if (n->cell != c || !h)
        continue;
      to = MIN(last, MIN((c << 4) + 12, start + (h->words - 1) * 4));
      for (a = MAX(first, MAX(c << 4, start)); a <= to; a += 4)
        if (h->source[(a - start) >> 2] != h->copy[(a - start) >> 2])
        {
          changed = true;
          if (!me)
            me = ram_head_at(ra);
          if (a - ((me->b.key & ~3) - 0x1000) < 0x2000)         /* by a routine nearby */
            patched_add(a);
        }
      if (!changed)
      {
        code = true;
        continue;
      }
      ram_retire(p);
      if (h == me)
        leave = true;
    }
    if (!code)
      code_map[c & 0x3FFF] &= ~cell_bit(c);
  }
  if (!leave)
    return NULL;
  c = instruction_at(&me->b, ram_lengths(me), ra - 4) + 1;
  c = (me->b.key & ~1) + c * (me->b.key & 1 ? 2 : 4);
  first = (u32)ram_entry(ram_block(c, me->b.key & 1, false)->now);
  translate_icache_sync();
  return (u8 *)first;
}

/* A direct jump to a place with no version in use. */
u8 *ram_stale(u8 *ra)
{
  u32 key = ((ram_head *)(ra - 8 - block_prologue_size) - 1)->b.key;
  u8 *target = ram_entry(ram_block(key & ~1, key & 1, false)->now);
  translate_icache_sync();
  return target;
}

/* Has a DMA written to a place that translated code came from? */
bool fastmem_code_in(u32 address, u32 bytes)
{
  u32 c = (address >> 4) & 0x3FFF, n = ((address & 15) + bytes + 15) >> 4;
  while (n--)
  {
    if (code_map[c])
      return true;
    c = (c + 1) & 0x3FFF;
  }
  return false;
}

static void ram_forget_all(void)
{
  memset(ram_hash, 0, sizeof(ram_hash));
  memset(ram_versions, 0, sizeof(ram_versions));
  memset(ram_cells, 0, sizeof(ram_cells));
  memset(ram_chunk, 0, sizeof(ram_chunk));
  memset(patched, 0, sizeof(patched));
  memset(code_map, 0, sizeof(code_map));
  patched_count = 0;
}

bool rom_flush_wanted;                  /* the ROM's translated code is out of date */

static void jump_note(u32 key, u8 *target)
{
  jump_entry *line = jump_cache[jump_slot(key)];
  line[1] = line[0];
  line[0].key = key;
  line[0].target = (u32)target;
}

/* While a row of line interrupts is being handled (events.c), RAM code can be entered through the jump cache like ROM code:
 * nobody else has a turn in between. */
#define GUESTS 8
static u32 guests[GUESTS], guest_count;
void jump_guests_leave(void)
{
  while (guest_count)
  {
    u32 key = guests[--guest_count], i;
    for (i = 0; i < 2; i++)
      if (jump_cache[jump_slot(key)][i].key == key)
        jump_cache[jump_slot(key)][i].key = NO_BLOCK;
  }
}

static u8 *find_block(u32 pc, u32 thumb, bool outside)
{
  u32 region = pc >> 24;
  u8 *target;

  pc &= thumb ? ~1 : ~3;
  if (region == 2 || region == 3)
  {
    target = ram_entry(ram_block(pc, thumb, outside)->now);
    translate_icache_sync();
    if (call_running > 1 && guest_count < GUESTS)
    {
      guests[guest_count++] = pc | thumb;
      jump_note(pc | thumb, target);
    }
    return target;
  }
  if (region != 0 && (region < 6 || region > 13 || region == 7))
    fatal("GAME JUMPED NOWHERE", "pc %08x, from %08x, lr %08x", pc, reg[REG_PC], reg[REG_LR]);
  if (rom_flush_wanted)                 /* nothing goes back into the old code from here */
  {
    rom_flush_wanted = false;
    flush_translation_cache_rom();
  }
  target = rom_block(pc, thumb);
  translate_icache_sync();
  if (region != 6)
    jump_note(pc | thumb, target);
  return target;
}

u8 *block_lookup_address_arm(u32 pc)   { return find_block(pc, 0, true); }
u8 *block_lookup_address_thumb(u32 pc) { return find_block(pc, 1, true); }

/* A branch from code in RAM; ra: behind it and its delay slot. If it goes to RAM again, both become one unit, and next
 * time mips_ram_branch finds it in the jump cache. Direct jumps would go to the same address: see ram_open(). */
#define FROM_RAM 0x80000000
static u8 *find_from_ram(u32 pc, u32 thumb, u8 *ra)
{
  u32 region = pc >> 24, flushes = ram_cache_flushes;
  ram_place *me, *p;
  u8 *target;

  if (region != 2 && region != 3)
    return find_block(pc, thumb, false);
  pc &= thumb ? ~1 : ~3;
  me = ram_head_at((u32)ra - 8)->place;
  p = ram_block(pc, thumb, false);
  target = ram_entry(p->now);
  translate_icache_sync();
  if (flushes == ram_cache_flushes)
  {
    ram_join(me, p);
    jump_note(pc | thumb | FROM_RAM, ram_entry(p->first));
  }
  return target;
}
u8 *block_lookup_ram_arm(u32 pc, u8 *ra)   { return find_from_ram(pc, 0, ra); }
u8 *block_lookup_ram_thumb(u32 pc, u8 *ra) { return find_from_ram(pc, 1, ra); }

u8 *block_lookup_address_dual(u32 pc)
{
  if (pc & 1)
  {
    reg[REG_CPSR] |= 0x20;
    return find_block(pc, 1, true);
  }
  reg[REG_CPSR] &= ~0x20;
  return find_block(pc + 2, 0, true);
}

u8 *block_lookup_ram_dual(u32 pc, u8 *ra)
{
  if (pc & 1)
  {
    reg[REG_CPSR] |= 0x20;
    return find_from_ram(pc, 1, ra);
  }
  reg[REG_CPSR] &= ~0x20;
  return find_from_ram(pc + 2, 0, ra);
}

static block_head *rom_head_at(u32 address)
{
  u32 offset = address - (u32)rom_translation_cache, at = rom_chunk[offset >> CHUNK_SHIFT];
  if (!at)
    at = rom_first_block;
  while (1)
  {
    block_head *h = (block_head *)&rom_translation_cache[at];
    if (offset < at + h->total)
      return h;
    at += h->total;
  }
}

/* A branch out of a block is taken for the first time (see mips_link_exit_site): make it a direct jump. */
static u8 *link_exit(u32 pc, u8 *source, u32 thumb)
{
  bool in_ram = source >= ram_translation_cache;
  u32 region = pc >> 24;
  u8 *target;

  if (region == 2 || region == 3)       /* cannot come from ROM, that is too far away */
  {
    ram_place *me = ram_head_at((u32)source)->place, *p;
    u32 flushes = ram_cache_flushes;
    p = ram_block(pc & (thumb ? ~1 : ~3), thumb, !in_ram);
    target = ram_entry(p->now);
    if (in_ram && flushes == ram_cache_flushes)
    {
      ram_join(me, p);
      generate_branch_patch_unconditional(source, ram_entry(p->first));
    }
  }
  else
  {
    u32 flushes = rom_cache_flushes;
    target = find_block(pc, thumb, !in_ram);
    if (!in_ram && flushes == rom_cache_flushes && rom_link_count < ROM_LINKS)
    {
      rom_links[rom_link_count++] = (source - rom_translation_cache) | (target - rom_translation_cache) / ROM_PART << 25;
      generate_branch_patch_unconditional(source, target);
    }
  }
  platform_cache_sync(source, source + 4);
  translate_icache_sync();
  return target;
}

/* Every block keeps a list of where its branches go. */
u8 *link_exit_site(u8 *site)
{
  bool in_ram = site >= ram_translation_cache;
  const ram_head *rh = in_ram ? ram_head_at((u32)site) : NULL;
  const block_head *b = in_ram ? &rh->b : rom_head_at((u32)site);
  const u8 *lengths = in_ram ? ram_lengths(rh) : (const u8 *)b + b->total - list_bytes(b->instructions);
  const thumb_exit *e = (const thumb_exit *)lengths - b->exits;
  while (e->site != site)
    e++;
  return link_exit(e->to, site, b->key & 1);
}

/* ---------------------------------------------------------------- the address map */
#define PAGE_16K 0x6000
#define PAGE_64K 0x1E000

static u32 vram_open;           /* the 16 KB pieces that can be written, a bit for each */
static void vram_map(void)
{
  u32 i;
  for (i = 0; i < 3; i++)
    tlb_set(3 + i, PAGE_16K, 0x06000000 + i * 0x8000, TLB_LO(vram + i * 0x8000, vram_open >> i * 2 & 1), TLB_LO(vram + i * 0x8000 + 0x4000, vram_open >> i * 2 >> 1 & 1));
  tlb_ready(6);
}
/* A ROM page has been loaded (or dropped, block == NULL). */
static bool fastmem_ready;

/* From here on every piece's first write gets noticed again */
void fastmem_vram_watch(void)    { if (vram_open) { vram_open = 0; vram_map(); } }

void fastmem_rom_page(u32 page, u8 *block)
{
  static const u32 mirror[3] = { 0x08000000, 0x0A000000, 0x0C000000 };
  u32 m, rom_pages = gamepak_size >> 15;
  for (m = 0; m < 3; m++)
  {
    u32 n;
    for (n = page; n < (m == 2 ? 512u : 1024u); n += rom_pages)
    {
      u32 address = mirror[m] + (n << 15);
      tlb_pages[address >> 15] = block ? TLB_LO(block, 0) : 0;
      if (!block && fastmem_ready)
        tlb_forget(address);
    }
  }
}

/* A unit of the cartridge (rom_units.c), of which these pieces are there. The TLB can take a half when it is complete. */
void fastmem_rom_unit(u32 unit, const u8 *at, u32 pieces)
{
  u32 lo0 = !at ? 0 : (pieces & 0x0F) == 0x0F ? TLB_LO(at, 0) : 1;
  u32 lo1 = !at ? 0 : (pieces & 0xF0) == 0xF0 ? TLB_LO(at + 0x1000, 0) : 1;
  for (; unit < 0x2000000 >> 13; unit += gamepak_size >> 13)
  {
    rom_tlb[unit][0] = lo0;
    rom_tlb[unit][1] = lo1;
  }
}
void fastmem_forget_unit(u32 unit)
{
  static const u32 mirror[3] = { 0x08000000, 0x0A000000, 0x0C000000 };
  u32 m, n;
  if (!fastmem_ready)
    return;
  for (m = 0; m < 3; m++)
    for (n = unit; n < (m == 2 ? 0x1000000u : 0x2000000u) >> 13; n += gamepak_size >> 13)
      tlb_forget(mirror[m] + (n << 13));
}

/* Translated code wants something from the cartridge that the TLB does not know. */
static void fastmem_rom_piece(u32 address)
{
  u32 *pair = rom_tlb[(address & 0x1FFFFFF) >> 13];
  gamepak_range(address & ~0xFFF, 0x1000);
  if (!tlb_pages[address >> 15])
    tlb_put(address, pair[0], pair[1]);
  if (gamepak_peek(address - 0x1000))   /* data that is read from front to back? */
    gamepak_want((address & ~0xFFF) + 0x1000, 0x1000);
}

static void fastmem_init(void)
{
  u32 i;

  if (((u32)ewram & 0xFFFF) || ((u32)vram & 0x7FFF) || ((u32)iwram & 0x7FFF) || ((u32)gamepak_pages & 0x7FFF))
    fatal("RECOMPILER", "memory is not aligned: %08x %08x %08x %08x", (u32)ewram, (u32)vram, (u32)iwram, (u32)gamepak_pages);
  memset(tlb_pages, 0, sizeof(tlb_pages));
  memset(jump_cache, 0xFF, sizeof(jump_cache));
  for (i = 0; i < 512; i++)
  {
    u32 work = TLB_LO(ewram + (i & 7) * 0x8000, 1), fast = TLB_LO(iwram + 0x8000, 1);
    tlb_pages[(0x02000000 >> 15) + i] = tlb_pages[(0x12000000 >> 15) + i] = work;
    tlb_pages[(0x03000000 >> 15) + i] = tlb_pages[(0x13000000 >> 15) + i] = fast;
    tlb_pages[(0x06000000 >> 15) + i] = TLB_LO(vram + MIN(i & 3, 2) * 0x8000, 0);
  }
  for (i = 0; i < gamepak_size >> 15; i++)
    if (memory_map_read[(0x08000000 >> 15) + i])
      fastmem_rom_page(i, memory_map_read[(0x08000000 >> 15) + i]);

  for (i = 0; i < 32; i++)
    tlb_set(i, PAGE_16K, 0x80000000 + (i << 15), 0, 0);
  tlb_set(0, PAGE_16K, 0x03000000, TLB_LO(iwram + 0x8000, 1), TLB_LO(iwram + 0xC000, 1));
  tlb_set(1, PAGE_64K, 0x02000000, TLB_LO(ewram, 1), TLB_LO(ewram + 0x10000, 1));
  tlb_set(2, PAGE_64K, 0x02020000, TLB_LO(ewram + 0x20000, 1), TLB_LO(ewram + 0x30000, 1));
  vram_open = 0;
  vram_map();

  memcpy((void *)0x80000000, vec_refill, vec_refill_end - vec_refill);
  memcpy((void *)0x80000180, vec_general, vec_general_end - vec_general);
  platform_sync_code((void *)0x80000000, (void *)0x80000300);
  fastmem_ready = true;
}

/* ---------------------------------------------------------------- what mapped memory cannot do */
/* 1: the part of the ROM code cache that is being filled has no room for another detour, 2: the RAM code cache. Until somebody
 * makes room, the instruction in question ends up here every time. player.c does before the next frame, at the latest. */
u32 cache_full;
u32 mem_faults[4];              /* statistics: ROM pages, first writes, detours, emergency detours */
static u32 spare_detour[24] __attribute__((aligned(32)));
extern u32 gpio[];                                                          /* gba_memory.c */
void mips_gpio_write(void);

static bool has_delay_slot(u32 op)
{
  u32 code = op >> 26, f = op & 63;
  return (code >= 1 && code <= 7) || (code >= 20 && code <= 23) || (code == 0 && (f == 8 || f == 9));
}

/* Code for one particular memory instruction at N64 address site: works out the address and value again from
 * the same registers, calls the stub for that kind of memory, and goes on after the instruction. */
/* It starts either at the site, or, with in_front, at the instruction before it. */
static u8 *emit_detour(u8 *translation_ptr, u32 *site, u32 region, u32 size, bool store, bool sign, u32 alignment,
 u32 pc, u32 next_pc, bool block, bool last, bool *in_front)
{
  u32 op = *site, rt = (op >> 16) & 31, base = (op >> 21) & 31;
  s32 offset = (s16)op;
  u32 stub, *back = site + 1;

  /* Bytes and halfwords: the low address bits have been flipped, and bytes to be stored moved up by 0x10000000.
   * Usually that is what the instruction in front does; then this code stands in for both. Where the translator
   * knew the address it is part of the offset. */
  *in_front = false;
  if (size == 2)
  {
    if (base != reg_a0 || offset)
    {
      mips_emit_addiu(reg_a0, base, offset);
    }
  }
  else
  {
    u32 before = site[-1], flip = word_order_flip(size);
    bool alias = store && size == 0;
    if (base == reg_temp)
    {
      /* Not if that one is the delay slot of a branch (the check at the head of a loop): no jump may stand there. The
       * branch would be lost when it is taken, and a loop that waits for something would never let time go by. An
       * emulator does what was meant, a console does not. */
      *in_front = !has_delay_slot(site[-2]);
      if (!*in_front)
        ;
      else if ((before >> 26) == mips_opcode_xori && !alias)
      {
        base = (before >> 21) & 31;
        mips_emit_addiu(reg_a0, base, offset);          /* a multiple of 4 */
        flip = 0;
      }
      else if ((before >> 26) == mips_opcode_xori)      /* ARM: lui at; xor at, at, base; xori at, at, 3 */
        *in_front = false;
      else if ((before >> 26) == 0 && (before & 63) == mips_special_xor)        /* Thumb: xor at, base, $19 */
      {
        mips_emit_xor(reg_a0, (before >> 21) & 31, (before >> 16) & 31);
        mips_emit_addiu(reg_a0, reg_a0, offset);
      }
      else
        fatal("RECOMPILER", "unknown memory instruction %08x %08x", before, op);
      if (!*in_front)
      {
        mips_emit_addiu(reg_a0, reg_temp, offset);
      }
    }
    else
    {
      mips_emit_addiu(reg_a0, base, offset);
    }
    if (flip)
    {
      if (alias)
      {
        mips_emit_lui(reg_rv, 0x1000);
        mips_emit_ori(reg_rv, reg_rv, 3);
        mips_emit_xor(reg_a0, reg_a0, reg_rv);
      }
      else
      {
        mips_emit_xori(reg_a0, reg_a0, flip);
      }
    }
  }
  if (block)                            /* LDM and STM ignore the lowest bits */
  {
    emit_align_reg(reg_a0, 2);
  }

  if (store && size == 1 && region == 8 && !alignment)
  {
    /* the clock chip's pins: often the same value several times in a row */
    u8 *other;
    u32 same = (u32)gpio;
    mips_emit_lui(reg_rv, (same + 0x8000) >> 16);
    mips_emit_lw(reg_temp, reg_rv, same);
    mips_emit_lw(reg_a2, reg_rv, same + 4);
    mips_emit_xor(reg_temp, reg_temp, reg_a0);
    mips_emit_xor(reg_a2, reg_a2, rt);
    mips_emit_or(reg_temp, reg_temp, reg_a2);
    mips_emit_b_filler(bne, reg_temp, reg_zero, other);
    generate_mov(reg_a1, rt);
    mips_emit_j(mips_absolute_offset(back));
    mips_emit_nop();
    generate_branch_patch_conditional(other, translation_ptr);
    mips_emit_jal(mips_absolute_offset(mips_gpio_write));
    mips_emit_nop();
    mips_emit_j(mips_absolute_offset(back));
    mips_emit_nop();
  }
  else if (store)
  {
    stub = size < 2 ? tmemst[size][region] : tmemst[last ? 2 : 3][region];
    if (last)
    {
      generate_load_imm(reg_rv, next_pc);
    }
    if (rt != reg_a1)
    {
      generate_mov(reg_a1, rt);
    }
    mips_emit_jal(mips_absolute_offset(stub));
    if (last) { generate_mov(reg_a2, reg_rv); } else { mips_emit_nop(); }
    mips_emit_j(mips_absolute_offset(back));
    mips_emit_nop();
  }
  else
  {
    stub = size == 0 ? tmemld[sign ? 1 : 0][region] :
           size == 1 ? tmemld[(sign ? 4 : 2) + alignment][region] :
           block ? tmemld[10][region] : tmemld[6 + alignment][region];
    generate_load_imm(reg_a1, pc);
    mips_emit_jal(mips_absolute_offset(stub));
    mips_emit_nop();
    mips_emit_j(mips_absolute_offset(back));
    generate_mov(rt, reg_rv);
  }
  return translation_ptr;
}

/* Called for every exception except the break instructions that lead to detours. Returns where to go on. */
u32 mem_fault(u32 epc, u32 cause, u32 address, u32 cycles)
{
  static u32 busy;
  u32 *site = (u32 *)epc, op, code, size, region, i, pc, next_pc, width, gba_op, alignment;
  bool in_ram, store, block, last, in_front;
  u32 before = ((u32 *)epc)[-1];
  block_head *h;
  ram_head *rh;
  const u8 *lengths;
  u8 *detour, *end;

  if (!(cause & 0x7C))
    platform_stuck(epc, fault_regs[31], fault_regs[29]);
  if (busy || epc < (u32)rom_translation_cache || epc >= (u32)ram_translation_cache + RAM_TRANSLATION_CACHE_SIZE)
    crash(epc, cause, address, fault_regs[31], fault_regs[29]);
  busy = 1;

  op = *site;
  code = op >> 26;
  store = code >= mips_opcode_sb;
  size = code & 3;                      /* 0 byte, 1 half, 3 word */
  if (size == 3)
    size = 2;
  if (code < 0x20 || code > 0x2B || code == 0x22 || code == 0x26 || code == 0x2A)
    crash(epc, cause, address, fault_regs[31], fault_regs[29]);
  address ^= word_order_flip(size);
  if (store && size == 0)
    address -= 0x10000000;
  region = MIN(address >> 24, 15);
  alignment = size == 2 ? address & 3 : size == 1 ? address & 1 : 0;

  if (!store && !alignment && region >= 8 && region <= 12 && (address & 0x1FFFFFF) < gamepak_size && !tlb_pages[address >> 15])
  {
    fastmem_rom_piece(address);
    mem_faults[0]++;
    busy = 0;
    return epc;
  }
  if (store && !alignment && region == 6 && size && (address & 0xFFFFFF) < 0x18000 && !(vram_open >> ((address & 0x1FFFF) >> 14) & 1))
  {
    reg[CYCLES_LEFT] = cycles;
    VRAM_CHANGES();
    VRAM_CHANGED(address & 0x1FFFF);
    vram_open |= 1 << ((address & 0x1FFFF) >> 14);
    vram_map();
    mem_faults[1]++;
    busy = 0;
    return epc;
  }

  /* which GBA instruction is this? */
  in_ram = epc >= (u32)ram_translation_cache;
  rh = in_ram ? ram_head_at(epc) : NULL;
  h = in_ram ? &rh->b : rom_head_at(epc);
  if (h->key == NO_BLOCK)
    crash(epc, cause, address, fault_regs[31], fault_regs[29]);
  lengths = in_ram ? ram_lengths(rh) : (u8 *)h + h->total - list_bytes(h->instructions);
  width = h->key & 1 ? 2 : 4;
  i = instruction_at(h, lengths, epc);
  if (i >= h->instructions)
    crash(epc, cause, address, fault_regs[31], fault_regs[29]);
  pc = (h->key & ~1) + i * width;
  next_pc = pc + width;
  gba_op = in_ram ? (width == 2 ? address16(ram_base(pc), pc & ram_mask(pc)) : address32(ram_base(pc), pc & ram_mask(pc)))
                  : (width == 2 ? address16(code_page(pc), pc & 0x7FFF) : address32(code_page(pc), pc & 0x7FFF));
  block = width == 2 ? (gba_op & 0xF600) == 0xB400 || (gba_op & 0xF000) == 0xC000 : (gba_op >> 25 & 7) == 4;
  /* a store that can have side effects is the last thing its instruction does */
  last = !block || site[1] >> 26 != mips_opcode_sw;

  detour = in_ram ? ram_translation_ptr : rom_translation_ptr;
  end = in_ram ? ram_translation_cache + RAM_TRANSLATION_CACHE_SIZE : rom_part_limit + ROM_PART_ROOM;
  detour = (u8 *)(((u32)detour + 7) & ~7);
  if (detour + 192 > end)
  {
    /* no room left before the next clean-up: use a throw-away detour and leave the instruction alone */
    u8 *after = emit_detour((u8 *)spare_detour, site, region, size, store, code < 0x24, alignment, pc, next_pc, block, last, &in_front);
    platform_sync_code(spare_detour, after);
    mem_faults[3]++;
    cache_full |= in_ram ? 2 : 1;
    detour = (u8 *)spare_detour;
  }
  else
  {
    block_head *d = in_ram ? &((ram_head *)detour)->b : (block_head *)detour;
    u8 *first = (u8 *)(d + 1);
    u8 *after = emit_detour(first, site, region, size, store, code < 0x24, alignment, pc, next_pc, block, last, &in_front);
    after = (u8 *)(((u32)after + 7) & ~7);
    d->key = NO_BLOCK;
    d->next = d->instructions = d->first = d->exits = 0;
    d->total = after - detour;
    platform_sync_code(first, after);
    if (in_ram)
    {
      ram_note((u32)detour, d->total);
      ram_translation_ptr = last_ram_translation_ptr = after;
    }
    else
    {
      rom_note_block(detour - rom_translation_cache, d->total);
      rom_translation_ptr = last_rom_translation_ptr = after;
    }
    if (in_front)
    {
      site[-1] = mips_opcode_j << 26 | (mips_absolute_offset(first) & 0x3FFFFFF);
      site[0] = 0;
      platform_sync_code(site - 1, site + 1);
    }
    else
    {
      site[0] = ((u32)first - (u32)rom_translation_cache) >> 2 << 6 | 0x0D;     /* break */
      platform_sync_code(site, site + 1);
    }
    mem_faults[2]++;
    detour = first;
  }
  if (in_front && ((before >> 21) & 31) == reg_temp)    /* "xori at, at, flip" has run this time: undo it */
    fault_regs[reg_temp] ^= word_order_flip(size);
  busy = 0;
  return (u32)detour;
}
