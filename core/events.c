/* Event scheduling for the N64 port.
 *
 * gpSP stops the game at both ends of every line and at every sound sample, about 700 times a frame. On the
 * N64 each stop costs some 400 cycles plus an instruction cache full of someone else's code. Here the game
 * runs until something really has to happen: an interrupt, a DMA, a sound FIFO that wants refilling, the
 * start of V-blank, the end of the frame. In between, time is worked out when it is asked for:
 *   - reading VCOUNT, DISPSTAT or a timer computes the value for the current cycle;
 *   - writing a video register first draws the lines that were finished with the old value;
 *   - writing to a timer, a DMA channel or a sound register brings the clock up to date first, and the next
 *     stop is worked out again afterwards.
 * execute_cycles is the distance from the last bookkeeping to the next stop, reg[CYCLES_LEFT] how much of
 * that is left. */
#include "common.h"
#include "state.h"

#ifdef LAZY_EVENTS
#ifdef N64
#include "../n64/gfx.h"
extern int video_busy;          /* n64/sys.h */
void video_poll(void);
#endif

extern timer_type timer[4];

#define LINE_CYCLES  1232
#define DRAW_CYCLES  960

static u32 line;                    /* 0-227 */
static u32 line_pos;                /* cycles since it began... */
static u32 line_lag;                /* ...and the ones video_advance() has not been told about yet, see time_sync_timers() */
static bool hblank_seen;
static u32 lines_done;              /* lines of this frame the renderer has been told about */
static irq_type irq_waiting;

static inline s32 elapsed(void) { return (s32)execute_cycles - (s32)reg[CYCLES_LEFT]; }

/* ---------------------------------------------------------------- video */
#if defined(N64) && defined(HAVE_DYNAREC)
#define code_in(address, bytes) fastmem_code_in(address, bytes)
#define vram_watch()    fastmem_vram_watch()
#else
#define code_in(address, bytes) false
#define vram_watch()
#endif

static void record_lines(u32 upto)
{
  if (lines_done >= upto)
    return;
#ifdef N64
  gfx_lines(lines_done, upto);
#else
  {
    u32 l, keep = read_ioreg(REG_VCOUNT);
    for (l = lines_done; l < upto; l++)
    {
      write_ioreg(REG_VCOUNT, l);
      update_scanline();
    }
    write_ioreg(REG_VCOUNT, keep);
  }
#endif
  vram_watch();
  reg[VRAM_TOUCHED] = reg[PAL_TOUCHED] = reg[OAM_TOUCHED] = 0;
  lines_done = upto;
}

/* ---------------------------------------------------------------- H-blank DMA
 * A DMA channel that writes scroll, window or blending registers after every line does not need a stop at every
 * line: nothing can see when exactly the registers change, except the picture. So these are done 16 lines at a
 * time (or whenever something else needs the video registers), each value still going to its own line. The one
 * thing that differs is a game changing its table less than 16 lines ahead of the beam. A few bytes of RAM will do as a
 * target too: Crystal Advance Redux has such a DMA running while a battle begins. */
enum { HDMA_NONE, HDMA_STRICT, HDMA_BATCH };
static u32 hdma_mode;
static u32 hdma_cost;                   /* cycles that the DMA takes after each line */
static bool hdma_others;                /* it is not only about how layers are turned */
static u32 hdma_words;                  /* not 0: it is only one, and brings so many words from RAM for how layers 2 and 3 are turned */
u32 video_late;                         /* windows, fades and so on may have changed already, but the registers do not show it */
#define HDMA_LINES 16

static u32 look_at_hdma(void)
{
  u32 i, mode = HDMA_NONE, cost = 0, count = 0;
  hdma_others = false;
  hdma_words = 0;
  for (i = 0; i < 4; i++)
  {
    const dma_transfer_type *d = &dma[i];
    u32 bytes, to = d->dest_address & 0x0FFFFFFE;
    if (d->start_type != DMA_START_HBLANK)
      continue;
    bytes = d->length << (d->length_type == DMA_16BIT ? 1 : 2);
#ifdef N64
    if (!d->irq && d->repeat_type != DMA_NO_REPEAT && d->source_direction == DMA_INCREMENT &&
        (d->dest_direction == DMA_RELOAD || (d->dest_direction == DMA_FIXED && bytes <= (d->length_type == DMA_16BIT ? 2 : 4))) &&
        ((to >= 0x04000010 && to + bytes <= 0x04000040) || (to >= 0x04000040 && to + bytes <= 0x04000056) ||
         (to >> 25 == 1 && bytes <= 32 && (to & 0x7FFF) + bytes <= 0x8000 && !code_in(to, bytes))))
    {
      mode = MAX(mode, HDMA_BATCH);
      hdma_others |= to < 0x04000010 || to + bytes > 0x04000040;
      if (!count++ && d->length_type == DMA_32BIT && d->dest_direction == DMA_RELOAD && to == 0x04000020 && d->length >= 4 && d->length <= 8 &&
          !(d->length & 1) && !(d->source_address & 3) && d->source_address >> 25 == 1)
        hdma_words = d->length;
      else
        hdma_words = 0;
      cost += d->length * (def_seq_cycles[d->source_address >> 24 & 15][d->length_type == DMA_16BIT ? 0 : 1] +
                           def_seq_cycles[to >> 24 & 15][d->length_type == DMA_16BIT ? 0 : 1]);
    }
    else
#endif
      mode = HDMA_STRICT;
  }
  if (mode != HDMA_BATCH)
    hdma_words = 0;
  hdma_cost = cost;
  return mode;
}

