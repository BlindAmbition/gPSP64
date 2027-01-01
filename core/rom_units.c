/* N64: the parts of the cartridge that are in memory. Included by gba_memory.c.
 *
 * Reading 4 KB from the cartridge takes 0.75 ms, and the game stands still until they are there. What it wants are small
 * things from all over the place: a script here, a table there, some samples. So the memory is given out in units of 8 KB,
 * the oldest makes room for a new one, and of a unit only the pieces (1 KB each) are read that somebody asks for. The
 * others follow when there is nothing else to do (gamepak_idle). 8 KB is also what one entry of the TLB covers with its
 * smallest pages, two of 4 KB; rom_tlb has such an entry for every unit, for the refill handler in n64/fastmem.S.
 *
 * As in gpSP there are pages of 32 KB in memory_map_read as well, for games that fit into the memory as a whole, for page 0
 * with the pins of the clock chip, and for what the interpreter is running. They are four units next to each other. */
#define UNIT_SHIFT   13
#define UNIT         (1 << UNIT_SHIFT)
#define UNITS        (0x2000000 >> UNIT_SHIFT)
#define PIECE_SHIFT  10
#define PIECE        (1 << PIECE_SHIFT)
#define ALL_PIECES   0xFF
#define STARTED      256
#define MAX_SLOTS    1024                       /* 8 MB */

u32 rom_tlb[UNITS][2] __attribute__((aligned(16)));     /* EntryLo0 and EntryLo1 */
static u8 rom_pieces[UNITS];                    /* bit n: KB n of this unit is there */
static u16 rom_slot[UNITS];                     /* its place in the pool, from 1, or 0 */
static u16 slot_unit[MAX_SLOTS];                /* the unit in there, from 1, or 0 */
static u32 slot_hand;                           /* the next one to be given away */
static u16 started[STARTED];                    /* units that are not complete, in a ring */
static u32 started_in, started_out;
static s32 idle_unit = -1;                      /* some pieces of this one are on their way */
static u32 idle_pieces;
u32 gamepak_page_loads;                         /* statistics */

#define slots               (gamepak_page_count * 4)
#define unit_of(address)    ((((address) & 0x1FFFFFF) >> UNIT_SHIFT) % (gamepak_size >> UNIT_SHIFT))
#define unit_place(unit)    (&gamepak_pages[(rom_slot[unit] - 1) << UNIT_SHIFT])
#define whole_page(unit)    memory_map_read[(0x08000000 >> 15) + ((unit) >> 2)]
/* what has to be added to the lowest 15 bits of the address */
#define for_address(at, address, size) ((at) - ((address) & 0x7FFF & -(size)))

static void unit_changed(u32 unit)
{
#ifdef HAVE_DYNAREC
  fastmem_rom_unit(unit, rom_slot[unit] ? unit_place(unit) : NULL, rom_pieces[unit]);
#endif
}

static void idle_finish(void)
{
  s32 unit = idle_unit;
  if (unit < 0)
    return;
  platform_rom_wait();
  idle_unit = -1;
  rom_pieces[unit] |= idle_pieces;
  unit_changed(unit);
}

/* What is in this slot has to go. */
static void slot_free(u32 slot)
{
  u32 unit = slot_unit[slot], page;
  if (!unit--)
    return;
  page = unit >> 2;
  if (idle_unit == (s32)unit)
    idle_finish();
  if (whole_page(unit)) {                       /* the others stay, but not as a page */
    u32 i;
    map_rom_entry(read, page, NULL, gamepak_size >> 15);
#ifdef HAVE_DYNAREC
    fastmem_rom_page(page, NULL);
#endif
    for (i = page * 4; i < page * 4 + 4; i++)
      unit_changed(i);
  }
  rom_slot[unit] = 0;
  rom_pieces[unit] = 0;
  slot_unit[slot] = 0;
  unit_changed(unit);
#ifdef HAVE_DYNAREC
  fastmem_forget_unit(unit);
#endif
}

