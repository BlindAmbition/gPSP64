/* Save states, see state.h. Only between two frames: then nothing of the game is in the processor's registers, and everything the sound and the clock
 * count with is a number that means the same when it comes back.
 * Not in there: the game's own save (that stays as it is in the cartridge), the real time clock's time, and translated code. */
#include "common.h"
#include "state.h"

extern s32 affine_reference_x[2], affine_reference_y[2];
void dry_forget(void);                  /* dry_run.c */
void memory_state_loaded(void);         /* gba_memory.c */

const state_part state_cpu[] =
{
  { "regs", reg, 25 * 4 },              /* r0 to r15, cpsr, mode, halted, bus value, flags, sleeping */
  STATE("toevent", reg[CYCLES_LEFT]),
  STATE("spsr", spsr), STATE("banks", reg_mode),
  STATE("ticks", cpu_ticks), STATE("cycles", execute_cycles),
  STATE_END
};
const state_part state_video[] = { STATE("turnx", affine_reference_x), STATE("turny", affine_reference_y), STATE_END };

static const state_part *const tables[] = { state_cpu, state_events, state_memory, state_sound, state_serial, state_video };
#define TABLES ((int)(sizeof(tables) / sizeof(*tables)))

static void put32(u8 *p, u32 v) { memcpy(p, &v, 4); }
static u32 get32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }

u32 state_pack(u8 *to)
{
  u8 *p = to;
  int t;
  for (t = 0; t < TABLES; t++)
  {
    const state_part *s;
    for (s = tables[t]; s->bytes; s++)
    {
      memcpy(p, s->name, 8);
      put32(p + 8, s->bytes);
      memcpy(p + 12, s->at, s->bytes);
      p += 12 + ((s->bytes + 3) & ~3);
    }
  }
  return p - to;
}

static const u8 *find(const u8 *p, u32 bytes, const state_part *s)
{
  const u8 *end = p + bytes;
  while (p + 12 <= end)
  {
    u32 n = get32(p + 8);
    if (n > (u32)(end - p - 12))
      break;
    if (!memcmp(p, s->name, 8))
      return n == s->bytes ? p + 12 : NULL;
    p += 12 + ((n + 3) & ~3);
  }
  return NULL;
}

int state_fits(const u8 *from, u32 bytes)
{
  int t;
  for (t = 0; t < TABLES; t++)
  {
    const state_part *s;
    for (s = tables[t]; s->bytes; s++)
      if (!find(from, bytes, s))
        return 0;
  }
  return 1;
}

void state_unpack(const u8 *from, u32 bytes)
{
  int t;
  for (t = 0; t < TABLES; t++)
  {
    const state_part *s;
    for (s = tables[t]; s->bytes; s++)
    {
      const u8 *p = find(from, bytes, s);
      if (p)
        memcpy(s->at, p, s->bytes);
    }
  }
}

void state_loaded(void)
{
  memory_state_loaded();
  dry_forget();
#ifdef HAVE_DYNAREC
  if (dynarec_enable)
  {
    jump_guests_leave();
    flush_translation_cache_ram();
  }
#endif
#ifdef N64
  fastmem_vram_watch();
#endif
  reg[OAM_UPDATED] = reg[PAL_UPDATED] = 1;
  reg[PAL_NOTES] = 99;
  reg[VRAM_DIRTY] = 0x3F;
  reg[VRAM_TOUCHED] = reg[PAL_TOUCHED] = reg[OAM_TOUCHED] = 0;
}