#ifdef N64
#define rom_line(from, bytes) gamepak_range(from, bytes)
#else
#define rom_line(from, bytes) load_gamepak_page((from) >> 15 & 0x3FF)
#endif

/* One line's worth of a channel that qualifies for batches: straight to the registers. Returns the cycles it takes. */
static u32 hdma_line(dma_transfer_type *d)
{
  u32 from = d->source_address & 0x0FFFFFFF, to = (d->dest_address & 0x3FF) >> 1, n, page = from >> 15;
  u32 target = d->dest_address >> 24 & 15;
  u8 *ram = target == 2 ? ewram : iwram + 0x8000;
  const u8 *block = memory_map_read[page];
  u32 size = d->length_type == DMA_16BIT ? 1 : 2, units = d->length << (size - 1), i;

  if (!block)
    block = rom_line(from, units * 2);
  from &= size == 1 ? ~1u : ~3u;
  /* The usual case for the ground of a race: whole words, all for how layers are turned */
  if (target == 4 && to >= 0x10 && to + units <= 0x20 && !((to | units) & 1) && !(from & 2) && (from & 0x1FFF) + units * 2 <= 0x2000 &&
      d->dest_direction == DMA_RELOAD)
  {
    for (n = 0; n < units; n += 2, from += 4)
    {
      u32 value = address32(block, from & 0x7FFF);
      i = to + n;
      ((u32 *)io_registers)[i >> 1] = value;
      if (i & 4)                                /* where the next line begins */
      {
        u32 layer = i >> 3 & 1;
        if (i & 2) affine_reference_y[layer] = (s32)(value << 4) >> 4;
        else affine_reference_x[layer] = (s32)(value << 4) >> 4;
      }
    }
    video_dirty |= 8;
    units = 0;
  }
  for (n = 0; n < units; n++, from += 2)
  {
    u32 value = address16(block, from & 0x7FFF);
    i = d->dest_direction == DMA_RELOAD ? to + n : to + (n & (size - 1));
    if (target != 4)
      address16(ram, (d->dest_address & (target == 2 ? 0x3FFFE : 0x7FFE)) + (i - to) * 2) = value;
    else if (i < 0x10)
    {
      value &= 0x1FF;
      if (value != (u32)(read_ioreg(i) & 0x1FF)) { write_ioreg(i, value); video_dirty |= 1; }
    }
    else if (i < 0x20)                          /* how a layer is turned */
    {
      write_ioreg(i, value);
      video_dirty |= 8;
      if (i & 4)                                /* where the next line begins */
      {
        u32 layer = i >> 3 & 1, half = i & ~1;
        s32 at = (s32)(read_ioreg32(half) << 4) >> 4;
        if (i & 2) affine_reference_y[layer] = at;
        else affine_reference_x[layer] = at;
      }
    }
    else if (value != read_ioreg(i)) { write_ioreg(i, value); video_dirty |= i == REG_WIN0H || i == REG_WIN1H ? 4 : i == REG_BLDY ? 16 : 2; }
    if ((from & 0x1FFE) == 0x1FFE && n + 1 < units)     /* on to the next 32 KB, or 8 KB from the cartridge */
    {
      page = ((from + 2) & 0x0FFFFFFF) >> 15;
      block = memory_map_read[page];
      if (!block)
        block = rom_line(from + 2, (units - n - 1) * 2);
    }
  }
  d->source_address = from;
  return d->length * (def_seq_cycles[(from >> 24) & 15][size - 1] + def_seq_cycles[target][size - 1]);
}

#ifdef N64
/* n lines from this one on, each with its DMA. Returns the cycles they take. */
static u32 hdma_rows(u32 at, u32 n)
{
  u32 i, cycles = 0, last = at + n;
  if (gfx_skip && n > 1)                        /* nobody will see it: only the last row counts */
  {
    record_lines(last);
    for (i = 0; i < 4; i++)
      if (dma[i].start_type == DMA_START_HBLANK)
      {
        dma[i].source_address += (n - 1) * (dma[i].length << (dma[i].length_type == DMA_16BIT ? 1 : 2));
        cycles += n * hdma_line(&dma[i]);
      }
    video_dirty |= 31;
    return cycles;
  }
  while (at < last)
  {
    record_lines(++at);
    for (i = 0; i < 4; i++)
      if (dma[i].start_type == DMA_START_HBLANK)
        cycles += hdma_line(&dma[i]);
  }
  return cycles;
}

/* The ground of a race track: hdma_words is not 0. What the DMA takes from the game's memory is copied at the next stop, because some games write the table
 * anew close behind the beam. The lines can wait longer, and many at a time take less. */