static bool slot_stays(u32 slot)                /* page 0, and what the interpreter is running */
{
  u32 page = (slot_unit[slot] - 1) >> 2;
  return slot_unit[slot] && (!page || gamepak_sb_test(page));
}

static void unit_open(u32 unit)
{
  u32 slot;
  do {
    slot = slot_hand;
    slot_hand = (slot_hand + 1) % slots;
  } while (slot_stays(slot));
  slot_free(slot);
  slot_unit[slot] = unit + 1;
  rom_slot[unit] = slot + 1;
  gamepak_page_loads++;
  started[started_in++ % STARTED] = unit;
  if (started_in - started_out > STARTED)
    started_out++;
}

u8 *load_gamepak_page(u32 page)
{
  u32 i, slot;
  u8 *at;

  page %= gamepak_size >> 15;
  if (whole_page(page * 4))
    return whole_page(page * 4);
  for (i = page * 4; i < page * 4 + 4; i++)
    if (rom_slot[i])
      slot_free(rom_slot[i] - 1);
  do {
    slot = (slot_hand + 3 & ~3) % slots;
    slot_hand = (slot + 4) % slots;
  } while (slot_stays(slot) || slot_stays(slot + 1) || slot_stays(slot + 2) || slot_stays(slot + 3));
  for (i = 0; i < 4; i++) {
    slot_free(slot + i);
    slot_unit[slot + i] = page * 4 + i + 1;
    rom_slot[page * 4 + i] = slot + i + 1;
    rom_pieces[page * 4 + i] = ALL_PIECES;
  }
  gamepak_page_loads += 4;
  at = &gamepak_pages[slot << UNIT_SHIFT];
  platform_read_rom(at, page << 15, 0x8000);
  map_rom_entry(read, page, at, gamepak_size >> 15);
#ifdef HAVE_DYNAREC
  fastmem_rom_page(page, at);
#endif
  if (page == 0)                                /* the clock chip's registers are in this one */
    update_gpio_romregs();
  return at;
}

/* At least the next `bytes` from this address (1 or more), as far as they are in this unit. */
u8 *gamepak_range(u32 address, u32 bytes)
{
  u32 unit, piece, last;
  u8 *at = memory_map_read[address >> 15];

  if (at)
    return at;
  unit = unit_of(address);
  if (unit < 4)
    return load_gamepak_page(0);
  piece = (address & (UNIT - 1)) >> PIECE_SHIFT;
  last = MIN((address & (UNIT - 1)) + bytes - 1, UNIT - 1) >> PIECE_SHIFT;
  if (idle_unit == (s32)unit && idle_pieces >> piece & ((2 << (last - piece)) - 1))
    idle_finish();
  if (!rom_slot[unit])
    unit_open(unit);
  at = unit_place(unit);
  while (piece <= last) {
    u32 have = rom_pieces[unit], next = piece + 1;
    if (!(have >> piece & 1)) {
      while (next <= last && !(have >> next & 1))
        next++;
      platform_read_rom(at + piece * PIECE, unit << UNIT_SHIFT | piece * PIECE, (next - piece) * PIECE);
      rom_pieces[unit] = have | ((1 << (next - piece)) - 1) << piece;
      unit_changed(unit);
    }
    piece = next;
  }
  return for_address(at, address, UNIT);
}

/* The same for one address, if that is there already, or NULL. */
u8 *gamepak_peek(u32 address)
{
  u8 *at = memory_map_read[address >> 15];
  if (!at && address >> 24 >= 8 && address >> 24 <= 13) {
    u32 unit = unit_of(address);
    if (rom_pieces[unit] >> ((address & (UNIT - 1)) >> PIECE_SHIFT) & 1)
      at = for_address(unit_place(unit), address, UNIT);
  }
  return at;
}

/* Code is only read to be translated, a little here and a little there. That is no reason to give units to it: unless it is
 * in one that is there anyway, it goes to a small cache of its own. */