static u32 hdma_table[160 * 8];
static u32 hdma_taken;                  /* the first line of this frame whose row is not there yet */
static void hdma_take(u32 upto)
{
  dma_transfer_type *d = dma;
  if (hdma_taken >= upto)
    return;
  while (d->start_type != DMA_START_HBLANK && d < dma + 3)
    d++;
  for (; hdma_taken < upto; hdma_taken++)
  {
    u32 from = d->source_address & 0x0FFFFFFF, *to = hdma_table + hdma_taken * hdma_words, i;
    for (i = 0; i < hdma_words; i++, from += 4)
      to[i] = address32(memory_map_read[from >> 15], from & 0x7FFF);
    d->source_address = from;
  }
}
static void hdma_turned(u32 at, u32 last)
{
  const u32 *row;
  u32 i;
  hdma_take(last);
  if (gfx_skip)                         /* nobody will see it: only the last row counts */
  {
    record_lines(last);
    at = last;
  }
  while (1)
  {
    if (at < last)
      record_lines(++at);
    if (last > at + 1 && gfx_rows(at, last, hdma_table + (at - 1) * hdma_words, hdma_words))         /* the DMA after line at-1 makes line at, and so on */
      lines_done = at = last;
    row = hdma_table + (at - 1) * hdma_words;
    for (i = 0; i < hdma_words; i++)
      ((u32 *)io_registers)[REG_BG2PA / 2 + i] = row[i];
    for (i = 0; i < hdma_words >> 2; i++)
    {
      affine_reference_x[i] = (s32)(row[i * 4 + 2] << 4) >> 4;
      affine_reference_y[i] = (s32)(row[i * 4 + 3] << 4) >> 4;
    }
    video_dirty |= 8;
    if (at == last)
      return;
  }
}
#endif

/* ---------------------------------------------------------------- an interrupt after every line
 * Some screens want to be interrupted at the end of every line, to move a layer or change a fade: FireRed's trainer card
 * and about half of its battle transitions. Then the game, the interrupt handler and the code here push each other out of
 * the instruction cache 228 times a frame. So these interrupts are collected, up to 16 lines, and handled one right after
 * the other. For each of them the clock is set to the end of its line; the time they take is added up and passes
 * afterwards. A line is not drawn before the interrupts of the lines above it have been handled. If there is a DMA after
 * every line as well, it waits with them: a line is drawn, then comes its DMA, then its interrupt. */
#if defined(N64) && defined(HAVE_DYNAREC)
#define CALL_LINES 16
#define CALL_TIME  0x4000               /* more than a handler should ever take. Then everything goes on as usual */
static bool calls_on;                   /* they are being collected */
static u32 calls_from;                  /* the first line of this frame that has not had its interrupt */
u32 call_running;                       /* 0, or which one of a row is being handled now, from 1 */
u32 call_pc;                            /* where the game was interrupted */
static u32 calls_time;                  /* what the ones before have taken */
static u32 calls_line, calls_pos;       /* what the clock really says */
static u32 calls_debt;                  /* the time of calls that have been left out, and that has not passed yet */
static bool calls_dma;                  /* the DMA waits with them, or (calls_on is false) until the next stop or until somebody wants to know */
static u32 hdma_from;                   /* then: the first line of this frame that has not had its DMA */

/* Lines and their DMA up to, but without, this one. Returns the cycles it takes. */
static u32 hdma_lines(u32 upto)
{
  u32 from = hdma_from;
  if (from >= upto)
    return 0;
  hdma_from = upto;
  if (hdma_words)
  {
    hdma_turned(from, upto);
    return (upto - from) * hdma_cost;
  }
  return hdma_rows(from, upto - from);
}
/* Before the settings of such a DMA change. The clock is up to date. */
void hdma_change(void)
{
  if (calls_dma)
    hdma_lines(line >= 160 ? 160 : line + (hblank_seen || call_running));
}

#include "dry_run.c"

static u32 calls_last(void)             /* the line that completes a row */
{
  return calls_from < 160 ? MIN(calls_from | (CALL_LINES - 1), 159) : MIN(calls_from | (CALL_LINES - 1), 227);
}
static bool calls_ready(void)
{
  return !(reg[REG_CPSR] & 0x80) && read_ioreg(REG_IME) && read_ioreg(REG_IE) & IRQ_HBLANK && reg[CPU_HALT_STATE] != CPU_DMA;
}
static void show_beam(void)
{
  u32 dispstat = read_ioreg(REG_DISPSTAT) & ~7;
  write_ioreg(REG_VCOUNT, line);
  write_ioreg(REG_DISPSTAT, dispstat | (line >= 160) | hblank_seen << 1 | (line == dispstat >> 8) << 2);
}
static void calls_begin(u32 late)
{
  calls_line = line;
  calls_pos = line_pos;
  calls_time = late;
  call_pc = reg[REG_PC];
  call_running = 1;
  line = calls_from;
  line_pos = DRAW_CYCLES;
  if (calls_dma && line < 160)
    calls_time += hdma_lines(line + 1);
  show_beam();
  execute_cycles = reg[CYCLES_LEFT] = CALL_TIME;
  flag_interrupt(IRQ_HBLANK);
  check_and_raise_interrupts();
}
static void calls_end(void)
{
  jump_guests_leave();
  calls_from = MIN(line + 1, 228);
  line = calls_line;
  line_pos = calls_pos;
  call_running = 0;
  show_beam();
}
static u32 next_event(void);
/* A handler has returned (execute_spsr_restore_body). On to the next line, or back to the game. */
void line_call_done(void)
{
  bool more;
  if (read_ioreg(REG_IF) & read_ioreg(REG_IE) & IRQ_HBLANK)
    return;                             /* it was another interrupt, and this one comes now */
  calls_time += execute_cycles - reg[CYCLES_LEFT];
  more = line + 1 < calls_line + hblank_seen && read_ioreg(REG_DISPSTAT) & 0x10 && calls_ready();
  if (more && (call_idle || dry_tries) && calls_idle()) /* all the others would do nothing */
  {
    u32 rest = calls_line + hblank_seen - 1 - line;
    calls_time += rest * call_cost;
    line += rest;
    if (calls_dma)
      calls_time += hdma_lines(MIN(line + 1, 160));
    more = false;
  }
  if (!more)
  {
    calls_end();
    execute_cycles = next_event();
    reg[CYCLES_LEFT] = execute_cycles - calls_time;
    return;
  }
  line++;
  line_pos = DRAW_CYCLES;
  call_running++;
  if (calls_dma && line < 160)
    calls_time += hdma_lines(line + 1);
  show_beam();
  execute_cycles = reg[CYCLES_LEFT] = CALL_TIME;
  write_ioreg(REG_IF, read_ioreg(REG_IF) | IRQ_HBLANK);
}
#else
#define calls_on     false
#define calls_dma    false
#define call_idle    false
#define hdma_lines(upto) 0
void hdma_change(void) {}
#define call_running 0
#define calls_from   228
#endif

/* Before a video register changes: the lines up to here used the old value. */
void video_catch_up(void)
{
  u32 pos, l;
  if (lines_done >= 160 || line >= 160)
    return;
  pos = line_pos + line_lag + elapsed();
  l = line;
  if (pos >= LINE_CYCLES)
  {
    l += pos / LINE_CYCLES;
    pos %= LINE_CYCLES;
  }
  if (pos >= DRAW_CYCLES)
    l++;
  if (calls_on && !call_running && !call_idle)
    l = MIN(l, calls_from + 1);
  l = MIN(l, 160);
  if (calls_dma && !call_running)
    hdma_lines(l);
  record_lines(l);
}

void video_first_write(u32 flag)
{
  video_catch_up();
#ifdef N64
  if (flag == VRAM_TOUCHED)
    gfx_release();                /* the RDP reads tiles from here */
#endif
  if (flag == PAL_TOUCHED)
    reg[PAL_UPDATED] = 1;
  if (flag == OAM_TOUCHED)
    reg[OAM_UPDATED] = 1;
  reg[flag] = 1;
}

bool video_unseen_write(u32 at, u32 bytes)
{
  if (reg[VRAM_TOUCHED])
    return true;                /* somebody has taken care of that */
#ifdef N64
  if (line >= 160)
    return false;
  video_catch_up();
  return gfx_unseen(at, bytes);
#else
  return false;
#endif
}

static u32 next_video_event(void)
{
  u32 dispstat = read_ioreg(REG_DISPSTAT);
  u32 target = line < 160 ? 160 : 228, d;

  if (dispstat & 0x20)              /* V-count interrupt */
  {
    u32 match = dispstat >> 8;
    if (match > line && match < target)
      target = match;
  }
  d = (target - line) * LINE_CYCLES - line_pos;
  hdma_mode = look_at_hdma();
#ifdef CALL_LINES
  {
    bool on = dispstat & 0x10 && read_ioreg(REG_IE) & IRQ_HBLANK &&
              hdma_mode != HDMA_STRICT, late = hdma_mode == HDMA_BATCH;
    if (on && !calls_on)
      calls_from = line + hblank_seen;
    if (late && !calls_dma)
      hdma_from = hdma_taken = line >= 160 ? 160 : line + hblank_seen;
    else if (calls_dma && (!late || on != calls_on))
      hdma_change();
    calls_on = on;
    calls_dma = late;
    video_late = on || (late && hdma_others);
    if (on)
    {
      s32 h = (s32)(calls_last() - line) * LINE_CYCLES + DRAW_CYCLES - (s32)line_pos;
      if (calls_from < 228)
        d = MIN(d, h > 0 ? (u32)h : 256);       /* not possible when they were due: soon */
      return d;
    }
  }
#endif
  /* The flag of an interrupt that nobody wants: once it is there, nothing changes any more (Mario Kart) */
  if ((dispstat & 0x10 && (read_ioreg(REG_IE) & IRQ_HBLANK || !(read_ioreg(REG_IF) & IRQ_HBLANK))) || (line < 160 && hdma_mode == HDMA_STRICT))
  {
    u32 h = (hblank_seen ? LINE_CYCLES : 0) + DRAW_CYCLES - line_pos;
    d = MIN(d, h);
  }
  else if (line < 160 && hdma_mode == HDMA_BATCH)
  {
    u32 h = ((line / HDMA_LINES + 1) * HDMA_LINES - line) * LINE_CYCLES - line_pos;
    d = MIN(d, h);
  }
  return d;
}