#define CODE_LINES 64
static u8 code_lines[CODE_LINES << PIECE_SHIFT] __attribute__((aligned(16)));
static u32 code_line_of[CODE_LINES];            /* the KB of the ROM that is in there, from 1 */
#define kb_of(address) (unit_of(address) * (UNIT / PIECE) + (((address) & (UNIT - 1)) >> PIECE_SHIFT))

const u8 *gamepak_code_there(u32 address)
{
  const u8 *at = gamepak_peek(address);
  if (!at && address >> 24 >= 8 && address >> 24 <= 13) {
    u32 kb = kb_of(address), line = kb % CODE_LINES;
    if (code_line_of[line] == kb + 1)
      at = for_address(&code_lines[line << PIECE_SHIFT], address, PIECE);
  }
  return at;
}
const u8 *gamepak_code(u32 address)
{
  const u8 *at = gamepak_code_there(address);
  if (!at) {
    u32 kb = kb_of(address), line = kb % CODE_LINES;
    if (kb < 0x8000 / PIECE || rom_slot[kb / (UNIT / PIECE)])
      return gamepak_range(address, 1);
    platform_read_rom(&code_lines[line << PIECE_SHIFT], kb << PIECE_SHIFT, PIECE);
    code_line_of[line] = kb + 1;
    at = for_address(&code_lines[line << PIECE_SHIFT], address, PIECE);
  }
  return at;
}

/* The first pieces that are missing between these two, up to 4 KB, start their way. Is nothing missing? */
static bool idle_start(u32 unit, u32 from, u32 last)
{
  u32 have = rom_pieces[unit], n;
  while (from <= last && have >> from & 1)
    from++;
  if (from > last)
    return true;
  for (n = from + 1; n <= last && n != 0x1000 / PIECE && !(have >> n & 1); n++) {}
  if (!rom_slot[unit])
    unit_open(unit);
  idle_unit = unit;
  idle_pieces = ((1 << (n - from)) - 1) << from;
  platform_rom_start(unit_place(unit) + from * PIECE, unit << UNIT_SHIFT | from * PIECE, (n - from) * PIECE);
  return false;
}
static bool idle_busy(void)
{
  if (idle_unit >= 0) {
    if (platform_rom_busy())
      return true;
    idle_finish();
  }
  return false;
}

/* This will be needed soon. It can come while the program goes on, if nothing else is on its way. */
void gamepak_want(u32 address, u32 bytes)
{
  u32 unit = unit_of(address), at = address & (UNIT - 1);
  if (address >> 24 < 8 || address >> 24 > 13 || unit < 4 || rom_pieces[unit] == ALL_PIECES || idle_busy())
    return;
  idle_start(unit, at >> PIECE_SHIFT, MIN(at + bytes - 1, UNIT - 1) >> PIECE_SHIFT);
}

/* To be called while waiting for something: more of the units that are not complete. Does not wait itself. */
void gamepak_idle(void)
{
  if (idle_busy())
    return;
  for (; started_out != started_in; started_out++) {
    u32 unit = started[started_out % STARTED];
    if (rom_slot[unit] && !idle_start(unit, 0, UNIT / PIECE - 1))
      return;
  }
}

void init_gamepak_buffer(u8 *pool, u32 pages)
{
  gamepak_pages = pool;
  gamepak_page_count = MIN(pages, MAX_SLOTS / 4);
}
/* Memory for something else, for good: the last pages of the pool. Only between two frames. NULL: not possible */
u8 *gamepak_take(u32 pages)
{
  u32 slot, first = (gamepak_page_count - pages) * 4;
  if (gamepak_must_swap() ? gamepak_page_count < pages + 40 : (gamepak_size >> 15) + pages > gamepak_page_count)
    return NULL;
  for (slot = first; slot < slots; slot++)
    if (slot_stays(slot))
      return NULL;
  for (slot = first; slot < slots; slot++)
    slot_free(slot);
  gamepak_page_count -= pages;
  if (slot_hand >= slots)
    slot_hand = 0;
  return gamepak_pages + (gamepak_page_count << 15);
}
#undef slots