/* Returns true at the end of a frame. */
static bool video_advance(u32 cycles, int *dma_cycles)
{
  bool frame = false;
  u32 i, dispstat = read_ioreg(REG_DISPSTAT);

  line_pos += cycles + line_lag;
  line_lag = 0;
  while (1)
  {
    if (!hblank_seen && line_pos >= DRAW_CYCLES)
    {
      hblank_seen = true;
      dispstat |= 0x02;
      if (line < 160 && hdma_mode && !calls_dma)
      {
        write_ioreg(REG_VCOUNT, line);
        {
          record_lines(line + 1);
          for (i = 0; i < 4; i++)
            if (dma[i].start_type == DMA_START_HBLANK)
              dma_transfer(i, dma_cycles);
        }
      }
      else if (line < 160 && calls_dma && !calls_on)
        *dma_cycles += hdma_cost;
      if (dispstat & 0x10 && !calls_on)
        irq_waiting |= IRQ_HBLANK;
    }
    if (line_pos < LINE_CYCLES)
      break;

    line_pos -= LINE_CYCLES;
    hblank_seen = false;
    dispstat &= ~0x02;
    line++;
#ifdef CALL_LINES
    if (calls_on && ((line == 160 && calls_from < 160) || line == 228))
    {
      if (calls_from < line)            /* they were not possible, and now it is too late */
        irq_waiting |= IRQ_HBLANK;
      calls_from = line == 228 ? 0 : line;
    }
#endif
    if (line == 160)
    {
      if (calls_dma)
      {
        u32 took = hdma_lines(160);
        if (calls_on)
          *dma_cycles += took;
      }
      record_lines(160);
      dispstat |= 0x01;
      write_ioreg(REG_VCOUNT, line);
      video_reload_counters();
      if (dispstat & 0x08)
        irq_waiting |= IRQ_VBLANK;
      for (i = 0; i < 4; i++)
        if (dma[i].start_type == DMA_START_VBLANK)
          dma_transfer(i, dma_cycles);
    }
    else if (line == 228)
    {
      line = 0;
      lines_done = 0;
#ifdef CALL_LINES
      hdma_from = hdma_taken = 0;
      dry_new_frame();
#endif
      dispstat &= ~0x01;
      if (cheat_master_hook == ~0U)
        process_cheats();
      frame = true;
      frame_counter++;
    }

    if (line == (dispstat >> 8))
    {
      dispstat |= 0x04;
      if (dispstat & 0x20)
        irq_waiting |= IRQ_VCOUNT;
    }
    else
      dispstat &= ~0x04;
  }
  /* Not any later: some games write the table anew close behind the beam (the title of Yoshi's Island) */
  if (line < 160 && calls_dma && !calls_on)
  {
    if (hdma_words && hdma_from >= (line & ~(HDMA_LINES - 1)))
      hdma_take(line + hblank_seen);
    else
      hdma_lines(line + hblank_seen);
  }
  write_ioreg(REG_VCOUNT, line);
  write_ioreg(REG_DISPSTAT, (read_ioreg(REG_DISPSTAT) & ~7) | (dispstat & 7));
  if (line < 160)           /* the beam moved on: watch for changes again */
  {
    vram_watch();
    reg[VRAM_TOUCHED] = reg[PAL_TOUCHED] = reg[OAM_TOUCHED] = 0;
  }
  return frame;
}

/* ---------------------------------------------------------------- timers */
/* When the next stop is due for each reason, in cpu_ticks. Worked out again when that moment has come, or when a register
 * has been written that has to do with it. */
enum { STALE_VIDEO = 1, STALE_TIMERS = 2, STALE_SOUND = 4 };
static u32 video_at, timer_at, sound_at, stale;

/* Takes n off a timer; returns how often it ran over. */
static inline u32 timer_take(timer_type *t, u32 n)
{
  s32 period;
  u32 over = 1;

  t->count -= n;
  if (t->count > 0)
    return 0;
  period = t->reload << t->prescale;
  t->count += period;
  if (t->count <= 0)
  {
    u32 more = (u32)(-t->count) / period + 1;
    t->count += more * period;
    over += more;
  }
  return over;
}

static unsigned timers_advance(u32 cycles)
{
  unsigned i, dma_cycles = 0;
  u32 carry = 0;

  for (i = 0; i < 4; i++)
  {
    timer_type *t = &timer[i];
    u32 n;

    if (t->status == TIMER_PRESCALE)
      n = timer_take(t, cycles);
    else if (t->status == TIMER_CASCADE && carry)
      n = timer_take(t, carry);
    else
      n = 0;
    carry = n;
    if (!n)
      continue;
    if (t->irq)
      irq_waiting |= (IRQ_TIMER0 << i);
    if (i < 2)
    {
      u32 channels = t->direct_sound_channels;
#ifdef FAST_SOUND
      u32 before = dma_cycles;
      if (channels & 0x01)
        dma_cycles += sound_run(t->frequency_step, 0, n);
      if (channels & 0x02)
        dma_cycles += sound_run(t->frequency_step, 1, n);
      if (dma_cycles != before)
        stale |= STALE_SOUND;
#else
      stale |= STALE_SOUND;
      for (; channels && n; n--)
      {
        if (channels & 0x01)
          dma_cycles += sound_timer(t->frequency_step, 0);
        if (channels & 0x02)
          dma_cycles += sound_timer(t->frequency_step, 1);
      }
#endif
    }
  }
  return dma_cycles;
}

/* When a DMA channel does nothing but put 16 more bytes into a FIFO each time, nobody can tell when exactly that happens as
 * long as the game leaves those bytes alone. The sound driver that nearly all commercial games share does: it always
 * works on what is played in the next frame. It can be told by the number it keeps at the start of its data, whose
 * address is at 0x03007FF0. With it, these refills need no stops of their own. They happen when there is one anyway, or when
 * the game touches a timer, DMA or sound register. */
#define FIFO_REFILLS 16
static bool usual_sound_driver(void)
{
  u32 at = address32(iwram + 0x8000, 0x7FF0);
  return at >> 25 == 1 && address32(memory_map_read[at >> 15], at & 0x7FFC) - 0x68736D53 <= 10;
}

/* Samples until this channel's FIFO asks for more (see the end of sound_timer). */
static u32 fifo_samples(u32 channel)
{
  const direct_sound_struct *ds = &direct_sound_channel[channel];
  const dma_transfer_type *d = dma[1].direct_sound_channel == channel ? &dma[1] : &dma[2];
  u32 level = (ds->fifo_top - ds->fifo_base) & 31, n = level == 0 ? 16 : level > 16 ? level - 16 : 1;
  if (d->direct_sound_channel != channel || d->start_type != DMA_START_SPECIAL)
    return 16 * FIFO_REFILLS;                   /* nobody fills it again */
  if (d->direct_sound_channel == channel && d->start_type == DMA_START_SPECIAL && !d->irq && d->repeat_type != DMA_NO_REPEAT &&
      dma[1].direct_sound_channel != dma[2].direct_sound_channel && usual_sound_driver())
    n += 16 * (FIFO_REFILLS - 1);
  return n;
}

#define NEVER 0x3FFFFFFF
static u32 next_sound_event(void)
{
  u32 i, best = NEVER;
  for (i = 0; i < 2; i++)
  {
    const timer_type *t = &timer[i];
    if (t->status == TIMER_PRESCALE && t->direct_sound_channels)
    {
      u32 n = 16 * FIFO_REFILLS;
      if (t->direct_sound_channels & 0x01)
        n = MIN(n, fifo_samples(0));
      if (t->direct_sound_channels & 0x02)
        n = MIN(n, fifo_samples(1));
      best = MIN(best, t->count + (n - 1) * (t->reload << t->prescale));
    }
  }
  return best;
}

static u32 next_timer_event(void)
{
  u32 i, best = NEVER;

  for (i = 0; i < 4; i++)
  {
    const timer_type *t = &timer[i];
    u32 period;
    if (t->status != TIMER_PRESCALE)
      continue;
    period = t->reload << t->prescale;
    if (t->irq)
      best = MIN(best, (u32)t->count);
    if (i < 3 && timer[i + 1].status == TIMER_CASCADE)
    {
      const timer_type *next = &timer[i + 1];
      if (next->irq || (i == 0 && next->direct_sound_channels) || (i < 2 && timer[i + 2].status == TIMER_CASCADE))
      {
        u32 n = MIN((u32)next->count, 8);
        best = MIN(best, t->count + (n - 1) * period);
      }
    }
  }
  return best;
}

/* ---------------------------------------------------------------- the clock */
static u32 next_event(void)
{
  u32 now = cpu_ticks, next, d;
  if (stale & STALE_VIDEO || (s32)(video_at - now) <= 0)
    video_at = now + next_video_event();
  if (stale & STALE_TIMERS || (s32)(timer_at - now) <= 0)
    timer_at = now + next_timer_event();
  if (stale & STALE_SOUND || (s32)(sound_at - now) <= 0)
    sound_at = now + next_sound_event();
  stale = 0;
  next = serial_next_event();
  d = video_at - now;
  next = MIN(next, d);
  d = timer_at - now;
  next = MIN(next, d);
  d = sound_at - now;
  return MIN(next, d);
}

/* Bring everything up to the current cycle. Whatever is due at the next stop still waits for it. */
void time_sync(void)
{
  s32 e = elapsed();
  int unused = 0;

  if (call_running)                     /* the clock stands still for a moment */
    return;
  if (e >= (s32)execute_cycles)
    e = execute_cycles - 1;
  if (e < 0)
    e = 0;
  if (e + line_lag == 0)
    return;
  execute_cycles -= e;
  cpu_ticks += e;
  timers_advance(e);
  update_serial(e);
  video_advance(e, &unused);
}

/* The same without the video part, which makes up for it later. */
void time_sync_timers(void)
{
  s32 e = elapsed();
  if (call_running)
    return;
  if (e >= (s32)execute_cycles)
    e = execute_cycles - 1;
  if (e <= 0)
    return;
  execute_cycles -= e;
  cpu_ticks += e;
  line_lag += e;
  timers_advance(e);
  update_serial(e);
}

/* After a change that may bring the next stop forward (or put it off). Call time_sync() before the change.
 * what: STALE_... */
void time_reschedule(u32 what)
{
  s32 late = elapsed();
  stale |= what;
  if (call_running)
    return;
  execute_cycles = next_event();
  reg[CYCLES_LEFT] = execute_cycles - late;
}

/* Timers 2 and 3 have nothing to do with sound. Games start and stop one of them for every byte that they write to a flash
 * chip, so here is a way without looking at everything else that is going on. Their counts are as of the last time the
 * clock was brought up to date, which was elapsed() cycles ago. Returns false if it takes the long way after all. */
bool time_write_timer(u32 ioreg, u32 value)
{
  u32 n = (ioreg - REG_TM0D) >> 1, due;
  timer_type *t = &timer[n];
  s32 e = MIN(elapsed(), (s32)execute_cycles - 1);

  if (n < 2 || call_running || (n == 2 && timer[3].status == TIMER_CASCADE) || t->status == TIMER_CASCADE)
    return false;
  if (!(ioreg & 1))                     /* where it starts the next time it runs over */
  {
    if (t->status != TIMER_INACTIVE && e >= t->count)
      return false;
    t->reload = 0x10000 - (value & 0xFFFF);
    return true;
  }
  if (t->status == TIMER_INACTIVE)
  {
    if (value & 0x80)                   /* go */
    {
      static const u8 shift[4] = { 0, 6, 8, 10 };
      due = MAX(e, 0) + (t->reload << shift[value & 3]);
      if (value & 4 || due < execute_cycles)
        return false;
      t->status = TIMER_PRESCALE;
      t->prescale = shift[value & 3];
      t->irq = value >> 6 & 1;
      t->count = due;
      write_ioreg(REG_TMXD(n), (u32)-t->reload);
      stale |= STALE_TIMERS;            /* it is not the next one, but may be the one after that */
    }
  }
  else if (!(value & 0x80))             /* stop */
  {
    if (e >= t->count)
      return false;
    t->status = TIMER_INACTIVE;
    stale |= STALE_TIMERS;
  }
  write_ioreg(ioreg, value);
  return true;
}

/* A timer, VCOUNT or DISPSTAT is about to be read: put the current value in the register. */
void time_read(u32 ioreg)
{
  static u32 poll_pc, poll_ticks, polls;

  if (ioreg == REG_DISPSTAT || ioreg == REG_VCOUNT)
  {
    if (call_running)                   /* show_beam() has put them there */
      return;
    u32 dispstat = read_ioreg(REG_DISPSTAT);
    u32 now = cpu_ticks + elapsed(), pos = line_pos + line_lag + elapsed(), l = line, target = l < 160 ? 160 : 228;

    if (pos >= LINE_CYCLES)
    {
      l += pos / LINE_CYCLES;
      pos %= LINE_CYCLES;
    }
    if (l >= target)                /* the V-blank or new frame is due but has not been dealt with */
    {
      l = target - 1;
      pos = LINE_CYCLES - 1;
    }
    dispstat &= ~0x06;
    if (pos >= DRAW_CYCLES)
      dispstat |= 0x02;
    if (l == (dispstat >> 8))
      dispstat |= 0x04;
    write_ioreg(REG_VCOUNT, l);
    write_ioreg(REG_DISPSTAT, dispstat);

    /* A loop that does nothing but wait for the beam: jump to where the answer changes. */
    if (reg[REG_PC] == poll_pc && now - poll_ticks < 64)
    {
      if (++polls > 6)
      {
        u32 d = (pos < DRAW_CYCLES ? DRAW_CYCLES : LINE_CYCLES) - pos;
        s32 left = (s32)reg[CYCLES_LEFT];
        reg[CYCLES_LEFT] = left - (s32)MIN(d, (u32)MAX(left, 0));
        now = cpu_ticks + elapsed();
      }
    }
    else
      polls = 0;
    poll_pc = reg[REG_PC];
    poll_ticks = now;
  }
  else
  {
    u32 i = (ioreg - REG_TM0D) >> 1;
    s32 count = timer[i].count;
    if (timer[i].status == TIMER_CASCADE)
      time_sync();
    else if (timer[i].status == TIMER_PRESCALE)
    {
      s32 period = timer[i].reload << timer[i].prescale;
      count -= elapsed();
      if (count <= 0)
        count += ((u32)(-count) / period + 1) * period;
    }
    else
      return;
    if (timer[i].status == TIMER_CASCADE)
      count = timer[i].count;
    write_ioreg(REG_TMXD(i), -(count >> timer[i].prescale));

    /* The same with a slow timer: games with the library for the wireless adapter look for one like that, 30 times 2 ms */
    if (timer[i].status == TIMER_PRESCALE && timer[i].prescale)
    {
      u32 now = cpu_ticks + elapsed();
      if (reg[REG_PC] == poll_pc && now - poll_ticks < 64)
      {
        if (++polls > 6)
        {
          u32 d = (count & ((1 << timer[i].prescale) - 1)) + 1;
          s32 left = (s32)reg[CYCLES_LEFT];
          reg[CYCLES_LEFT] = left - (s32)MIN(d, (u32)MAX(left, 0));
          now = cpu_ticks + elapsed();
        }
      }
      else
        polls = 0;
      poll_pc = reg[REG_PC];
      poll_ticks = now;
    }
  }
}

void init_events(void)
{
  line = line_pos = line_lag = lines_done = 0;
  stale = STALE_VIDEO | STALE_TIMERS | STALE_SOUND;
  hblank_seen = false;
  irq_waiting = IRQ_NONE;
  execute_cycles = next_event();
  reg[CYCLES_LEFT] = execute_cycles;
}

/* For save states */
const state_part state_events[] =
{
  STATE("line", line), STATE("linepos", line_pos), STATE("linelag", line_lag), STATE("hblank", hblank_seen), STATE("drawn", lines_done),
  STATE("irqs", irq_waiting), STATE("hdma", hdma_mode), STATE("hdmaln", hdma_from),
  STATE("callson", calls_on), STATE("callsln", calls_from), STATE("callrun", call_running), STATE("callpc", call_pc), STATE("calltim", calls_time),
  STATE("callat", calls_line), STATE("callpos", calls_pos), STATE("calldbt", calls_debt), STATE("calldma", calls_dma),
  STATE("vidat", video_at), STATE("timat", timer_at), STATE("sndat", sound_at), STATE("stale", stale),
  STATE("timers", timer), STATE_END
};

#ifdef TRACE_EVENTS
u32 trace_log[8192], trace_count;
#endif

u32 function_cc update_gba(int remaining_cycles)
{
  u32 changed_pc = 0;
  u32 frame_complete = 0;
  int dma_cycles, sound_cycles;

#ifdef N64
  if (video_busy)
    video_poll();
#endif

#ifdef TRACE_EVENTS             /* make TRACE=1, tests/hostbuild.sh: to find where two runs part */
  extern u32 trace_log[8192], trace_count;
  if (frame_counter >= TRACE_EVENTS && trace_count < 8190)
  {
    trace_log[trace_count++] = cpu_ticks + execute_cycles - remaining_cycles;
    trace_log[trace_count++] = reg[REG_PC];
  }
#endif

  do
  {
    unsigned completed_cycles = execute_cycles - remaining_cycles;
#ifdef CALL_LINES
    unsigned late = 0;
    bool calls = false;
    if (call_running)                   /* a handler that takes ages or waits for something */
    {
      completed_cycles += calls_time;
      calls_end();
    }
    if (calls_on && calls_from < 228 && calls_ready())
    {
      s32 to = (s32)(calls_last() - line) * LINE_CYCLES + DRAW_CYCLES - (s32)(line_pos + line_lag);
      if ((s32)completed_cycles >= to && calls_useless())
      {
        u32 end = calls_last() + 1, time = calls_dma ? hdma_lines(MIN(end, 160)) : 0;
        if (reg[CPU_HALT_STATE] == CPU_ACTIVE)
          calls_debt += time + (end - calls_from) * call_cost;
        calls_from = end;
      }
      else if ((s32)completed_cycles >= to)
      {
        u32 end = calls_last() + 1, time = calls_do(end);
        if (reg[CPU_HALT_STATE] == CPU_ACTIVE)
          calls_debt += time;
        calls = calls_from < end;
      }
      if (calls)
      {
        to = MAX(to, 0);
        late = completed_cycles - to;   /* this comes after them */
        completed_cycles = to;
      }
    }
#endif
    execute_cycles = 0;
    reg[CYCLES_LEFT] = 0;
    remaining_cycles = 0;
    cpu_ticks += completed_cycles;

    dma_cycles = 0;
    sound_cycles = timers_advance(completed_cycles);
    if (update_serial(completed_cycles))
      irq_waiting |= IRQ_SERIAL;
    if (video_advance(completed_cycles, &dma_cycles))
    {
      render_gbc_sound();
      frame_complete = 0x80000000;
    }

    if (irq_waiting)
    {
      irq_type raised = irq_waiting;
      irq_waiting = IRQ_NONE;
      flag_interrupt(raised);
    }
#ifdef CALL_LINES
    if (calls && !frame_complete)
    {
      calls_begin(late);
      return CALL_TIME | 0x40000000;
    }
#endif
    if (check_and_raise_interrupts())
      changed_pc = 0x40000000;

    execute_cycles = next_event();

    // If we are paused due to a DMA, cap the number of cyles to that amount.
    if (reg[CPU_HALT_STATE] == CPU_DMA)
    {
      u32 dma_cyc = reg[REG_SLEEP_CYCLES];
      // The first iteration is marked by bit 31 set, just do nothing now.
      if (dma_cyc & 0x80000000)
        dma_cyc &= 0x7FFFFFFF;  // Start counting DMA cycles from now on.
      else
        dma_cyc -= MIN(dma_cyc, completed_cycles);  // Account DMA cycles.

      reg[REG_SLEEP_CYCLES] = dma_cyc;
      if (!dma_cyc)
        reg[CPU_HALT_STATE] = CPU_ACTIVE;   // DMA finished, resume execution.
      else
        execute_cycles = MIN(execute_cycles, dma_cyc);  // Continue sleeping.
    }
  } while (reg[CPU_HALT_STATE] != CPU_ACTIVE && !frame_complete);

  // We voluntarily limit this. It is not accurate but it would be much harder.
  dma_cycles = MIN(hdma_mode == HDMA_BATCH ? 64 * 4 : 64, dma_cycles) + MIN(64 * FIFO_REFILLS, sound_cycles);
  dma_cycles = MIN((int)execute_cycles, dma_cycles);
#ifdef CALL_LINES
  if (calls_debt)
  {
    u32 now = MIN(calls_debt, execute_cycles - dma_cycles);
    calls_debt -= now;
    dma_cycles += now;
  }
#endif
  reg[CYCLES_LEFT] = execute_cycles - dma_cycles;
  return (execute_cycles - dma_cycles) | changed_pc | frame_complete;
}
#endif
