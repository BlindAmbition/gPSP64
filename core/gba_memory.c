/* gameplaySP
 *
 * Copyright (C) 2006 Exophase <exophase@gmail.com>
 * Changed for gPSP64 by BlindAmbition, December 2026 and January 2027: see docs/how-it-works.md
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include "common.h"
#include "state.h"
#include "platform.h"

/* Sound */
#define gbc_sound_tone_control_low(channel, regn)                             \
{                                                                             \
  render_gbc_sound();                                                         \
  u32 initial_volume = (value >> 12) & 0x0F;                                  \
  u32 envelope_ticks = ((value >> 8) & 0x07) * 4;                             \
  gbc_sound_channel[channel].length_ticks = 64 - (value & 0x3F);              \
  gbc_sound_channel[channel].sample_table_idx = ((value >> 6) & 0x03);        \
  gbc_sound_channel[channel].envelope_direction = (value >> 11) & 0x01;       \
  gbc_sound_channel[channel].envelope_initial_volume = initial_volume;        \
  gbc_sound_channel[channel].envelope_volume = initial_volume;                \
  gbc_sound_channel[channel].envelope_initial_ticks = envelope_ticks;         \
  gbc_sound_channel[channel].envelope_ticks = envelope_ticks;                 \
  gbc_sound_channel[channel].envelope_status = (envelope_ticks != 0);         \
  gbc_sound_channel[channel].envelope_volume = initial_volume;                \
  write_ioreg(regn, value);                                                   \
}                                                                             \

#define gbc_sound_tone_control_high(channel, regn)                            \
{                                                                             \
  render_gbc_sound();                                                         \
  u32 rate = value & 0x7FF;                                                   \
  gbc_sound_channel[channel].rate = rate;                                     \
  gbc_sound_channel[channel].frequency_step = psg_tone_step(rate);            \
  gbc_sound_channel[channel].length_status = (value >> 14) & 0x01;            \
  if(value & 0x8000)                                                          \
  {                                                                           \
    gbc_sound_channel[channel].active_flag = 1;                               \
    if(gbc_sound_channel[channel].length_ticks == 0)                          \
      gbc_sound_channel[channel].length_ticks = 64;                           \
    gbc_sound_channel[channel].sweep_ticks =                                  \
     gbc_sound_channel[channel].sweep_initial_ticks;                          \
    gbc_sound_channel[channel].sample_index -= (fixed16_16)(65536u / 12u);    \
    gbc_sound_channel[channel].envelope_ticks =                               \
     gbc_sound_channel[channel].envelope_initial_ticks;                       \
    gbc_sound_channel[channel].envelope_volume =                              \
     gbc_sound_channel[channel].envelope_initial_volume;                      \
  }                                                                           \
                                                                              \
  write_ioreg(regn, value & 0x47FF);                                          \
}                                                                             \

#define gbc_sound_tone_control_sweep()                                        \
{                                                                             \
  render_gbc_sound();                                                         \
  value &= 0x007F;                                                            \
  u32 sweep_ticks = ((value >> 4) & 0x07) * 2;                                \
  gbc_sound_channel[0].sweep_shift = value & 0x07;                            \
  gbc_sound_channel[0].sweep_direction = (value >> 3) & 0x01;                 \
  gbc_sound_channel[0].sweep_status = (value != 8);                           \
  gbc_sound_channel[0].sweep_ticks = sweep_ticks;                             \
  gbc_sound_channel[0].sweep_initial_ticks = sweep_ticks;                     \
  write_ioreg(REG_SOUND1CNT_L, value);                                        \
}                                                                             \

/* The wave memory has two banks. The program always sees the one that is not selected for playing: Nintendo's sound
 * library selects bank 1, writes the wave (to bank 0), then selects bank 0 and plays it. */
static void gbc_sound_wave_write(u32 at, u32 value)     /* at: 0 to 7, which halfword */
{
  s8 *to = wave_samples + (gbc_sound_channel[2].wave_bank ? 0 : 32) + at * 4;
  to[0] = (s32)(value >> 4 & 15) - 8;
  to[1] = (s32)(value & 15) - 8;
  to[2] = (s32)(value >> 12 & 15) - 8;
  to[3] = (s32)(value >> 8 & 15) - 8;
}
static void gbc_sound_wave_show(void)                   /* the other bank has come into view */
{
  const s8 *from = wave_samples + (gbc_sound_channel[2].wave_bank ? 0 : 32);
  u32 i;
  for (i = 0; i < 8; i++, from += 4)
    write_ioreg(REG_SOUNDWAVE_0 + i, (from[0] + 8) << 4 | (from[1] + 8) | (from[2] + 8) << 12 | (from[3] + 8) << 8);
}

#define gbc_sound_wave_control()                                              \
{                                                                             \
  u32 bank_was = gbc_sound_channel[2].wave_bank;                              \
  render_gbc_sound();                                                         \
  gbc_sound_channel[2].wave_type = (value >> 5) & 0x01;                       \
  gbc_sound_channel[2].wave_bank = (value >> 6) & 0x01;                       \
  if(gbc_sound_channel[2].wave_bank != bank_was)                              \
    gbc_sound_wave_show();                                                    \
  gbc_sound_channel[2].master_enable = 0;                                     \
  if(value & 0x80)                                                            \
    gbc_sound_channel[2].master_enable = 1;                                   \
                                                                              \
  write_ioreg(REG_SOUND3CNT_L, value & 0x00E0);                               \
}                                                                             \

static const u32 gbc_sound_wave_volume[4] = { 0, 16384, 8192, 4096 };

#define gbc_sound_tone_control_low_wave()                                     \
{                                                                             \
  render_gbc_sound();                                                         \
  gbc_sound_channel[2].length_ticks = 256 - (value & 0xFF);                   \
  if((value >> 15) & 0x01)                                                    \
    gbc_sound_channel[2].wave_volume = 12288;                                 \
  else                                                                        \
    gbc_sound_channel[2].wave_volume =                                        \
     gbc_sound_wave_volume[(value >> 13) & 0x03];                             \
  write_ioreg(REG_SOUND3CNT_H, value);                                        \
}                                                                             \

#define gbc_sound_tone_control_high_wave()                                    \
{                                                                             \
  render_gbc_sound();                                                         \
  u32 rate = value & 0x7FF;                                                   \
  gbc_sound_channel[2].rate = rate;                                           \
  gbc_sound_channel[2].frequency_step = psg_wave_step(rate);                  \
  gbc_sound_channel[2].length_status = (value >> 14) & 0x01;                  \
  if(value & 0x8000)                                                          \
  {                                                                           \
    gbc_sound_channel[2].sample_index =                                       \
     gbc_sound_channel[2].wave_type && gbc_sound_channel[2].wave_bank ?       \
     u32_to_fp16_16(32) : 0;                                                  \
    if(gbc_sound_channel[2].length_ticks == 0)                                \
      gbc_sound_channel[2].length_ticks = 256;                                \
    gbc_sound_channel[2].active_flag = 1;                                     \
  }                                                                           \
  write_ioreg(REG_SOUND3CNT_X, value);                                        \
}                                                                             \

#define gbc_sound_noise_control()                                             \
{                                                                             \
  u32 dividing_ratio = value & 0x07;                                          \
  u32 frequency_shift = (value >> 4) & 0x0F;                                  \
  render_gbc_sound();                                                         \
  gbc_sound_channel[3].frequency_step =                                       \
   psg_noise_step(dividing_ratio, frequency_shift);                           \
  gbc_sound_channel[3].noise_type = (value >> 3) & 0x01;                      \
  gbc_sound_channel[3].length_status = (value >> 14) & 0x01;                  \
  if(value & 0x8000)                                                          \
  {                                                                           \
    gbc_sound_channel[3].sample_index = 0;                                    \
    if(gbc_sound_channel[3].length_ticks == 0)                                \
      gbc_sound_channel[3].length_ticks = 64;                                 \
    gbc_sound_channel[3].active_flag = 1;                                     \
    gbc_sound_channel[3].envelope_ticks =                                     \
     gbc_sound_channel[3].envelope_initial_ticks;                             \
    gbc_sound_channel[3].envelope_volume =                                    \
     gbc_sound_channel[3].envelope_initial_volume;                            \
  }                                                                           \
  write_ioreg(REG_SOUND4CNT_H, value & 0x40FF);                               \
}                                                                             \

static void gbc_trigger_sound(u32 value)
{
   u32 channel;
   render_gbc_sound();

   /* Trigger all 4 GBC sound channels */
   for (channel = 0; channel < 4; channel++)
   {
      gbc_sound_master_volume_right = value & 0x07;
      gbc_sound_master_volume_left = (value >> 4) & 0x07;
      gbc_sound_channel[channel].status =
        (((value >> (channel + 8)) & 0x1) | ((value >> (channel + 11)) & 0x2));
   }
   write_ioreg(REG_SOUNDCNT_L, value & 0xFF77);
}

#ifndef FAST_SOUND
static void sound_route(u32 channel, u32 status, u32 volume_halve)
{
  direct_sound_channel[channel].volume_halve = volume_halve;
  direct_sound_channel[channel].status = status;
}
#define sound_switch(on) (sound_on = (on))
#endif

#define trigger_sound()                                                       \
{                                                                             \
  render_gbc_sound();                                                         \
  timer[0].direct_sound_channels =                                            \
      ((((value >> 10) & 0x01) == 0) | ((((value >> 14) & 0x01) == 0) << 1)); \
  timer[1].direct_sound_channels =                                            \
      ((((value >> 10) & 0x01) == 1) | ((((value >> 14) & 0x01) == 1) << 1)); \
  sound_route(0, (value >> 8) & 0x03, (~(value >> 2)) & 0x01);                \
  sound_route(1, (value >> 12) & 0x03, (~(value >> 3)) & 0x01);               \
  gbc_sound_master_volume = value & 0x03;                                     \
                                                                              \
  if((value >> 11) & 0x01)                                                    \
    sound_reset_fifo(0);                                                      \
  if((value >> 15) & 0x01)                                                    \
    sound_reset_fifo(1);                                                      \
  write_ioreg(REG_SOUNDCNT_H, value & 0x770F);                                \
}                                                                             \

static void sound_control_x(u32 value)
{
   render_gbc_sound();
   if (value & 0x80)
   {
      sound_switch(1);
   }
   else
   {
      u32 i;
      for (i = 0; i < 4; i++)
         gbc_sound_channel[i].active_flag = 0;
      sound_switch(0);
   }

   value = (value & 0xFFF0) | (read_ioreg(REG_SOUNDCNT_X) & 0x000F);
   write_ioreg(REG_SOUNDCNT_X, value);
}

#define sound_update_frequency_step(timer_number)                             \
  timer[timer_number].frequency_step =                                        \
   (fixed8_24)(((u64)GBC_BASE_RATE_INT << 24) /                               \
    ((u64)sound_frequency * (timer_reload)))                                  \

/* Main */
extern timer_type timer[4];
static const u32 prescale_table[] = { 0, 6, 8, 10 };

/* Recompute every rate-derived frequency step from primary state. Called on
 * an output-rate change and after savestate load. Tone/wave recompute from
 * gs->rate (the ioreg copy goes stale when the sweep unit mutates the rate);
 * noise recomputes from REG_SOUND4CNT_H (bits 0-2 and 4-7 survive the 0x40FF
 * write mask). Timer steps use reload << prescale as in count_timer /
 * trigger_timer; zero reloads are skipped. */
void sound_frequency_changed(void)
{
   u32 i;
   u16 snd4 = read_ioreg(REG_SOUND4CNT_H);

   gbc_sound_channel[0].frequency_step = psg_tone_step(gbc_sound_channel[0].rate);
   gbc_sound_channel[1].frequency_step = psg_tone_step(gbc_sound_channel[1].rate);
   gbc_sound_channel[2].frequency_step = psg_wave_step(gbc_sound_channel[2].rate);
   gbc_sound_channel[3].frequency_step =
      psg_noise_step(snd4 & 0x07, (snd4 >> 4) & 0x0F);

   for(i = 0; i < 2; i++)
   {
      u32 timer_reload = timer[i].reload << timer[i].prescale;
      if(timer_reload)
         sound_update_frequency_step(i);
   }
}

#define count_timer(timer_number)                                             \
  timer[timer_number].reload = 0x10000 - value;                               \
  if(timer_number < 2)                                                        \
  {                                                                           \
    u32 timer_reload =                                                        \
     timer[timer_number].reload << timer[timer_number].prescale;              \
    sound_update_frequency_step(timer_number);                                \
  }                                                                           \

#ifdef FAST_SOUND
#define adjust_sound_buffer(timer_number, channel)                            \
  if(timer[timer_number].direct_sound_channels & (0x01 << channel))           \
    sound_restart(channel, gbc_sound_buffer_index + buffer_adjust / 2)
#else
#define adjust_sound_buffer(timer_number, channel)                            \
  if(timer[timer_number].direct_sound_channels & (0x01 << channel))           \
  {                                                                           \
    direct_sound_channel[channel].buffer_index =                              \
     (gbc_sound_buffer_index + buffer_adjust) % BUFFER_SIZE;                  \
  }                                                                           \

#endif

static void trigger_timer(u32 timer_number, u32 value)
{
   if (value & 0x80)
   {
      if(timer[timer_number].status == TIMER_INACTIVE)
      {
         u32 prescale = prescale_table[value & 0x03];
         u32 timer_reload = timer[timer_number].reload;

         if((value >> 2) & 0x01)
            timer[timer_number].status = TIMER_CASCADE;
         else
            timer[timer_number].status = TIMER_PRESCALE;

         timer[timer_number].prescale = prescale;
         timer[timer_number].irq = ((value >> 6) & 0x1);

         write_ioreg(REG_TMXD(timer_number), (u32)(-timer_reload));

         timer_reload <<= prescale;
         timer[timer_number].count = timer_reload;

#ifndef LAZY_EVENTS
         if(timer_reload < execute_cycles)
            execute_cycles = timer_reload;
#endif

         if(timer_number < 2)
         {
            u32 buffer_adjust =
               (u32)(((u64)(cpu_ticks - gbc_sound_last_cpu_ticks) *
                        sound_frequency) / GBC_BASE_RATE_INT) * 2;

            sound_update_frequency_step(timer_number);
            adjust_sound_buffer(timer_number, 0);
            adjust_sound_buffer(timer_number, 1);
         }
      }
   }
   else
   {
      if(timer[timer_number].status != TIMER_INACTIVE)
      {
         timer[timer_number].status = TIMER_INACTIVE;
      }
   }
   write_ioreg(REG_TMXCNT(timer_number), value);
}

bool is_known_game = false;

/* Memory timings */
const u8 ws012_nonseq[] = {4, 3, 2, 8};
const u8 ws0_seq[] = {2, 1};
const u8 ws1_seq[] = {4, 1};
const u8 ws2_seq[] = {8, 1};

/* Divided by region and bus width (16/32) */
u8 ws_cyc_seq[16][2] =
{
  { 1, 1 }, // BIOS
  { 1, 1 }, // Invalid
  { 3, 6 }, // EWRAM (default settings)
  { 1, 1 }, // IWRAM
  { 1, 1 }, // IO Registers
  { 1, 2 }, // Palette RAM
  { 1, 2 }, // VRAM
  { 1, 2 }, // OAM
  { 0, 0 }, // Gamepak (wait 0)
  { 0, 0 }, // Gamepak (wait 0)
  { 0, 0 }, // Gamepak (wait 1)
  { 0, 0 }, // Gamepak (wait 1)
  { 0, 0 }, // Gamepak (wait 2)
  { 0, 0 }, // Gamepak (wait 2)
  { 1, 1 }, // Invalid
  { 1, 1 }, // Invalid
};
u8 ws_cyc_nseq[16][2] =
{
  { 1, 1 }, // BIOS
  { 1, 1 }, // Invalid
  { 3, 6 }, // EWRAM (default settings)
  { 1, 1 }, // IWRAM
  { 1, 1 }, // IO Registers
  { 1, 2 }, // Palette RAM
  { 1, 2 }, // VRAM
  { 1, 2 }, // OAM
  { 0, 0 }, // Gamepak (wait 0)
  { 0, 0 }, // Gamepak (wait 0)
  { 0, 0 }, // Gamepak (wait 1)
  { 0, 0 }, // Gamepak (wait 1)
  { 0, 0 }, // Gamepak (wait 2)
  { 0, 0 }, // Gamepak (wait 2)
  { 1, 1 }, // Invalid
  { 1, 1 }, // Invalid
};

const u32 def_seq_cycles[16][2] =
{
  { 1, 1 }, // BIOS
  { 1, 1 }, // Invalid
  { 3, 6 }, // EWRAM (default settings)
  { 1, 1 }, // IWRAM
  { 1, 1 }, // IO Registers
  { 1, 2 }, // Palette RAM
  { 1, 2 }, // VRAM
  { 1, 2 }, // OAM
  { 3, 6 }, // Gamepak (wait 0)
  { 3, 6 }, // Gamepak (wait 0)
  { 5, 9 }, // Gamepak (wait 1)
  { 5, 9 }, // Gamepak (wait 1)
  { 9, 17 }, // Gamepak (wait 2)
  { 9, 17 }, // Gamepak (wait 2)
};


u8 bios_rom[1024 * 16] __attribute__((aligned(16)));

// Up to 128kb, store SRAM, flash ROM, or EEPROM here.
u8 gamepak_backup[1024 * 128] __attribute__((aligned(16)));

u32 dma_bus_val;
dma_transfer_type dma[4];

// The ROM stays on the cart. A pool of 32KB pages in RDRAM holds the parts in use.
u8 *gamepak_pages;          /* The pool: gamepak_page_count pages, 16-byte aligned */
u32 gamepak_page_count;
u32 gamepak_size;           /* Size of the ROM in bytes */
bool gamepak_header_nonstandard;

#ifndef N64                  /* rom_units.c */
// LRU queue with the loaded blocks and what they map to
struct {
  u16 next_lru;             /* Index in the struct to the next LRU entry */
  s16 phy_rom;              /* ROM page number (-1 means not mapped) */
} gamepak_blk_queue[1024];

u16 gamepak_lru_head;
u16 gamepak_lru_tail;
#endif

// Stick page bit: prevents page eviction for a frame. This is used to prevent
// unmapping code pages while being used (ie. in the interpreter).
u32 gamepak_sticky_bit[1024/32];

#define gamepak_sb_test(idx) \
 (gamepak_sticky_bit[((unsigned)(idx)) >> 5] & (1 << (((unsigned)(idx)) & 31)))

// Writes to these respective locations should trigger an update
// so the related subsystem may react to it.

u32 backup_type = BACKUP_UNKN;
/* Set when BACKUP_EEPROM was inferred from the whole-ROM signature sweep rather
   than the header scan or the override database. That sweep searches the entire
   cartridge, so it can match a stale EEPROM_V library string in a game that
   actually ships SRAM or flash. Such a guess must yield to real bus accesses. */
static u32 backup_type_eeprom_guessed = 0;
/* Set once the game actually drives the EEPROM lines at 0x0D. */
static u32 eeprom_really_used = 0;
u32 backup_type_reset = BACKUP_UNKN;
u32 flash_mode = FLASH_BASE_MODE;
u32 flash_command_position = 0;
u32 flash_bank_num;  // 0 or 1
u32 flash_bank_cnt;

u32 flash_device_id = FLASH_DEVICE_MACRONIX_64KB;

void reload_timing_info()
{
  int i;
  uint16_t waitcnt = read_ioreg(REG_WAITCNT);

  /* Sequential 16 and 32 bit accesses to ROM */
  ws_cyc_seq[0x8][0] = ws_cyc_seq[0x9][0] = 1 + ws0_seq[(waitcnt >>  4) & 1];
  ws_cyc_seq[0xA][0] = ws_cyc_seq[0xB][0] = 1 + ws1_seq[(waitcnt >>  7) & 1];
  ws_cyc_seq[0xC][0] = ws_cyc_seq[0xD][0] = 1 + ws2_seq[(waitcnt >> 10) & 1];

  for (i = 0x8; i <= 0xD; i++)
  {
    /* 32 bit accesses just cost double due to 16 bit bus */
    ws_cyc_seq[i][1] = ws_cyc_seq[i][0] * 2;
  }

  /* Sequential 16 and 32 bit accesses to ROM */
  ws_cyc_nseq[0x8][0] = ws_cyc_nseq[0x9][0] = 1 + ws012_nonseq[(waitcnt >> 2) & 3];
  ws_cyc_nseq[0xA][0] = ws_cyc_nseq[0xB][0] = 1 + ws012_nonseq[(waitcnt >> 5) & 3];
  ws_cyc_nseq[0xC][0] = ws_cyc_nseq[0xD][0] = 1 + ws012_nonseq[(waitcnt >> 8) & 3];

  for (i = 0x8; i <= 0xD; i++)
  {
    /* 32 bit accesses are a non-seq (16) + seq access (16) */
    ws_cyc_nseq[i][1] = 1 + ws_cyc_nseq[i][0] + ws_cyc_seq[i][0];
  }
}

#ifdef N64
/* The recompiler builds these into its code: what an instruction costs, by the region it is in. gpSP itself always
 * uses the slow cartridge timing the GBA starts with, but every commercial game switches to a faster one at once, and
 * its heaviest frames would not fit into a frame otherwise. */
u32 code_cycles[16][2] = { { 1, 1 }, { 1, 1 }, { 3, 6 }, { 1, 1 }, { 1, 1 }, { 1, 2 }, { 1, 2 }, { 1, 2 },
                           { 3, 6 }, { 3, 6 }, { 5, 9 }, { 5, 9 }, { 9, 17 }, { 9, 17 }, { 1, 1 }, { 1, 1 } };
u32 rom_load_cycles = 2;                /* extra for a load; less when the prefetch buffer hides some of it */

/* Returns true if translated code is out of date now. */
static bool code_timing(void)
{
  static u32 times;
  u32 i, load = read_ioreg(REG_WAITCNT) & 0x4000 ? 1 : 2;
  bool changed = load != rom_load_cycles;
  if (times > 16)                       /* one that keeps doing it: translating again and again costs more */
    return false;
  rom_load_cycles = load;
  for (i = 8; i < 14; i++)
  {
    changed |= code_cycles[i][0] != ws_cyc_seq[i][0];
    code_cycles[i][0] = ws_cyc_seq[i][0];
    code_cycles[i][1] = ws_cyc_seq[i][1];
  }
  times += changed;
  return changed;
}
#endif

u8 read_backup(u32 address)
{
  u8 value = 0;

  if(backup_type == BACKUP_EEPROM)
  {
    if(!backup_type_eeprom_guessed || eeprom_really_used)
      return 0xff;
    /* Guessed wrong: this cart drives the SRAM/flash region. Fall through so
       the usual autodetection below can classify it properly. */
    backup_type = BACKUP_UNKN;
  }

  if(backup_type == BACKUP_UNKN)
    backup_type = BACKUP_SRAM;

  if(backup_type == BACKUP_SRAM)
    value = gamepak_backup[address];
  else if(flash_mode == FLASH_ID_MODE)
  {
    if (flash_bank_cnt == FLASH_SIZE_128KB)
    {
      /* ID manufacturer type */
      if(address == 0x0000)
      {
        if (flash_device_id == FLASH_DEVICE_SANYO_128KB)
          value = FLASH_MANUFACTURER_SANYO;
        else
          value = FLASH_MANUFACTURER_MACRONIX;
      }
      /* ID device type */
      else if(address == 0x0001)
      {
        if (flash_device_id == FLASH_DEVICE_SANYO_128KB)
          value = FLASH_DEVICE_SANYO_128KB;
        else
          value = FLASH_DEVICE_MACRONIX_128KB;
      }
    }
    else
    {
      /* ID manufacturer type */
      if(address == 0x0000)
        value = FLASH_MANUFACTURER_PANASONIC;
      /* ID device type */
      else if(address == 0x0001)
        value = FLASH_DEVICE_PANASONIC_64KB;
    }
  }
  else
  {
    u32 fulladdr = address + 64*1024*flash_bank_num;
    value = gamepak_backup[fulladdr];
  }

  return value;
}

#define read_backup8()                                                        \
  value = read_backup(address & 0xFFFF);                                      \

#define read_backup16()                                                       \
  value = read_backup(address & 0xFFFF);                                      \
  value = value | (value << 8);

#define read_backup32()                                                       \
  value = read_backup(address & 0xFFFF);                                      \
  value = value | (value << 8);                                               \
  value = value | (value << 16);

#define write_eeprom8(addr, value)

#define write_eeprom16(addr, value)                                           \
  write_eeprom(addr, value)

#define write_eeprom32(addr, value)

// EEPROM is 512 bytes by default; it is autodetecte as 8KB if
// 14bit address DMAs are made (this is done in the DMA handler).

u32 eeprom_size = EEPROM_512_BYTE;
u32 eeprom_mode = EEPROM_BASE_MODE;
u32 eeprom_address = 0;
u32 eeprom_counter = 0;

void function_cc write_eeprom(u32 unused_address, u32 value)
{
  eeprom_really_used = 1;
  switch(eeprom_mode)
  {
    case EEPROM_BASE_MODE:
      backup_type = BACKUP_EEPROM;
      eeprom_address |= (value & 0x01) << (1 - eeprom_counter);
      if(++eeprom_counter == 2)
      {
        switch(eeprom_address & 0x03)
        {
          case 0x02:
            eeprom_mode = EEPROM_WRITE_ADDRESS_MODE;
            break;

          case 0x03:
            eeprom_mode = EEPROM_ADDRESS_MODE;
            break;
        }
        eeprom_counter = 0;
        eeprom_address = 0;
      }
      break;

    case EEPROM_ADDRESS_MODE:
    case EEPROM_WRITE_ADDRESS_MODE:
      eeprom_address |= (value & 0x01) << (15 - (eeprom_counter % 16));

      if(++eeprom_counter == (eeprom_size == EEPROM_512_BYTE ? 6 : 14))
      {
        eeprom_counter = 0;

        if (eeprom_size == EEPROM_512_BYTE)
          eeprom_address >>= 10;   // Addr is just 6 bits (drop 10LSB)
        else
          eeprom_address >>= 2;    // Addr is 14 bits (drop 2LSB)

        eeprom_address <<= 3;   // EEPROM accessed in blocks of 8 bytes

        if(eeprom_mode == EEPROM_ADDRESS_MODE)
          eeprom_mode = EEPROM_ADDRESS_FOOTER_MODE;
        else
        {
          eeprom_mode = EEPROM_WRITE_MODE;
          memset(gamepak_backup + eeprom_address, 0, 8);
        }
      }
      break;

    case EEPROM_WRITE_MODE:
      gamepak_backup[eeprom_address + (eeprom_counter / 8)] |=
       (value & 0x01) << (7 - (eeprom_counter % 8));
      eeprom_counter++;
      if(eeprom_counter == 64)
      {
        backup_writes++;
        eeprom_counter = 0;
        eeprom_mode = EEPROM_WRITE_FOOTER_MODE;
      }
      break;

    case EEPROM_ADDRESS_FOOTER_MODE:
    case EEPROM_WRITE_FOOTER_MODE:
      eeprom_counter = 0;
      if(eeprom_mode == EEPROM_ADDRESS_FOOTER_MODE)
        eeprom_mode = EEPROM_READ_HEADER_MODE;
      else
        eeprom_mode = EEPROM_BASE_MODE;
      break;

    default:
      break;
  }
}

/* At least that many bytes from this address, as far as they are in the same 32 KB, or 8 KB on the N64. */
#ifdef N64
#define gamepak_for(address, bytes) gamepak_range(address, bytes)
#define ROM_STEP 13
#else
#define gamepak_for(address, bytes) load_gamepak_page((address) >> 15 & 0x3FF)
#define ROM_STEP 15
#endif

#define read_memory_gamepak(type)                                             \
  u32 gamepak_index = address >> 15;                                          \
  u8 *map = memory_map_read[gamepak_index];                                   \
                                                                              \
  if(!map)                                                                    \
    map = gamepak_for(address & ~3, 4);                                       \
                                                                              \
  value = readaddress##type(map, address & 0x7FFF)                            \


#define unmapped_rom_read8(addr)                                              \
  (((addr) >> 1) >> (((addr) & 1) * 8)) & 0xFF

#define unmapped_rom_read16(addr)                                             \
  ((addr) >> 1) & 0xFFFF

#define unmapped_rom_read32(addr)                                             \
  ((((addr) & ~3) >> 1) & 0xFFFF) | (((((addr) & ~3) + 2) >> 1) << 16)

/* Open bus reads return the last prefetched opcode, emulated below as a
   PC-relative read. If the CPU is itself executing from open bus, that
   PC-relative read resolves to the very same open bus handler with the
   same address, recursing without bound and overflowing the host stack.
   Detect a prefetch address that would itself land on open bus and fall
   back to the latched bus value instead of recursing. */
#define fetch_is_open_bus(a)                                                  \
  ((((a) >> 24) > 0x0F) || (((a) >> 24) == 0x01) ||                           \
   ((((a) >> 24) == 0x00) && ((a) >= 0x4000)))

#define read_open8()                                                          \
  {                                                                           \
    u32 fetch_addr;                                                           \
    if(!(reg[REG_CPSR] & 0x20))                                               \
      fetch_addr = reg[REG_PC] + 8 + (address & 0x03);                        \
    else                                                                      \
      fetch_addr = reg[REG_PC] + 4 + (address & 0x01);                        \
    if(fetch_is_open_bus(fetch_addr))                                         \
      value = (u8)(reg[REG_BUS_VALUE] >> ((address & 0x03) << 3));            \
    else                                                                      \
      value = read_memory8(fetch_addr);                                       \
  }                                                                           \

#define read_open16()                                                         \
  {                                                                           \
    u32 fetch_addr;                                                           \
    if(!(reg[REG_CPSR] & 0x20))                                               \
      fetch_addr = reg[REG_PC] + 8 + (address & 0x02);                        \
    else                                                                      \
      fetch_addr = reg[REG_PC] + 4;                                           \
    if(fetch_is_open_bus(fetch_addr))                                         \
      value = (u16)(reg[REG_BUS_VALUE] >> ((address & 0x02) << 3));           \
    else                                                                      \
      value = read_memory16(fetch_addr);                                      \
  }                                                                           \

#define read_open32()                                                         \
  if(!(reg[REG_CPSR] & 0x20))                                                 \
  {                                                                           \
    u32 fetch_addr = reg[REG_PC] + 8;                                         \
    if(fetch_is_open_bus(fetch_addr))                                         \
      value = reg[REG_BUS_VALUE];                                             \
    else                                                                      \
      value = read_memory32(fetch_addr);                                      \
  }                                                                           \
  else                                                                        \
  {                                                                           \
    u32 fetch_addr = reg[REG_PC] + 4;                                         \
    u32 current_instruction;                                                  \
    if(fetch_is_open_bus(fetch_addr))                                         \
      current_instruction = (u16)reg[REG_BUS_VALUE];                          \
    else                                                                      \
      current_instruction = read_memory16(fetch_addr);                        \
    value = current_instruction | (current_instruction << 16);                \
  }                                                                           \

static inline bool io_read_open_bus16(u32 offset)
{
  offset &= ~1U;

  if (offset >= 0x400)
    return true;
  if (offset >= 0x10 && offset <= 0x46)
    return true;
  if (offset >= 0x4C && offset <= 0x4E)
    return true;
  if (offset >= 0x54 && offset <= 0x5E)
    return true;
  if (offset >= 0x8C && offset <= 0x8E)
    return true;
  if (offset >= 0xA0 && offset <= 0xB6)
    return true;
  if (offset >= 0xBC && offset <= 0xC2)
    return true;
  if (offset >= 0xC8 && offset <= 0xCE)
    return true;
  if (offset >= 0xD4 && offset <= 0xDA)
    return true;
  if (offset >= 0xE0 && offset <= 0xFE)
    return true;

  return false;
}

static inline bool io_read_zero16(u32 offset)
{
  offset &= ~1U;
  switch (offset)
  {
    case 0x066:
    case 0x06A:
    case 0x06E:
    case 0x076:
    case 0x07A:
    case 0x07E:
    case 0x086:
    case 0x08A:
    case 0x0B8:
    case 0x0C4:
    case 0x0D0:
    case 0x0DC:
    case 0x136:
    case 0x142:
    case 0x15A:
    case 0x206:
    case 0x20A:
    case 0x302:
      return true;
    default:
      return false;
  }
}

u32 function_cc read_io_register16(u32 address)
{
  u32 offset = (address & 0x00ffffff) & ~1U;
  if (io_read_open_bus16(offset))
  {
    u32 value;
    read_open16();
    return value;
  }

  if (io_read_zero16(offset))
    return 0;

#ifdef LAZY_EVENTS
  if ((offset & ~3) == 0x04 || (offset & ~0xD) == 0x100)
    time_read(offset >> 1);
#endif
  u32 value = readaddress16(io_registers, offset & 0x3FF);
  switch (offset)
  {
    case 0x008:
    case 0x00A:
      return value & 0xDFFF;
    case 0x048:
    case 0x04A:
      return value & 0x3F3F;
    case 0x050:
      return value & 0x3FFF;
    case 0x052:
      return value & 0x1F1F;
    case 0x060:
      return value & 0x007F;
    case 0x062:
    case 0x068:
      return value & 0xFFC0;
    case 0x064:
    case 0x06C:
    case 0x074:
      return value & 0x4000;
    case 0x070:
      return value & 0x00E0;
    case 0x072:
      return value & 0xE000;
    case 0x078:
      return value & 0xFF00;
    case 0x07C:
      return value & 0x40FF;
    case 0x080:
      return value & 0xFF77;
    case 0x082:
      return value & 0x770F;
    case 0x084:
      /* Bits 0-3 are the PSG channel status flags kept up to date by sound.c */
      return value & 0x008F;
    case 0x0BA:
    case 0x0C6:
    case 0x0D2:
      return value & 0xF7E0;
    case 0x0DE:
      return value & 0xFFE0;
    default:
      return value;
  }
}

u32 function_cc read_io_register8(u32 address)
{
  u32 offset = address & 0x00ffffff;
  if (io_read_open_bus16(offset))
  {
    u32 value;
    read_open8();
    return value;
  }

  u32 value = read_io_register16(address & ~1U);
  return (value >> ((address & 1) * 8)) & 0xFF;
}

u32 function_cc read_io_register32(u32 address)
{
  u32 offset = (address & 0x00ffffff) & ~3U;
  if (io_read_open_bus16(offset) || io_read_open_bus16(offset + 2))
  {
    u32 value;
    read_open32();
    return value;
  }

  return read_io_register16(address) |
         (read_io_register16(address + 2) << 16);
}

u32 function_cc read_eeprom(void)
{
  eeprom_really_used = 1;
  u32 value;

  switch(eeprom_mode)
  {
    case EEPROM_BASE_MODE:
      value = 1;
      break;

    case EEPROM_READ_MODE:
      value = (gamepak_backup[eeprom_address + (eeprom_counter / 8)] >>
       (7 - (eeprom_counter % 8))) & 0x01;
      eeprom_counter++;
      if(eeprom_counter == 64)
      {
        eeprom_counter = 0;
        eeprom_mode = EEPROM_BASE_MODE;
      }
      break;

    case EEPROM_READ_HEADER_MODE:
      value = 0;
      eeprom_counter++;
      if(eeprom_counter == 4)
      {
        eeprom_mode = EEPROM_READ_MODE;
        eeprom_counter = 0;
      }
      break;

    default:
      value = 0;
      break;
  }

  return value;
}


#define read_memory(type)                                                     \
  switch(address >> 24)                                                       \
  {                                                                           \
    case 0x00:                                                                \
      /* BIOS */                                                              \
      if (address < 0x4000) {                                                 \
        if(reg[REG_PC] >= 0x4000)                                             \
          value = (u##type)(reg[REG_BUS_VALUE] >> ((address & 0x03) << 3));   \
        else                                                                  \
          value = readaddress##type(bios_rom, address & 0x3FFF);              \
      } else {                                                                \
        read_open##type();                                                    \
      }                                                                       \
      break;                                                                  \
                                                                              \
    case 0x02:                                                                \
      /* external work RAM */                                                 \
      value = readaddress##type(ewram, (address & 0x3FFFF));                  \
      break;                                                                  \
                                                                              \
    case 0x03:                                                                \
      /* internal work RAM */                                                 \
      value = readaddress##type(iwram, (address & 0x7FFF) + 0x8000);          \
      break;                                                                  \
                                                                              \
    case 0x04:                                                                \
      /* I/O registers */                                                     \
      value = read_io_register##type(address);                                \
      break;                                                                  \
                                                                              \
    case 0x05:                                                                \
      /* palette RAM */                                                       \
      value = readaddress##type(palette_ram, address & 0x3FF);                \
      break;                                                                  \
                                                                              \
    case 0x06:                                                                \
      /* VRAM */                                                              \
      address &= 0x1FFFF;                                                     \
      if(address >= 0x18000)                                                  \
        address -= 0x8000;                                                    \
                                                                              \
      value = readaddress##type(vram, address);                               \
      break;                                                                  \
                                                                              \
    case 0x07:                                                                \
      /* OAM RAM */                                                           \
      value = readaddress##type(oam_ram, address & 0x3FF);                    \
      break;                                                                  \
                                                                              \
    case 0x0D:                                                                \
      if (backup_type == BACKUP_EEPROM) {                                     \
        value = read_eeprom();                                                \
        break;                                                                \
      }                                                                       \
      /* fallthrough */                                                       \
    case 0x08:                                                                \
    case 0x09:                                                                \
    case 0x0A:                                                                \
    case 0x0B:                                                                \
    case 0x0C:                                                                \
      /* gamepak ROM */                                                       \
      if((address & 0x1FFFFFF) >= gamepak_size)                               \
        value = unmapped_rom_read##type(address);                             \
      else                                                                    \
      {                                                                       \
        read_memory_gamepak(type);                                            \
      }                                                                       \
      break;                                                                  \
                                                                              \
    case 0x0E:                                                                \
    case 0x0F:                                                                \
      read_backup##type();                                                    \
      break;                                                                  \
                                                                              \
    default:                                                                  \
      read_open##type();                                                      \
      break;                                                                  \
  }                                                                           \

static cpu_alert_type trigger_dma(u32 dma_number, u32 value)
{
#ifdef LAZY_EVENTS
  if (dma[dma_number].start_type == DMA_START_HBLANK)
    hdma_change();
#endif
  if(value & 0x8000)
  {
    if(dma[dma_number].start_type == DMA_INACTIVE)
    {
      u32 start_type = ((value >> 12) & 0x03);
      u32 src_address = 0xFFFFFFF & (read_dmareg(REG_DMA0SAD, dma_number) |
                         (read_dmareg(REG_DMA0SAD + 1, dma_number) << 16));
      u32 dst_address = 0xFFFFFFF & (read_dmareg(REG_DMA0DAD, dma_number) |
                         (read_dmareg(REG_DMA0DAD + 1, dma_number) << 16));

      dma[dma_number].source_address = src_address;
      dma[dma_number].dest_address = dst_address;
      dma[dma_number].source_direction = ((value >>  7) & 3);
      dma[dma_number].repeat_type = ((value >> 9) & 0x01);
      dma[dma_number].start_type = start_type;
      dma[dma_number].irq = ((value >> 14) & 0x1);

      /* If it is sound FIFO DMA make sure the settings are a certain way */
      if((dma_number >= 1) && (dma_number <= 2) &&
       (start_type == DMA_START_SPECIAL))
      {
        dma[dma_number].length_type = DMA_32BIT;
        dma[dma_number].length = 4;
        dma[dma_number].dest_direction = DMA_FIXED;
        if(dst_address == 0x40000A4)
          dma[dma_number].direct_sound_channel = DMA_DIRECT_SOUND_B;
        else
          dma[dma_number].direct_sound_channel = DMA_DIRECT_SOUND_A;
      }
      else
      {
        u32 length = read_dmareg(REG_DMA0CNT_L, dma_number);

        if((dma_number == 3) && ((dst_address >> 24) == 0x0D) &&
         ((length & 0x1F) == 17))
          eeprom_size = EEPROM_8_KBYTE;

        if(dma_number < 3)
          length &= 0x3FFF;

        if(length == 0)
        {
          if(dma_number == 3)
            length = 0x10000;
          else
            length = 0x04000;
        }

        dma[dma_number].length = length;
        dma[dma_number].length_type = ((value >> 10) & 0x01);
        dma[dma_number].dest_direction = ((value >> 5) & 3);
      }

      write_dmareg(REG_DMA0CNT_H, dma_number, value);
      if(start_type == DMA_START_IMMEDIATELY) {
        // Excutes the DMA now! Copies the data and returns side effects.
        int dma_cycles = 0;
        cpu_alert_type ret = dma_transfer(dma_number, &dma_cycles);
        if (!dma_cycles)
          return ret;
#ifdef LAZY_EVENTS
        /* Nothing is due before it is over: then only the time passes. Pokemon Pinball has 70 of these in a frame */
        if (!(ret & CPU_ALERT_IRQ) && reg[CPU_HALT_STATE] == CPU_ACTIVE && (s32)reg[CYCLES_LEFT] > dma_cycles)
        {
          reg[CYCLES_LEFT] -= dma_cycles;
          return ret;
        }
#endif
        // Sleep CPU for N cycles and return HALT as side effect (so it does).
        reg[CPU_HALT_STATE] = CPU_DMA;
        reg[REG_SLEEP_CYCLES] = 0x80000000 | (u32)dma_cycles;
        return CPU_ALERT_HALT | ret;
      }
    }
  }
  else
  {
    dma[dma_number].start_type = DMA_INACTIVE;
    dma[dma_number].direct_sound_channel = DMA_NO_DIRECT_SOUND;
    write_dmareg(REG_DMA0CNT_H, dma_number, value);
  }

  return CPU_ALERT_NONE;
}

static inline s32 signext28(u32 value)
{
  s32 ret = (s32)(value << 4);
  return ret >> 4;
}

#ifdef LAZY_EVENTS
static cpu_alert_type write_io_now(u32 address, u32 value);

/* What a register has to do with time: 1 video (draw the lines so far first), 2 needs the clock up to date, 4 needs only
 * the timers up to date. Then, times 8, which stops can be due at another time now: 1 video, 2 timers, 4 sound. */
u32 video_dirty = 3;            /* registers written since lines were last recorded: 1 scroll, 4 left and right ends of windows, 8 how layers are turned, 16 how bright, 2 others */

static const u8 io_time[0x100] =
{
  [REG_DISPCNT] = 1, [REG_DISPSTAT] = 2 | 1 * 8, [REG_BG0CNT ... REG_BLDY] = 1,
  [REG_SOUND1CNT_L ... REG_SOUND4CNT_H] = 4, [REG_SOUNDCNT_L] = 4, [REG_SOUNDCNT_H] = 4 | 6 * 8, [REG_SOUNDCNT_X] = 4 | 6 * 8,
  [REG_SOUNDWAVE_0 ... REG_SOUNDWAVE_7] = 4,
  [REG_DMA0CNT_H] = 2 | 7 * 8, [REG_DMA1CNT_H] = 2 | 7 * 8, [REG_DMA2CNT_H] = 2 | 7 * 8, [REG_DMA3CNT_H] = 2 | 7 * 8,
  [REG_TM0D ... REG_TM1CNT] = 4 | 6 * 8, [REG_TM2D ... REG_TM3CNT] = 4 | 2 * 8,
  [REG_SIOCNT] = 4 | 2 * 8, [REG_RCNT] = 4 | 2 * 8,
};

cpu_alert_type function_cc write_io_register16(u32 address, u32 value)
{
  u32 ioreg = (address & 0xffffff) >> 1;
  u32 kind = ioreg < 0x100 ? io_time[ioreg] : 0;
  cpu_alert_type ret;

  if (!kind)
    return write_io_now(address, value);
  if (kind & 1)
  {
    bool scroll = ioreg >= REG_BG0HOFS && ioreg <= REG_BG3VOFS;
    if (scroll ? (value & 0x1FF) == (u32)(read_ioreg(ioreg) & 0x1FF) :
        ioreg >= REG_WIN0H && (value & 0xFFFF) == (u32)read_ioreg(ioreg) && !video_late)
      return CPU_ALERT_NONE;            /* nothing new */
    video_catch_up();
    video_dirty |= scroll ? 1 : ioreg == REG_WIN0H || ioreg == REG_WIN1H ? 4 :
                   ioreg >= REG_BG2PA && ioreg <= REG_BG3Y_H ? 8 : ioreg == REG_BLDY ? 16 : 2;
  }
  else if (kind & 2)
    time_sync();
  else if (ioreg >= REG_TM2D && ioreg <= REG_TM3CNT && time_write_timer(ioreg, value & 0xFFFF))
    return CPU_ALERT_NONE;
  else
    time_sync_timers();
  ret = write_io_now(address, value);
  if (kind >> 3)
    time_reschedule(kind >> 3);
  return ret;
}

static cpu_alert_type write_io_now(u32 address, u32 value)
#else
cpu_alert_type function_cc write_io_register16(u32 address, u32 value)
#endif
{
  uint32_t ioreg = ((address & 0xffffff) >> 1);
  value &= 0xffff;
  switch(ioreg)
  {
    case REG_DISPCNT:
      // Changing the lowest 3 bits might require object re-sorting
      reg[OAM_UPDATED] |= ((value & 0x07) != (read_ioreg(REG_DISPCNT) & 0x07));
      write_ioreg(REG_DISPCNT, value);
      break;

    case REG_BG0CNT:
    case REG_BG1CNT:
      write_ioreg(ioreg, value & 0xDFFF);
      break;

    case REG_WININ:
    case REG_WINOUT:
      write_ioreg(ioreg, value & 0x3F3F);
      break;

    case REG_BLDCNT:
      write_ioreg(ioreg, value & 0x3FFF);
      break;

    case REG_BLDALPHA:
      write_ioreg(ioreg, value & 0x1F1F);
      break;

    case REG_BLDY:
      write_ioreg(ioreg, value & 0x001F);
      break;

    // DISPSTAT has 3 read only bits, controlled by the LCD controller
    case REG_DISPSTAT:
      write_ioreg(REG_DISPSTAT, (read_ioreg(REG_DISPSTAT) & 0x07) | (value & ~0x07));
      break;

    // BG2 reference X
    case REG_BG2X_L:
    case REG_BG2X_H:
      write_ioreg(ioreg, value);
      affine_reference_x[0] = signext28(read_ioreg32(REG_BG2X_L));
      break;

    // BG2 reference Y
    case REG_BG2Y_L:
    case REG_BG2Y_H:
      write_ioreg(ioreg, value);
      affine_reference_y[0] = signext28(read_ioreg32(REG_BG2Y_L));
      break;

    // BG3 reference X
    case REG_BG3X_L:
    case REG_BG3X_H:
      write_ioreg(ioreg, value);
      affine_reference_x[1] = signext28(read_ioreg32(REG_BG3X_L));
      break;

    // BG3 reference Y
    case REG_BG3Y_L:
    case REG_BG3Y_H:
      write_ioreg(ioreg, value);
      affine_reference_y[1] = signext28(read_ioreg32(REG_BG3Y_L));
      break;

    // Sound 1 registers
    case REG_SOUND1CNT_L:    // control sweep
      gbc_sound_tone_control_sweep();
      break;

    case REG_SOUND1CNT_H:    // control duty/length/envelope
      gbc_sound_tone_control_low(0, REG_SOUND1CNT_H);
      break;

    case REG_SOUND1CNT_X:    // control frequency
      gbc_sound_tone_control_high(0, REG_SOUND1CNT_X);
      break;

    // Sound 2 registers
    case REG_SOUND2CNT_L:    // control duty/length/envelope
      gbc_sound_tone_control_low(1, REG_SOUND2CNT_L);
      break;

    case REG_SOUND2CNT_H:    // control frequency
      gbc_sound_tone_control_high(1, REG_SOUND2CNT_H);
      break;

    // Sound 3 registers
    case REG_SOUND3CNT_L:    // control wave
      gbc_sound_wave_control();
      break;

    case REG_SOUND3CNT_H:    // control length/volume
      gbc_sound_tone_control_low_wave();
      break;

    case REG_SOUND3CNT_X:    // control frequency
      gbc_sound_tone_control_high_wave();
      break;

    // Sound 4 registers
    case REG_SOUND4CNT_L:    // length/envelope
      gbc_sound_tone_control_low(3, REG_SOUND4CNT_L);
      break;

    case REG_SOUND4CNT_H:    // control frequency
      gbc_sound_noise_control();
      break;

    // Sound control registers
    case REG_SOUNDCNT_L:
      gbc_trigger_sound(value);
      break;

    case REG_SOUNDCNT_H:
      trigger_sound();
      break;

    case REG_SOUNDCNT_X:
      sound_control_x(value);
      break;

    // Sound wave RAM, flag wave table update
    case REG_SOUNDWAVE_0 ... REG_SOUNDWAVE_7:
      render_gbc_sound();
      gbc_sound_wave_write(ioreg - REG_SOUNDWAVE_0, value);
      write_ioreg(ioreg, value);
      break;

    // DMA control register: can cause an IRQ
    case REG_DMA0CNT_H: return trigger_dma(0, value);
    case REG_DMA1CNT_H: return trigger_dma(1, value);
    case REG_DMA2CNT_H: return trigger_dma(2, value);
    case REG_DMA3CNT_H: return trigger_dma(3, value);

    // Timer counter reload
    case REG_TM0D: count_timer(0); break;
    case REG_TM1D: count_timer(1); break;
    case REG_TM2D: count_timer(2); break;
    case REG_TM3D: count_timer(3); break;

    /* Timer control register (0..3)*/
    case REG_TM0CNT: trigger_timer(0, value); break;
    case REG_TM1CNT: trigger_timer(1, value); break;
    case REG_TM2CNT: trigger_timer(2, value); break;
    case REG_TM3CNT: trigger_timer(3, value); break;

    // Serial port registers
    case REG_SIOCNT:
      return write_siocnt(value);

    case REG_RCNT:
      return write_rcnt(value);

    // Interrupt flag, clears the bits it tries to write
    case REG_IF:
#ifdef LAZY_EVENTS              /* the flag is gone, and must come back at the end of this line: see next_video_event() */
      if (value & IRQ_HBLANK && read_ioreg(REG_DISPSTAT) & 0x10 && !(read_ioreg(REG_IE) & IRQ_HBLANK) && read_ioreg(REG_IF) & IRQ_HBLANK)
      {
        time_sync();
        write_ioreg(REG_IF, read_ioreg(REG_IF) & (~value));
        time_reschedule(1);
        break;
      }
#endif
      write_ioreg(REG_IF, read_ioreg(REG_IF) & (~value));
      break;

    // Register writes with side-effects, can raise an IRQ
    case REG_IE:
#ifdef LAZY_EVENTS
      if ((value ^ read_ioreg(REG_IE)) & IRQ_HBLANK && read_ioreg(REG_DISPSTAT) & 0x10)
      {
        time_sync();
        write_ioreg(REG_IE, value);
        time_reschedule(1);
      }
#endif
      /* fall through */
    case REG_IME:
      write_ioreg(ioreg, value);
      return check_interrupt();

    // Read-only registers
    case REG_P1:
    case REG_VCOUNT:
      break;  // Do nothing

    // Invalid I/O locations that read as zero must not retain writes.
    case 0x09B: // 0x136
    case 0x0A1: // 0x142
    case 0x0AD: // 0x15A
    case 0x103: // 0x206
    case 0x105: // 0x20A
    case 0x181: // 0x302
      break;

    case REG_WAITCNT:
      write_ioreg(REG_WAITCNT, value);
      reload_timing_info();
#if defined(N64) && defined(HAVE_DYNAREC)
      if (code_timing() && dynarec_enable)
      {
        /* Not here: this may be in the middle of an STM, whose block goes on. The next lookup does it. */
        rom_flush_wanted = true;
        return CPU_ALERT_SMC;           /* which will be at once, normally */
      }
#endif
      break;

    // Registers without side effects
    default:
      if (ioreg < 0x200)
        write_ioreg(ioreg, value);
      break;
  }

  return CPU_ALERT_NONE;
}

cpu_alert_type function_cc write_io_register8(u32 address, u32 value)
{
  address &= 0xffffff;
  if (address == 0x301) {
    if (value & 1)
      reg[CPU_HALT_STATE] = CPU_STOP;
    else
      reg[CPU_HALT_STATE] = CPU_HALT;
    return CPU_ALERT_HALT;
  }

  // Partial 16 bit write, treat like a regular merge-write
  if (address < 0x400) {
    if (address & 1)
      value = (value << 8) | (read_ioreg(address >> 1) & 0x00ff);
    else
      value = (value & 0xff) | (read_ioreg(address >> 1) & 0xff00);
    return write_io_register16(address & ~1U, value);
  }

  return CPU_ALERT_NONE;
}

cpu_alert_type function_cc write_io_register32(u32 address, u32 value)
{
  address &= 0xfffffc;
  // Handle sound FIFO data write
  if (address == 0xA0) {
    sound_timer_queue32(0, value);
    return CPU_ALERT_NONE;
  }
  else if (address == 0xA4) {
    sound_timer_queue32(1, value);
    return CPU_ALERT_NONE;
  }

  // Perform two 16 bit writes. Low part goes first apparently.
  // Some Count+Control DMA writes use 32 bit, so control must be last.
  cpu_alert_type allow = write_io_register16(address, value & 0xFFFF);
  cpu_alert_type alhigh = write_io_register16(address + 2, value >> 16);
  return allow | alhigh;
}

#define write_palette8(address, value)                                        \
{                                                                             \
  PAL_CHANGES();                                                              \
  u32 aladdr = address & ~1U;                                                 \
  PAL_NOTED(aladdr);                                                          \
  u16 val16 = (value << 8) | value;                                           \
  address16(palette_ram, aladdr) = eswap16(val16);                            \
  palette_ram_converted[aladdr >> 1] = convert_palette(val16);                \
}

#define write_palette16(address, value)                                       \
{                                                                             \
  PAL_CHANGES();                                                              \
  u32 palette_address = address;                                              \
  PAL_NOTED(palette_address);                                                 \
  address16(palette_ram, palette_address) = eswap16(value);                   \
  value = convert_palette(value);                                             \
  palette_ram_converted[palette_address >> 1] = value;                        \
}                                                                             \

#define write_palette32(address, value)                                       \
{                                                                             \
  PAL_CHANGES();                                                              \
  u32 palette_address = address;                                              \
  PAL_NOTED(palette_address | 0x8000);                                        \
  u32 value_high = value >> 16;                                               \
  u32 value_low = value & 0xFFFF;                                             \
  address32(palette_ram, palette_address) = eswap32(value);                   \
  value_high = convert_palette(value_high);                                   \
  palette_ram_converted[(palette_address >> 1) + 1] = value_high;             \
  value_low = convert_palette(value_low);                                     \
  palette_ram_converted[palette_address >> 1] = value_low;                    \
}                                                                             \


#ifdef N64
/* The same colours, but how they look has changed */
void colours_again(void)
{
  u32 i;
  for (i = 0; i < 512; i++)
    palette_ram_converted[i] = convert_palette(readaddress16(palette_ram, i * 2));
  reg[PAL_UPDATED] = 1;
  reg[PAL_NOTES] = 99;
}
#endif

u32 backup_writes;      /* counts save memory changes, so the platform knows when to store them */

void function_cc write_backup(u32 address, u32 value)
{
  value &= 0xFF;

  if(backup_type == BACKUP_EEPROM)
  {
    if(!backup_type_eeprom_guessed || eeprom_really_used)
      return;
    /* See read_backup(): a real SRAM/flash write overrides a guessed type. */
    backup_type = BACKUP_UNKN;
  }

  if(backup_type == BACKUP_UNKN)
    backup_type = BACKUP_SRAM;

  // gamepak SRAM or Flash ROM
  if((address == 0x5555) && (flash_mode != FLASH_WRITE_MODE))
  {
    if((flash_command_position == 0) && (value == 0xAA))
    {
      backup_type = BACKUP_FLASH;
      flash_command_position = 1;
    }

    if(flash_command_position == 2)
    {
      switch(value)
      {
        case 0x90:
          // Enter ID mode, this also tells the emulator that we're using
          // flash, not SRAM

          if(flash_mode == FLASH_BASE_MODE)
            flash_mode = FLASH_ID_MODE;

          break;

        case 0x80:
          // Enter erase mode
          if(flash_mode == FLASH_BASE_MODE)
            flash_mode = FLASH_ERASE_MODE;
          break;

        case 0xF0:
          // Terminate ID mode
          if(flash_mode == FLASH_ID_MODE)
            flash_mode = FLASH_BASE_MODE;
          break;

        case 0xA0:
          // Write mode
          if(flash_mode == FLASH_BASE_MODE)
            flash_mode = FLASH_WRITE_MODE;
          break;

        case 0xB0:
          // Bank switch
          // Here the chip is now officially 128KB.
          flash_bank_cnt = FLASH_SIZE_128KB;
          if(flash_mode == FLASH_BASE_MODE)
            flash_mode = FLASH_BANKSWITCH_MODE;
          break;

        case 0x10:
          // Erase chip
          if(flash_mode == FLASH_ERASE_MODE)
          {
            memset(gamepak_backup, 0xFF, 1024 * 128);
            backup_writes++;
            flash_mode = FLASH_BASE_MODE;
          }
          break;

        default:
          break;
      }
      flash_command_position = 0;
    }
    if(backup_type == BACKUP_SRAM)
      gamepak_backup[0x5555] = value;
  }
  else

  if((address == 0x2AAA) && (value == 0x55) &&
   (flash_command_position == 1))
    flash_command_position = 2;
  else
  {
    if((flash_command_position == 2) &&
     (flash_mode == FLASH_ERASE_MODE) && (value == 0x30))
    {
      // Erase sector
      u32 fulladdr = (address & 0xF000) + 64*1024*flash_bank_num;
      memset(&gamepak_backup[fulladdr], 0xFF, 1024 * 4);
      backup_writes++;
      flash_mode = FLASH_BASE_MODE;
      flash_command_position = 0;
    }
    else

    if((flash_command_position == 0) &&
     (flash_mode == FLASH_BANKSWITCH_MODE) && (address == 0x0000) &&
     (flash_bank_cnt == FLASH_SIZE_128KB))
    {
      flash_bank_num = value & 1;
      flash_mode = FLASH_BASE_MODE;
    }
    else

    if((flash_command_position == 0) && (flash_mode == FLASH_WRITE_MODE))
    {
      // Write value to flash ROM
      u32 fulladdr = address + 64*1024*flash_bank_num;
      gamepak_backup[fulladdr] = value;
      backup_writes++;
      flash_mode = FLASH_BASE_MODE;
#ifdef LAZY_EVENTS
      /* The real chip needs 20 us for that, and the game can do nothing but wait. Let the time pass here (up to the next
         stop), because otherwise the game does half as much again in each frame, more than a stock N64 can manage. */
      {
         s32 left = (s32)reg[CYCLES_LEFT];
         reg[CYCLES_LEFT] = left - MIN(MAX(left, 0), 336);
      }
#endif
    }
    else

    if(backup_type == BACKUP_SRAM)
    {
      // Write value to SRAM
      gamepak_backup[address] = value;
      backup_writes++;
    }
  }
}

#define write_backup8()                                                       \
  write_backup(address & 0xFFFF, value)                                       \

#define write_backup16()                                                      \

#define write_backup32()                                                      \

#define write_vram8()                                                         \
  address &= ~0x01;                                                           \
  address16(vram, address) = eswap16((value << 8) | value)                    \

#define write_vram16()                                                        \
  address16(vram, address) = eswap16(value)                                   \

#define write_vram32()                                                        \
  address32(vram, address) = eswap32(value)                                   \

// RTC code derived from VBA's (due to lack of any real publically available
// documentation...)

#define RTC_DISABLED                  0
#define RTC_IDLE                      1
#define RTC_COMMAND                   2
#define RTC_OUTPUT_DATA               3
#define RTC_INPUT_DATA                4

typedef enum
{
  RTC_COMMAND_RESET            = 0x60,
  RTC_COMMAND_WRITE_STATUS     = 0x62,
  RTC_COMMAND_READ_STATUS      = 0x63,
  RTC_COMMAND_OUTPUT_TIME_FULL = 0x65,
  RTC_COMMAND_OUTPUT_TIME      = 0x67
} rtc_command_type;

#define RTC_WRITE_TIME                0
#define RTC_WRITE_TIME_FULL           1
#define RTC_WRITE_STATUS              2

static bool rtc_enabled = false, rumble_enabled = false;

// I/O registers (for RTC, rumble, etc), and what the clock chip is doing. Some games (Crystal Advance Redux) read the clock in every
// frame, bit by bit, with some 450 writes. mips_gpio_write in mips_stub.S does the usual ones and knows this layout.
struct
{
  u32 same_address, same_value;         // the last write, if doing it again would change nothing
  u32 data, direction, control;         // the registers at 0xC4, 0xC6 and 0xC8
  u32 state, bits;                      // RTC_...; how many are still to come
  u16 *seen;                            // where the game reads the data register: in the page of ROM, if that is loaded
  u64 shift;                            // the data itself
} gpio __attribute__((aligned(16)));
static u16 gpio_unseen;

#define rtc_state      gpio.state
#define rtc_data       gpio.shift
#define rtc_data_bits  gpio.bits
u32 rtc_write_mode;
u32 rtc_command;
u32 rtc_status = 0x40;
s32 rtc_bit_count;

static u8 encode_bcd(u8 value)
{
  int l = 0;
  int h = 0;

  value = value % 100;
  l = value % 10;
  h = value / 10;

  return h * 16 + l;
}

void update_gpio_romregs() {            // the page came or went, or something else than the data has changed
  gpio.seen = &gpio_unseen;
  if (rtc_enabled || rumble_enabled) {
    // Update the registers in the ROM mapped buffer.
    u8 *map = memory_map_read[0x8000000 >> 15];
    if (map) {
      if (gpio.control) {
        // Registers are visible, readable:
        gpio.seen = &address16(map, 0xC4);
        address16(map, 0xC4) = eswap16(gpio.data);
        address16(map, 0xC6) = eswap16(gpio.direction);
        address16(map, 0xC8) = eswap16(gpio.control);
      } else {
        // Registers are write-only, just read out zero
        address16(map, 0xC4) = 0;
        address16(map, 0xC6) = 0;
        address16(map, 0xC8) = 0;
      }
    }
  }
}

#define GPIO_RTC_CLK   0x1
#define GPIO_RTC_DAT   0x2
#define GPIO_RTC_CSS   0x4

static void write_rtc(u8 old, u8 new)
{
  // RTC works using a high CS and falling edge capture for the clock signal.
  if (!(new & GPIO_RTC_CSS)) {
    // Chip select is down, reset the RTC protocol. And do not process input.
    rtc_state = RTC_IDLE;
    rtc_command = 0;
    rtc_bit_count = 0;
    return;
  }

  // CS low to high transition!
  if (!(old & GPIO_RTC_CSS))
    rtc_state = RTC_COMMAND;

  // Capture data on raising edge
  if (!(old & GPIO_RTC_CLK) && (new & GPIO_RTC_CLK)) {
    // Advance clock state, input/ouput data.
    switch (rtc_state) {
    case RTC_COMMAND:
      rtc_command <<= 1;
      rtc_command |= ((new >> 1) & 1);
      // 8 bit command read, process:
      if (++rtc_bit_count == 8) {
        switch (rtc_command) {
        case RTC_COMMAND_RESET:
        case RTC_COMMAND_WRITE_STATUS:
          rtc_state = RTC_INPUT_DATA;
          rtc_data = 0;
          rtc_data_bits = 8;
          rtc_write_mode = RTC_WRITE_STATUS;
          break;
        case RTC_COMMAND_READ_STATUS:
          rtc_state = RTC_OUTPUT_DATA;
          rtc_data_bits = 8;
          rtc_data = rtc_status;
          break;
        case RTC_COMMAND_OUTPUT_TIME_FULL:
          {
            platform_time current_time;
            platform_get_time(&current_time);

            rtc_state = RTC_OUTPUT_DATA;
            rtc_data_bits = 56;
            rtc_data = ((u64)encode_bcd(current_time.year)) |
                       ((u64)encode_bcd(current_time.month)<< 8) |
                       ((u64)encode_bcd(current_time.day) << 16) |
                       ((u64)encode_bcd(current_time.weekday) << 24) |
                       ((u64)encode_bcd(current_time.hour) << 32) |
                       ((u64)encode_bcd(current_time.minute)  << 40) |
                       ((u64)encode_bcd(current_time.second)  << 48);
          }
          break;
        case RTC_COMMAND_OUTPUT_TIME:
          {
            platform_time current_time;
            platform_get_time(&current_time);

            rtc_state = RTC_OUTPUT_DATA;
            rtc_data_bits = 24;
            rtc_data = (encode_bcd(current_time.hour)) |
                       (encode_bcd(current_time.minute) << 8) |
                       (encode_bcd(current_time.second) << 16);
          }
          break;
        };
        rtc_bit_count = 0;
      }
      break;

    case RTC_INPUT_DATA:
      rtc_data <<= 1;
      rtc_data |= ((new >> 1) & 1);
      rtc_data_bits--;
      if (!rtc_data_bits) {
        rtc_status = rtc_data; // HACK: assuming write status here.
        rtc_state = RTC_IDLE;
      }
      break;

    case RTC_OUTPUT_DATA:
      // Output the next bit from rtc_data
      if (!(gpio.direction & 0x2)) {
        // Only output if the port is set to OUT!
        u32 bit = rtc_data & 1;
        gpio.data = (new & ~0x2) | ((bit) << 1);
      }
      rtc_data >>= 1;
      rtc_data_bits--;

      if (!rtc_data_bits)
        rtc_state = RTC_IDLE;   // Finish transmission!

      break;
    };
  }
}

void write_rumble(bool oldv, bool newv) {
}

void function_cc write_gpio(u32 address, u32 value) {
  u32 prev_value = gpio.data;

  if (address == 0xC4) {
    // Any writes do not affect input pins:
    gpio.data = (gpio.data & ~gpio.direction) | (value & gpio.direction);

    // If the game has an RTC, ensure it gets the data
    if (rtc_enabled && (prev_value & 0x7) != (gpio.data & 0x7))
      write_rtc(prev_value & 0x7, gpio.data & 0x7);

    if (rumble_enabled && (prev_value & 0x8) != (gpio.data & 0x8))
      write_rumble(prev_value & 0x8, gpio.data & 0x8);

    *gpio.seen = eswap16(gpio.data);
    return;
  }

  gpio.same_address = 0;
  if (address == 0xC6)
    gpio.direction = value & 0xF;
  else if (address == 0xC8)   /* I/O port control */
    gpio.control = value & 1;
  else
    return;
  update_gpio_romregs();
}

#define write_gpio8()                                                         \

#define write_gpio16()                                                        \
  write_gpio(address & 0xFF, value)                                           \

#define write_gpio32()                                                        \

#define write_memory(type)                                                    \
  switch(address >> 24)                                                       \
  {                                                                           \
    case 0x02:                                                                \
      /* external work RAM */                                                 \
      address##type(ewram, (address & 0x3FFFF)) = eswap##type(value);         \
      break;                                                                  \
                                                                              \
    case 0x03:                                                                \
      /* internal work RAM */                                                 \
      address##type(iwram, (address & 0x7FFF) + 0x8000) = eswap##type(value); \
      break;                                                                  \
                                                                              \
    case 0x04:                                                                \
      /* I/O registers */                                                     \
      return write_io_register##type(address, value);                         \
                                                                              \
    case 0x05:                                                                \
      /* palette RAM */                                                       \
      write_palette##type(address & 0x3FF, value);                            \
      break;                                                                  \
                                                                              \
    case 0x06:                                                                \
      /* VRAM */                                                              \
      address &= 0x1FFFF;                                                     \
      if(address >= 0x18000)                                                  \
        address -= 0x8000;                                                    \
                                                                              \
      VRAM_CHANGES();                                                         \
      VRAM_CHANGED(address);                                                  \
      write_vram##type();                                                     \
      break;                                                                  \
                                                                              \
    case 0x07:                                                                \
      /* OAM RAM */                                                           \
      if (type != 8) {                                                        \
        OAM_CHANGES();                                                        \
        address##type(oam_ram, address & 0x3FF) = eswap##type(value);         \
      }                                                                       \
      break;                                                                  \
                                                                              \
    case 0x08:                                                                \
      /* gamepak ROM or RTC */                                                \
      write_gpio##type();                                                     \
      break;                                                                  \
                                                                              \
    case 0x09:                                                                \
    case 0x0A:                                                                \
    case 0x0B:                                                                \
    case 0x0C:                                                                \
      /* gamepak ROM space */                                                 \
      break;                                                                  \
                                                                              \
    case 0x0D:                                                                \
      write_eeprom##type(address, value);                                     \
      break;                                                                  \
                                                                              \
    case 0x0E:                                                                \
      write_backup##type();                                                   \
      break;                                                                  \
  }                                                                           \

u32 function_cc read_memory8(u32 address)
{
  u8 value;
  read_memory(8);
  return value;
}

u32 function_cc read_memory8s(u32 address) {
  return (u32)((s8)read_memory8(address));
}

u16 function_cc read_memory16_signed(u32 address)
{
  u16 value;

  if(address & 0x01)
    return (s8)read_memory8(address);

  read_memory(16);

  return value;
}

u32 function_cc read_memory16s(u32 address) {
  return (u32)((s16)read_memory16_signed(address));
}

// unaligned reads are actually 32bit

u32 function_cc read_memory16(u32 address)
{
  u32 value;
  bool unaligned = (address & 0x01);
  address &= ~0x01;
  read_memory(16);
  if (unaligned) {
    ror(value, value, 8);
  }

  return value;
}


u32 function_cc read_memory32(u32 address)
{
  u32 value;
  u32 rotate = (address & 0x03) * 8;
  address &= ~0x03;
  read_memory(32);
  ror(value, value, rotate);
  return value;
}

cpu_alert_type function_cc write_memory8(u32 address, u8 value)
{
  write_memory(8);
  return CPU_ALERT_NONE;
}

cpu_alert_type function_cc write_memory16(u32 address, u16 value)
{
  write_memory(16);
  return CPU_ALERT_NONE;
}

cpu_alert_type function_cc write_memory32(u32 address, u32 value)
{
  write_memory(32);
  return CPU_ALERT_NONE;
}

typedef struct
{
   char gamepak_code[5];
   u16 flags;
   u32 idle_loop_target_pc;
   u32 translation_gate_target_1;
   u32 translation_gate_target_2;
   u32 translation_gate_target_3;
} ini_t;

#define FLAGS_FLASH_128KB    0x0100   // Forces 128KB flash.
#define FLAGS_RUMBLE         0x0200   // Enables GPIO3 rumble support.
#define FLAGS_RTC            0x0400   // Enables RTC support by default.
#define FLAGS_EEPROM         0x0800   // Forces EEPROM storage.

#define FLAGS_SERIAL         0x8000   // Configure a serial mode by default.
#define FLAGS_SERIAL_MASK    0x00FF

#define FLAGS_GBA_PLAYER     0x0000   // Enables GBA Player rumble support.
#define FLAGS_RFU            0x0001   // Enables Wireless Adapter (via serial).
#define FLAGS_SERIAL_POKE    0x0002   // Serial link cable (emulation mode).
#define FLAGS_SERIAL_AW1     0x0003
#define FLAGS_SERIAL_AW2     0x0004

#include "gba_over.h"

static void load_game_config_over(const char *gamecode)
{
  unsigned i = 0;
  is_known_game = false;

  for (i = 0; i < sizeof(gbaover)/sizeof(gbaover[0]); i++)
  {
     if (strcmp(gbaover[i].gamepak_code, gamecode) != 0)
        continue;

     printf("gamepak code match for : %s\n", gbaover[i].gamepak_code);
     is_known_game = true;

     if (gbaover[i].idle_loop_target_pc != 0)
        idle_loop_target_pc = gbaover[i].idle_loop_target_pc;

     if (gbaover[i].flags & FLAGS_FLASH_128KB) {
       flash_device_id = FLASH_DEVICE_SANYO_128KB;
       flash_bank_cnt = FLASH_SIZE_128KB;
     }

     if (gbaover[i].flags & FLAGS_RTC)
       rtc_enabled = true;

     if (gbaover[i].flags & FLAGS_RUMBLE)
       rumble_enabled = true;

     if (gbaover[i].flags & FLAGS_EEPROM)
       backup_type_reset = BACKUP_EEPROM;

     if (serial_mode == SERIAL_MODE_AUTO && (gbaover[i].flags & FLAGS_SERIAL))
     {
       u32 m = gbaover[i].flags & FLAGS_SERIAL_MASK;
       serial_mode = m + 1;   // Maintain the serial mode list consistently.
     }

     if (gbaover[i].translation_gate_target_1 != 0)
     {
        translation_gate_target_pc[translation_gate_targets] = gbaover[i].translation_gate_target_1;
        translation_gate_targets++;
     }

     if (gbaover[i].translation_gate_target_2 != 0)
     {
        translation_gate_target_pc[translation_gate_targets] = gbaover[i].translation_gate_target_2;
        translation_gate_targets++;
     }

     if (gbaover[i].translation_gate_target_3 != 0)
     {
        translation_gate_target_pc[translation_gate_targets] = gbaover[i].translation_gate_target_3;
        translation_gate_targets++;
     }
  }
}

// DMA memory regions can be one of the following:
// IWRAM - 32kb offset from the contiguous iwram region.
// EWRAM - also contiguous but with self modifying code check mirror.
// VRAM - 96kb offset from the contiguous vram region, should take care
// Palette RAM - Converts palette entries when written to.
// OAM RAM - Sets OAM modified flag to true.
// I/O registers - Uses the I/O register function.
// of mirroring properly.
// Segmented RAM/ROM - a region >= 32kb, the translated address has to
//  be reloaded if it wraps around the limit (cartride ROM)
// Ext - should be handled by the memory read/write function.

// The following map determines the region of each (assumes DMA access
// is not done out of bounds)

typedef enum
{
  DMA_REGION_IWRAM        = 0,
  DMA_REGION_EWRAM        = 1,
  DMA_REGION_VRAM         = 2,
  DMA_REGION_PALETTE_RAM  = 3,
  DMA_REGION_OAM_RAM      = 4,
  DMA_REGION_IO           = 5,
  DMA_REGION_EXT          = 6,
  DMA_REGION_GAMEPAK      = 7,
  DMA_REGION_BUS          = 8,
  DMA_REGION_COUNT        = 9
} dma_region_type;

const dma_region_type dma_region_map[17] =
{
  DMA_REGION_BUS,           // 0x00 - BUS
  DMA_REGION_BUS,           // 0x01 - BUS
  DMA_REGION_EWRAM,         // 0x02 - EWRAM
  DMA_REGION_IWRAM,         // 0x03 - IWRAM
  DMA_REGION_IO,            // 0x04 - I/O registers
  DMA_REGION_PALETTE_RAM,   // 0x05 - palette RAM
  DMA_REGION_VRAM,          // 0x06 - VRAM
  DMA_REGION_OAM_RAM,       // 0x07 - OAM RAM
  DMA_REGION_GAMEPAK,       // 0x08 - gamepak ROM
  DMA_REGION_GAMEPAK,       // 0x09 - gamepak ROM
  DMA_REGION_GAMEPAK,       // 0x0A - gamepak ROM
  DMA_REGION_GAMEPAK,       // 0x0B - gamepak ROM
  DMA_REGION_GAMEPAK,       // 0x0C - gamepak ROM
  DMA_REGION_EXT,           // 0x0D - EEPROM
  DMA_REGION_EXT,           // 0x0E - gamepak SRAM/flash ROM
  DMA_REGION_EXT,           // 0x0F - gamepak SRAM/flash ROM
  DMA_REGION_BUS            // 0x10 - Out of region (assuming open bus)
};

#define dma_print(src_op, dest_op, tfsize)                                    \
  printf("dma from %x (%s) to %x (%s) for %x (%s) (%d) (pc %x)\n",            \
   src_ptr, #src_op, dest_ptr, #dest_op, length, #tfsize,                     \
   dma->irq, reg[15]);                                                        \

#define dma_oam_ram_dest()                                                    \
  reg[OAM_UPDATED] = 1                                                        \

#define dma_touch_src(what)
#define dma_touch_dest(what) what##_CHANGES();
#define dma_vars_oam_ram(type) dma_touch_##type(OAM)

#define dma_vars_iwram(type)
#define dma_vars_ewram(type)
#define dma_vars_io(type)
#define dma_vars_vram(type) dma_touch_##type(VRAM)
#define dma_vars_palette_ram(type)
#define dma_vars_bus(type)
#define dma_vars_ext(type)

#define dma_oam_ram_src()

/* What is left of the transfer, or if it goes backwards everything up to here */
#define dma_gamepak_load(type, left)                                          \
  (type##_strd < 0 ?                                                          \
   gamepak_for(type##_ptr & -(1 << ROM_STEP), 1 << ROM_STEP) :                \
   gamepak_for(type##_ptr, type##_strd * (left) + 4))                         \

#define dma_vars_gamepak(type)                                                \
  u32 type##_new_region;                                                      \
  u32 type##_current_region = type##_ptr >> ROM_STEP;                         \
  u8 *type##_address_block = memory_map_read[type##_ptr >> 15];               \
  if(type##_address_block == NULL)                                            \
  {                                                                           \
    if((type##_ptr & 0x1FFFFFF) >= gamepak_size)                              \
      break;                                                                  \
    type##_address_block = dma_gamepak_load(type, length);                    \
  }                                                                           \

#define dma_gamepak_check_region(type)                                        \
  type##_new_region = (type##_ptr >> ROM_STEP);                               \
  if(type##_new_region != type##_current_region)                              \
  {                                                                           \
    type##_current_region = type##_new_region;                                \
    type##_address_block = memory_map_read[type##_ptr >> 15];                 \
    if(type##_address_block == NULL)                                          \
      type##_address_block = dma_gamepak_load(type, length - i);              \
  }                                                                           \

#ifdef N64              /* dma_transfer() looks at the whole range */
#define dma_smc_check(tag)
#else
#define dma_smc_check(tag)  if (tag) alerts |= CPU_ALERT_SMC;
#endif

#define dma_read_iwram(type, tfsize)                                          \
  read_value = readaddress##tfsize(iwram + 0x8000, type##_ptr & 0x7FFF)       \

#define dma_read_vram(type, tfsize) {                                         \
  u32 rdaddr = type##_ptr & 0x1FFFF;                                          \
  if (rdaddr >= 0x18000) rdaddr -= 0x8000;                                    \
  read_value = readaddress##tfsize(vram, rdaddr);                             \
}

#define dma_read_io(type, tfsize)                                             \
  read_value = readaddress##tfsize(io_registers, type##_ptr & 0x3FF)          \

#define dma_read_oam_ram(type, tfsize)                                        \
  read_value = readaddress##tfsize(oam_ram, type##_ptr & 0x3FF)               \

#define dma_read_palette_ram(type, tfsize)                                    \
  read_value = readaddress##tfsize(palette_ram, type##_ptr & 0x3FF)           \

#define dma_read_ewram(type, tfsize)                                          \
  read_value = readaddress##tfsize(ewram, type##_ptr & 0x3FFFF)               \

#define dma_read_gamepak(type, tfsize)                                        \
  dma_gamepak_check_region(type);                                             \
  read_value = readaddress##tfsize(type##_address_block,                      \
   type##_ptr & 0x7FFF)                                                       \

// DMAing from the BIOS/open zone causes previous DMA values to be read

#define dma_read_bus(type, tfsize)

#define dma_read_ext(type, tfsize)                                            \
  read_value = read_memory##tfsize(type##_ptr)                                \

#define dma_write_iwram(type, tfsize)                                         \
  address##tfsize(iwram + 0x8000, type##_ptr & 0x7FFF) =                      \
                                          eswap##tfsize(read_value);          \
  dma_smc_check(address##tfsize(iwram, type##_ptr & 0x7FFF))                  \

#define dma_write_vram(type, tfsize) {                                        \
  u32 wraddr = type##_ptr & 0x1FFFF;                                          \
  if (wraddr >= 0x18000) wraddr -= 0x8000;                                    \
  VRAM_CHANGED(wraddr);                                                       \
  address##tfsize(vram, wraddr) = eswap##tfsize(read_value);                  \
}

#define dma_write_io(type, tfsize)                                            \
  alerts |= write_io_register##tfsize(type##_ptr, read_value)                 \

#define dma_write_oam_ram(type, tfsize)                                       \
  address##tfsize(oam_ram, type##_ptr & 0x3FF) = eswap##tfsize(read_value)    \

#define dma_write_palette_ram(type, tfsize)                                   \
  write_palette##tfsize(type##_ptr & 0x3FF, read_value)                       \

#define dma_write_ext(type, tfsize)                                           \
  write_memory##tfsize(type##_ptr, read_value)                                \

#define dma_write_ewram(type, tfsize)                                         \
  address##tfsize(ewram, type##_ptr & 0x3FFFF) = eswap##tfsize(read_value);   \
  dma_smc_check(address##tfsize(ewram, (type##_ptr & 0x3FFFF) + 0x40000))     \

#define print_line()                                                          \
  dma_print(src_op, dest_op, tfsize);                                         \

#define dma_tfloop(src_region_type, dest_region_type, src_op, dest_op, tfsize)\
{                                                                             \
  dma_vars_##src_region_type(src);                                            \
  dma_vars_##dest_region_type(dest);                                          \
                                                                              \
  for(i = 0; i < length; i++)                                                 \
  {                                                                           \
    dma_read_##src_region_type(src, tfsize);                                  \
    dma_write_##dest_region_type(dest, tfsize);                               \
    src_ptr += src_op;                                                        \
    dest_ptr += dest_op;                                                      \
  }                                                                           \
  break;                                                                      \
}                                                                             \

#define dma_tf_loop_builder(tfsize)                                           \
                                                                              \
cpu_alert_type dma_tf_loop##tfsize(                                           \
  u32 src_ptr, u32 dest_ptr, int src_strd, int dest_strd,                     \
  bool wb, u32 length, dma_transfer_type *dma)                                \
{                                                                             \
  u32 i;                                                                      \
  u32 read_value = dma_bus_val;                                               \
  cpu_alert_type alerts = CPU_ALERT_NONE;                                     \
  u32 src_region = MIN(src_ptr >> 24, 16);                                    \
  u32 dest_region = MIN(dest_ptr >> 24, 16);                                  \
  dma_region_type src_region_type = dma_region_map[src_region];               \
  dma_region_type dest_region_type = dma_region_map[dest_region];             \
                                                                              \
  switch(src_region_type + dest_region_type * DMA_REGION_COUNT)               \
  {                                                                           \
    default:                                                                  \
      /* Do nothing (read-only destination or unmapped area...) */            \
      return CPU_ALERT_NONE;                                                  \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_IWRAM * DMA_REGION_COUNT:                \
      dma_tfloop(bus, iwram, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_IWRAM * DMA_REGION_COUNT:              \
      dma_tfloop(iwram, iwram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_IWRAM * DMA_REGION_COUNT:              \
      dma_tfloop(ewram, iwram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_IWRAM * DMA_REGION_COUNT:               \
      dma_tfloop(vram, iwram, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_IWRAM * DMA_REGION_COUNT:        \
      dma_tfloop(palette_ram, iwram, src_strd, dest_strd, tfsize);            \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_IWRAM * DMA_REGION_COUNT:            \
      dma_tfloop(oam_ram, iwram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_IWRAM * DMA_REGION_COUNT:                 \
      dma_tfloop(io, iwram, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_IWRAM * DMA_REGION_COUNT:            \
      dma_tfloop(gamepak, iwram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_IWRAM * DMA_REGION_COUNT:                \
      dma_tfloop(ext, iwram, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_EWRAM * DMA_REGION_COUNT:                \
      dma_tfloop(bus, ewram, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_EWRAM * DMA_REGION_COUNT:              \
      dma_tfloop(iwram, ewram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_EWRAM * DMA_REGION_COUNT:              \
      dma_tfloop(ewram, ewram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_EWRAM * DMA_REGION_COUNT:               \
      dma_tfloop(vram, ewram, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_EWRAM * DMA_REGION_COUNT:        \
      dma_tfloop(palette_ram, ewram, src_strd, dest_strd, tfsize);            \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_EWRAM * DMA_REGION_COUNT:            \
      dma_tfloop(oam_ram, ewram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_EWRAM * DMA_REGION_COUNT:                 \
      dma_tfloop(io, ewram, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_EWRAM * DMA_REGION_COUNT:            \
      dma_tfloop(gamepak, ewram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_EWRAM * DMA_REGION_COUNT:                \
      dma_tfloop(ext, ewram, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_VRAM * DMA_REGION_COUNT:                 \
      dma_tfloop(bus, vram, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_VRAM * DMA_REGION_COUNT:               \
      dma_tfloop(iwram, vram, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_VRAM * DMA_REGION_COUNT:               \
      dma_tfloop(ewram, vram, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_VRAM * DMA_REGION_COUNT:                \
      dma_tfloop(vram, vram, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_VRAM * DMA_REGION_COUNT:         \
      dma_tfloop(palette_ram, vram, src_strd, dest_strd, tfsize);             \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_VRAM * DMA_REGION_COUNT:             \
      dma_tfloop(oam_ram, vram, src_strd, dest_strd, tfsize);                 \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_VRAM * DMA_REGION_COUNT:                  \
      dma_tfloop(io, vram, src_strd, dest_strd, tfsize);                      \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_VRAM * DMA_REGION_COUNT:             \
      dma_tfloop(gamepak, vram, src_strd, dest_strd,tfsize);                  \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_VRAM * DMA_REGION_COUNT:                 \
      dma_tfloop(ext, vram, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:          \
      dma_tfloop(bus, palette_ram, src_strd, dest_strd, tfsize);              \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:        \
      dma_tfloop(iwram, palette_ram, src_strd, dest_strd, tfsize);            \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:        \
      dma_tfloop(ewram, palette_ram, src_strd, dest_strd, tfsize);            \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:         \
      dma_tfloop(vram, palette_ram, src_strd, dest_strd, tfsize);             \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:  \
      dma_tfloop(palette_ram, palette_ram, src_strd, dest_strd, tfsize);      \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:      \
      dma_tfloop(oam_ram, palette_ram, src_strd, dest_strd, tfsize);          \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:           \
      dma_tfloop(io, palette_ram, src_strd, dest_strd, tfsize);               \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:      \
      dma_tfloop(gamepak, palette_ram, src_strd, dest_strd, tfsize);          \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_PALETTE_RAM * DMA_REGION_COUNT:          \
      dma_tfloop(ext, palette_ram, src_strd, dest_strd, tfsize);              \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:              \
      dma_tfloop(bus, oam_ram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:            \
      dma_tfloop(iwram, oam_ram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:            \
      dma_tfloop(ewram, oam_ram, src_strd, dest_strd, tfsize);                \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:             \
      dma_tfloop(vram, oam_ram, src_strd, dest_strd, tfsize);                 \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:      \
      dma_tfloop(palette_ram, oam_ram, src_strd, dest_strd, tfsize);          \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:          \
      dma_tfloop(oam_ram, oam_ram, src_strd, dest_strd, tfsize);              \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:               \
      dma_tfloop(io, oam_ram, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:          \
      dma_tfloop(gamepak, oam_ram, src_strd, dest_strd, tfsize);              \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_OAM_RAM * DMA_REGION_COUNT:              \
      dma_tfloop(ext, oam_ram, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_IO * DMA_REGION_COUNT:                   \
      dma_tfloop(bus, io, src_strd, dest_strd, tfsize);                       \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_IO * DMA_REGION_COUNT:                 \
      dma_tfloop(iwram, io, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_IO * DMA_REGION_COUNT:                 \
      dma_tfloop(ewram, io, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_IO * DMA_REGION_COUNT:                  \
      dma_tfloop(vram, io, src_strd, dest_strd, tfsize);                      \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_IO * DMA_REGION_COUNT:           \
      dma_tfloop(palette_ram, io, src_strd, dest_strd, tfsize);               \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_IO * DMA_REGION_COUNT:               \
      dma_tfloop(oam_ram, io, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_IO * DMA_REGION_COUNT:                    \
      dma_tfloop(io, io, src_strd, dest_strd, tfsize);                        \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_IO * DMA_REGION_COUNT:               \
      dma_tfloop(gamepak, io, src_strd, dest_strd, tfsize);                   \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_IO * DMA_REGION_COUNT:                   \
      dma_tfloop(ext, io, src_strd, dest_strd, tfsize);                       \
                                                                              \
    case DMA_REGION_BUS + DMA_REGION_EXT * DMA_REGION_COUNT:                  \
      dma_tfloop(bus, ext, src_strd, dest_strd, tfsize);                      \
                                                                              \
    case DMA_REGION_IWRAM + DMA_REGION_EXT * DMA_REGION_COUNT:                \
      dma_tfloop(iwram, ext, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_EWRAM + DMA_REGION_EXT * DMA_REGION_COUNT:                \
      dma_tfloop(ewram, ext, src_strd, dest_strd, tfsize);                    \
                                                                              \
    case DMA_REGION_VRAM + DMA_REGION_EXT * DMA_REGION_COUNT:                 \
      dma_tfloop(vram, ext, src_strd, dest_strd, tfsize);                     \
                                                                              \
    case DMA_REGION_PALETTE_RAM + DMA_REGION_EXT * DMA_REGION_COUNT:          \
      dma_tfloop(palette_ram, ext, src_strd, dest_strd, tfsize);              \
                                                                              \
    case DMA_REGION_OAM_RAM + DMA_REGION_EXT * DMA_REGION_COUNT:              \
      dma_tfloop(oam_ram, ext, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_IO + DMA_REGION_EXT * DMA_REGION_COUNT:                   \
      dma_tfloop(io, ext, src_strd, dest_strd, tfsize);                       \
                                                                              \
    case DMA_REGION_GAMEPAK + DMA_REGION_EXT * DMA_REGION_COUNT:              \
      dma_tfloop(gamepak, ext, src_strd, dest_strd, tfsize);                  \
                                                                              \
    case DMA_REGION_EXT + DMA_REGION_EXT * DMA_REGION_COUNT:                  \
      dma_tfloop(ext, ext, src_strd, dest_strd, tfsize);                      \
  }                                                                           \
                                                                              \
  /* Remember the last value copied in case we read from a bad zone */        \
  dma_bus_val = read_value;                                                   \
                                                                              \
  dma->source_address = src_ptr;                                              \
  if (wb)   /* Update destination pointer if requested */                     \
    dma->dest_address = dest_ptr;                                             \
                                                                              \
  return alerts;                                                              \
}                                                                             \

dma_tf_loop_builder(16);
dma_tf_loop_builder(32);

static const int dma_stride[4] = {1, -1, 0, 1};

static cpu_alert_type dma_transfer_copy(
  dma_transfer_type *dmach, u32 src_ptr, u32 dest_ptr, u32 length)
{
  if (dmach->source_direction < 3)
  {
    int dst_stride = dma_stride[dmach->dest_direction];
    int src_stride = dma_stride[dmach->source_direction];
    bool dst_wb = dmach->dest_direction < 3;

    if(dmach->length_type == DMA_16BIT)
       return dma_tf_loop16(src_ptr, dest_ptr, 2 * src_stride, 2 * dst_stride, dst_wb, length, dmach);
    else
       return dma_tf_loop32(src_ptr, dest_ptr, 4 * src_stride, 4 * dst_stride, dst_wb, length, dmach);
  }

  return CPU_ALERT_NONE;
}

/* The usual case: plain memory, both sides going up. Large pieces at a time, and a palette or a sprite table that is the same as before changes nothing. */
static u32 copy_piece(u32 from, u32 to, u32 mode, u32 left);
static u32 dma_plain(dma_transfer_type *d, u32 from, u32 to)
{
  u32 wide = d->length_type == DMA_32BIT, shift = 1 + wide, left = d->length, n;
  while (left && (n = copy_piece(from, to, wide << 26, left)))
  {
    from += n << shift;
    to += n << shift;
    left -= n;
  }
  n = d->length - left;
  if (n)
  {
    u32 last = to - (1 << shift);
    dma_bus_val = wide ? read_memory32(last) : read_memory16(last);
    d->source_address = from;
    if (d->dest_direction == DMA_INCREMENT)
      d->dest_address = to;
  }
  return n;
}

cpu_alert_type dma_transfer(unsigned dma_chan, int *usedcycles)
{
  dma_transfer_type *dmach = &dma[dma_chan];
  u32 src_ptr = 0x0FFFFFFF & dmach->source_address & (
                   dmach->length_type == DMA_16BIT ? ~1U : ~3U);
  u32 dst_ptr = 0x0FFFFFFF & dmach->dest_address & (
                   dmach->length_type == DMA_16BIT ? ~1U : ~3U);
  cpu_alert_type ret = CPU_ALERT_NONE;
  u32 tfsizes = dmach->length_type == DMA_16BIT ? 1 : 2;
  u32 byte_length = dmach->length << tfsizes;

  // Divide the DMA transaction into up to three transactions depending on
  // the source and destination memory regions.
  u32 src_end = MIN(0x10000000, src_ptr + byte_length * dma_stride[dmach->source_direction]);
  u32 dst_end = MIN(0x10000000, dst_ptr + byte_length * dma_stride[dmach->dest_direction]);

  dma_region_type src_reg0 = dma_region_map[src_ptr >> 24];
  dma_region_type src_reg1 = dma_region_map[src_end >> 24];
  dma_region_type dst_reg0 = dma_region_map[dst_ptr >> 24];
  dma_region_type dst_reg1 = dma_region_map[dst_end >> 24];

  if (src_reg0 == src_reg1 && dst_reg0 == dst_reg1)
  {
    u32 n = 0;
#ifdef N64
    if (dmach->length >= 16 && dmach->source_direction == DMA_INCREMENT && (dmach->dest_direction == DMA_INCREMENT || dmach->dest_direction == DMA_RELOAD) &&
        src_ptr >> 24 != 4 && dst_ptr >> 24 != 4)
      n = dma_plain(dmach, src_ptr, dst_ptr);
#endif
    if (n < dmach->length)
      ret = dma_transfer_copy(dmach, src_ptr + (n << tfsizes), dst_ptr + (n << tfsizes), dmach->length - n);
  }
  else if (src_reg0 == src_reg1) {
    // Source stays within the region, dest crosses over
    u32 blen0 = dma_stride[dmach->dest_direction] < 0 ?
        dst_ptr & 0xFFFFFF : 0x1000000 - (dst_ptr & 0xFFFFFF);
    u32 src1 = src_ptr + blen0 * dma_stride[dmach->source_direction];
    u32 dst1 = dst_ptr + blen0 * dma_stride[dmach->dest_direction];
    ret  = dma_transfer_copy(dmach, src_ptr, dst_ptr, blen0 >> tfsizes);
    ret |= dma_transfer_copy(dmach, src1, dst1, (byte_length - blen0) >> tfsizes);
  }
  else if (dst_reg0 == dst_reg1) {
    // Dest stays within the region, source crosses over
    u32 blen0 = dma_stride[dmach->source_direction] < 0 ?
        src_ptr & 0xFFFFFF : 0x1000000 - (src_ptr & 0xFFFFFF);
    u32 src1 = src_ptr + blen0 * dma_stride[dmach->source_direction];
    u32 dst1 = dst_ptr + blen0 * dma_stride[dmach->dest_direction];
    ret  = dma_transfer_copy(dmach, src_ptr, dst_ptr, blen0 >> tfsizes);
    ret |= dma_transfer_copy(dmach, src1, dst1, (byte_length - blen0) >> tfsizes);
  }
  // TODO: We do not cover the three-region case, seems no game uses that?
  // Lucky Luke does cross dest region due to some off-by-one error.

  if((dmach->repeat_type == DMA_NO_REPEAT) ||
   (dmach->start_type == DMA_START_IMMEDIATELY))
  {
    u32 cntrl = read_dmareg(REG_DMA0CNT_H, dma_chan);
    write_dmareg(REG_DMA0CNT_H, dma_chan, cntrl & (~0x8000));
    dmach->start_type = DMA_INACTIVE;
  }

  // Trigger an IRQ if configured to do so.
  if (dmach->irq)
    ret |= flag_interrupt(IRQ_DMA0 << dma_chan);

#if defined(N64) && defined(HAVE_DYNAREC)
  /* Over translated code: leave the running block, the next lookup compares */
  if ((dst_ptr >> 25) == 1)
  {
    u32 low = MIN(dst_ptr, dst_end), high = MAX(dst_ptr, dst_end);
    if (fastmem_code_in(low, high - low + 4))
      ret |= CPU_ALERT_SMC;
  }
#endif

  // This is an approximation for the most common case (no region cross)
  if (usedcycles)
    *usedcycles += dmach->length * (
       def_seq_cycles[src_ptr >> 24][tfsizes - 1] +
       def_seq_cycles[dst_ptr >> 24][tfsizes - 1]);

  return ret;
}

#ifdef FAST_SOUND
/* A DMA channel that feeds a sound FIFO: always four words, and always from plain memory in practice. */
void dma_sound(unsigned dma_chan, u32 channel, int *usedcycles)
{
  dma_transfer_type *d = &dma[dma_chan];
  direct_sound_struct *ds = &direct_sound_channel[channel];
  u32 from = d->source_address & 0x0FFFFFFC, page = from >> 15, i;
  const u32 *p;
  const u8 *block;

  if (d->irq || d->length != 4 || d->length_type != DMA_32BIT || d->source_direction != DMA_INCREMENT ||
      d->repeat_type == DMA_NO_REPEAT || (from & 0x7FFF) > 0x7FF0 || from < 0x02000000 || (from >= 0x04000000 && from < 0x08000000) ||
      from >= 0x0D000000)
  {
    dma_transfer(dma_chan, usedcycles);
    return;
  }
  block = memory_map_read[page];
  if (!block)
  {
    if ((from & 0x1FFF) > 0x1FF0)       /* the end of a unit (rom_units.c) */
    {
      dma_transfer(dma_chan, usedcycles);
      return;
    }
    block = gamepak_for(from, 16);
  }
  p = (const u32 *)(block + (from & 0x7FFF));
  if (!(ds->fifo_top & 15) && ds->fifo_top - ds->fifo_base <= 16)
  {
    u32 *to = (u32 *)(ds->fifo + (ds->fifo_top & (FIFO_BYTES - 1)));
    ds->fifo_top += 16;
    to[0] = p[0];
    to[1] = p[1];
    to[2] = p[2];
    to[3] = p[3];
  }
  else
    for (i = 0; i < 4; i++)
      sound_timer_queue32(channel, p[i]);
  dma_bus_val = p[3];
  d->source_address += 16;
  if (usedcycles)
    *usedcycles += 4 * (def_seq_cycles[from >> 24][1] + def_seq_cycles[4][1]);
}
#endif

/* ------------------------------------------------------------------ copies
 * CpuSet and CpuFastSet of our BIOS (core/bios-source/copy.s) come here with swi 0xF1: r0 source, r1 destination, r2 mode,
 * r3 how many are left. As many are done as fit until the next event, so interrupts still come in time. On the N64,
 * Thumb code tries swi_copy() first, which does short ones without going through the BIOS at all. */
#ifdef N64
#define fresh_line(p) __asm__ volatile(".set push\n.set mips3\ncache 0x0D, 0(%0)\n.set pop" :: "r"(p))   /* will be overwritten completely */
#else
#define fresh_line(p)
#endif

/* Where the next `bytes` from this address are, *room of them in one piece; NULL: not plain memory */
static const u8 *copy_source(u32 from, u32 bytes, u32 *room)
{
  u32 region = from >> 24, at = from & 0x7FFF;
  const u8 *block;
  *room = 0x8000 - at;
  switch (region)
  {
    case 2: case 3: case 6:
      break;
    case 5: case 7:
      *room = 0x400 - (from & 0x3FF);
      return (region == 5 ? (const u8 *)palette_ram : (const u8 *)oam_ram) + (from & 0x3FF);
    case 8: case 9: case 10: case 11: case 12:
      if ((from & 0x1FFFFFF) >= gamepak_size)
        return NULL;
      block = memory_map_read[from >> 15];
      if (!block)
      {
        block = gamepak_for(from, bytes);
        *room = (1 << ROM_STEP) - (from & ((1 << ROM_STEP) - 1));
      }
      return block + at;
    default:
      return NULL;
  }
  return memory_map_read[from >> 15] + at;
}

/* n units to video memory or work RAM. The lines are written one after the other, as the BIOS does. */
static void copy_plain(u8 *to, const u8 *from, u32 n, u32 wide, u32 fill)
{
  if (!wide && !(((u32)(uintptr_t)to | (fill ? 0 : (u32)(uintptr_t)from)) & 2) && !(n & 1) && (fill || to != from + 2))
  {
    wide = 1;                           /* pairs of halfwords */
    n >>= 1;
    if (fill)
      fill = 2;
  }
  if (wide)
  {
    u32 *d = (u32 *)to;
    const u32 *s = (const u32 *)from;
    if (fill)
    {
      u32 odd = (uintptr_t)from & 2, v = fill == 2 ? (u32)address16(from - odd, odd) * 0x10001 : *s;
      for (; n && ((uintptr_t)d & 15); n--) *d++ = v;
      for (; n >= 4; n -= 4, d += 4) { fresh_line(d); d[0] = v; d[1] = v; d[2] = v; d[3] = v; }
      for (; n; n--) *d++ = v;
    }
    else if (to + n * 4 <= from || from + n * 4 <= to)
    {
      for (; n && ((uintptr_t)d & 15); n--) *d++ = *s++;
      for (; n >= 4; n -= 4, d += 4, s += 4)
      {
        u32 a = s[0], b = s[1], c = s[2], e = s[3];
        fresh_line(d);
        d[0] = a; d[1] = b; d[2] = c; d[3] = e;
      }
      for (; n; n--) *d++ = *s++;
    }
    else
      for (; n; n--) *d++ = *s++;
  }
  else
  {
    u32 i, base = (uintptr_t)from & 2, at = (uintptr_t)to & 2;
    from -= base;
    to -= at;
    for (i = 0; i < n; i++, at += 2)
    {
      address16(to, at) = address16(from, base);
      if (!fill)
        base += 2;
    }
  }
}

/* Palette and sprite table: often the same as before, and then nothing has to be drawn again. */
static void copy_table(u32 region, u32 to, const u8 *from, u32 n, u32 wide, u32 fill)
{
  u8 *table = region == 5 ? (u8 *)palette_ram : (u8 *)oam_ram;
  u32 i, base = (uintptr_t)from & 3, step = fill ? 0 : 2 << wide;
  from -= base;
  for (i = 0; i < n; i++, base += step, to += 2 << wide)
  {
    u32 v = wide ? address32(from, base) : address16(from, base);
    if (v == (wide ? address32(table, to) : address16(table, to)))
      continue;
    if (region == 5)
    {
      PAL_CHANGES();
      PAL_NOTED(to | wide << 15);
    }
    else
      OAM_CHANGES();
    if (wide) address32(table, to) = v; else address16(table, to) = v;
    if (region == 5)
    {
      v = wide ? eswap32(v) : eswap16(v);
      palette_ram_converted[to >> 1] = convert_palette((v & 0xFFFF));
      if (wide)
        palette_ram_converted[(to >> 1) + 1] = convert_palette((v >> 16));
    }
  }
}

/* What one unit takes. CpuSet goes one by one, CpuFastSet eight at a time. */
static u32 copy_cost(u32 from, u32 to, u32 mode)
{
  u32 wide = mode >> 26 & 1;
  return def_seq_cycles[to >> 24][wide] + (mode & 0x01000000 ? 0 : def_seq_cycles[from >> 24][wide]) + (mode & 0x02000000 ? 1 : 6);
}

/* Up to `left` units that are in one piece on both sides; returns how many were done. */
static u32 copy_piece(u32 from, u32 to, u32 mode, u32 left)
{
  u32 wide = mode >> 26 & 1, fill = mode >> 24 & 1, shift = 1 + wide, region = to >> 24, room, at;
  const u8 *source;

  if (from >> 24 > 12 || (from | to) & ((1 << shift) - 1) || !(source = copy_source(from, (fill ? 1 : left) << shift, &room)))
    return 0;
  if (!fill)
    left = MIN(left, room >> shift);
  if (region == 5 || region == 7)
  {
    at = to & 0x3FF;
    left = MIN(left, (0x400 - at) >> shift);
    copy_table(region, at, source, left, wide, fill);
    return left;
  }
  at = to & 0x7FFF;
  left = MIN(left, (0x8000 - at) >> shift);
  if (region == 2)
    copy_plain(ewram + (to & 0x3FFFF), source, left, wide, fill);
  else if (region == 3)
    copy_plain(iwram + 0x8000 + at, source, left, wide, fill);
  else if (region == 6)
  {
    u8 *there = memory_map_read[to >> 15] + at;
    if (!video_unseen_write(there - vram, left << shift))
      VRAM_CHANGES();
    VRAM_CHANGED(there - vram);
    VRAM_CHANGED(there - vram + (left << shift) - 1);         /* not more than 32 KB, so these are all the pieces */
    copy_plain(there, source, left, wide, fill);
  }
  else
    return 0;
  return left;
}

/* reg[CYCLES_LEFT] is current. Returns the cycles it took. */
u32 native_copy(void)
{
  s32 budget = reg[CYCLES_LEFT];
  u32 cost, n;

  reg[12] = 0;
  if (reg[0] >> 24 > 12 || reg[1] >> 24 > 7)
    return 0;
  cost = copy_cost(reg[0], reg[1], reg[2]);
  n = copy_piece(reg[0], reg[1], reg[2], MIN(reg[3], budget > 0 ? (u32)budget / cost + 1 : 1));
  if (!n)
    return 0;
  reg[12] = 1;
  reg[1] += n << (1 + (reg[2] >> 26 & 1));
  if (!(reg[2] & 0x01000000))
    reg[0] += n << (1 + (reg[2] >> 26 & 1));
  reg[3] -= n;
  return n * cost;
}

#ifdef N64
/* swi 0x0B or 0x0C from Thumb code: all of it at once, if nothing is due before it is over. Returns 0 if not. */
u32 swi_copy(u32 number)
{
  u32 from = reg[0], to = reg[1], mode = reg[2] & 0x05000000, n = reg[2] & 0x1FFFFF, bytes = (reg[2] & 0x7FFFF) << 2, cycles;

  if (!(from & 0x0E000000) || !((from + bytes) & 0x0E000000))
    n = 0;                              /* the BIOS refuses */
  if (number == 0x0C)
  {
    mode |= 0x06000000;
    n = (n + 7) & ~7;
  }
  if (mode & 0x04000000)
  {
    from &= ~3;
    to &= ~3;
  }
  if (n)
  {
    if (from >> 24 > 12 || to >> 24 > 7 || !(0xEC >> (to >> 24) & 1) || (from | to) & 1 || (to + (n << (1 + (mode >> 26 & 1))) - 1) >> 24 != to >> 24)
      return 0;
    cycles = n * copy_cost(from, to, mode) + 80;
    if ((s32)cycles >= (s32)reg[CYCLES_LEFT] || n > 0x4000)
      return 0;
    {
      u32 room, shift = 1 + (mode >> 26 & 1), left = n;
      if (!copy_source(from, 1, &room) || (!(mode & 0x01000000) && !copy_source(from + (n << shift) - 1, 1, &room)))
        return 0;
      while (left)
      {
        u32 done = copy_piece(from, to, mode, left);
        if (!done)
          fatal("RECOMPILER", "copy from %08x to %08x", from, to);
        left -= done;
        to += done << shift;
        if (!(mode & 0x01000000))
          from += done << shift;
      }
    }
    reg[0] = from;
    reg[1] = to;
  }
  else
    cycles = 80;
  reg[3] = 0;
  reg[CYCLES_LEFT] -= cycles;
  return 1;
}
#endif

// Be sure to do this after loading ROMs.

#define map_rom_entry(type, idx, ptr, mirror_blocks) {                        \
  unsigned mcount;                                                            \
  for(mcount = 0; mcount < 1024; mcount += (mirror_blocks)) {                 \
    memory_map_##type[(0x8000000 / (32 * 1024)) + (idx) + mcount] = (ptr);    \
    memory_map_##type[(0xA000000 / (32 * 1024)) + (idx) + mcount] = (ptr);    \
  }                                                                           \
  for(mcount = 0; mcount <  512; mcount += (mirror_blocks)) {                 \
    memory_map_##type[(0xC000000 / (32 * 1024)) + (idx) + mcount] = (ptr);    \
  }                                                                           \
}

#define map_region(type, start, end, mirror_blocks, region)                   \
  for(map_offset = (start) / 0x8000; map_offset <                             \
   ((end) / 0x8000); map_offset++)                                            \
  {                                                                           \
    memory_map_##type[map_offset] =                                           \
     ((u8 *)region) + ((map_offset % mirror_blocks) * 0x8000);                \
  }                                                                           \

#define map_null(type, start, end) {                                          \
  u32 map_offset;                                                             \
  for(map_offset = start / 0x8000; map_offset < (end / 0x8000);               \
   map_offset++)                                                              \
    memory_map_##type[map_offset] = NULL;                                     \
}

#define map_vram(type)                                                        \
  for(map_offset = 0x6000000 / 0x8000; map_offset < (0x7000000 / 0x8000);     \
   map_offset += 4)                                                           \
  {                                                                           \
    memory_map_##type[map_offset] = vram;                                     \
    memory_map_##type[map_offset + 1] = vram + 0x8000;                        \
    memory_map_##type[map_offset + 2] = vram + (0x8000 * 2);                  \
    memory_map_##type[map_offset + 3] = vram + (0x8000 * 2);                  \
  }                                                                           \


#ifdef N64
#include "rom_units.c"
#else
static u32 evict_gamepak_page(void)
{
  u32 ret;
  s16 phyrom;
  do {
    // Return the index to the last used entry
    u32 newhead = gamepak_blk_queue[gamepak_lru_head].next_lru;
    phyrom = gamepak_blk_queue[gamepak_lru_head].phy_rom;
    ret = gamepak_lru_head;

    // Second elem becomes head now
    gamepak_lru_head = newhead;

    // The evicted element goes at the end of the queue
    gamepak_blk_queue[gamepak_lru_tail].next_lru = ret;
    gamepak_lru_tail = ret;
    // If this page is marked as sticky, we keep going through the list
  } while (phyrom >= 0 && gamepak_sb_test(phyrom));

  // We unmap the ROM page if it was mapped, ensure we do not access it
  // without triggering a "page fault"
  if (phyrom >= 0) {
    map_rom_entry(read, phyrom, NULL, gamepak_size >> 15);
    if (phyrom == 0)
      update_gpio_romregs();
  }

  return ret;
}

u32 gamepak_page_loads;   /* statistics */

u8 *load_gamepak_page(u32 physical_index)
{
  u32 rom_blocks = gamepak_size >> 15;

  // Mirror accesses that land outside the physical ROM size.
  if (physical_index >= rom_blocks)
    physical_index %= rom_blocks;

  u32 entry = evict_gamepak_page();
  u8 *swap_location = &gamepak_pages[entry << 15];

  // Fill in the entry
  gamepak_blk_queue[entry].phy_rom = physical_index;
  gamepak_page_loads++;
  platform_read_rom(swap_location, physical_index << 15, 32 * 1024);

  // Map it to the read handlers now
  map_rom_entry(read, physical_index, swap_location, rom_blocks);

  // When mapping page 0, we might need to reflect the GPIO regs.
  if (physical_index == 0)
    update_gpio_romregs();

  return swap_location;
}

void init_gamepak_buffer(u8 *pool, u32 pages)
{
  unsigned i;
  gamepak_pages = pool;
  gamepak_page_count = MIN(pages, 1024);

  // Initialize the memory map structure
  for (i = 0; i < 1024; i++)
  {
    gamepak_blk_queue[i].next_lru = (u16)(i + 1);
    gamepak_blk_queue[i].phy_rom = -1;
  }

  gamepak_lru_head = 0;
  gamepak_lru_tail = gamepak_page_count - 1;
}
#endif

bool gamepak_must_swap(void)
{
  // Returns whether the ROM is larger than the page pool.
  return (gamepak_page_count << 15) < gamepak_size;
}

void init_memory(void)
{
  u32 map_offset = 0, i;

  for (i = 0; i < DMA_CHAN_CNT; i++)
  {
    dma[i].start_type = DMA_INACTIVE;
    dma[i].irq = DMA_NO_IRQ;
    dma[i].source_address = dma[i].dest_address = 0;
    dma[i].source_direction = dma[i].dest_direction = 0;
    dma[i].length = 0;
    dma[i].length_type = DMA_16BIT;
    dma[i].repeat_type = DMA_NO_REPEAT;
    dma[i].direct_sound_channel = DMA_NO_DIRECT_SOUND;
  }

  // Fill memory map regions, areas marked as NULL must be checked directly
  map_region(read, 0x0000000, 0x1000000, 1, bios_rom);
  map_null(read, 0x1000000, 0x2000000);
  map_region(read, 0x2000000, 0x3000000, 8, ewram);
  map_region(read, 0x3000000, 0x4000000, 1, &iwram[0x8000]);
  map_region(read, 0x4000000, 0x5000000, 1, io_registers);
  map_null(read, 0x5000000, 0x6000000);
  map_null(read, 0x6000000, 0x7000000);
  map_vram(read);
  map_null(read, 0x7000000, 0x8000000);
  map_null(read, 0xE000000, 0x10000000);

  memset(io_registers, 0, sizeof(io_registers));
  memset(oam_ram, 0, sizeof(oam_ram));
  memset(palette_ram, 0, sizeof(palette_ram));
  for (i = 0; i < 512; i++)             // black is not 0 there, and a colour that stays the same is not converted again
    palette_ram_converted[i] = convert_palette(0);
  memset(iwram + 0x8000, 0, 0x8000);
  memset(ewram, 0, sizeof(ewram));
  memset(vram, 0, sizeof(vram));

  write_ioreg(REG_DISPCNT, 0x80);
  write_ioreg(REG_P1, 0x3FF);
  write_ioreg(REG_BG2PA, 0x100);
  write_ioreg(REG_BG2PD, 0x100);
  write_ioreg(REG_BG3PA, 0x100);
  write_ioreg(REG_BG3PD, 0x100);
  write_ioreg(REG_RCNT, 0x8000);

  reload_timing_info();

  backup_type = backup_type_reset;
  flash_bank_num = 0;
  flash_command_position = 0;
  eeprom_size = EEPROM_512_BYTE;
  eeprom_mode = EEPROM_BASE_MODE;
  eeprom_address = 0;
  eeprom_counter = 0;
  dma_bus_val = 0;

  flash_mode = FLASH_BASE_MODE;

  rtc_state = RTC_DISABLED;
  gpio.data = gpio.direction = gpio.control = gpio.same_address = 0;
  gpio.seen = &gpio_unseen;
  reg[REG_BUS_VALUE] = 0xe129f000;
}

// The builder already looked through the ROM; `info` says what it found.
void load_gamepak(const gba_rom_info *info)
{
   u32 i, blocks;

   // Round size to 32KB pages
   gamepak_size = (info->rom_size + 0x7FFF) & ~0x7FFF;
   blocks = gamepak_size >> 15;
   map_null(read, 0x8000000, 0xD000000);
#ifdef N64
   if (blocks > gamepak_page_count)
      blocks = 1;                       // The game will ask for what it needs
#endif
   for (i = 0; i < blocks && i < gamepak_page_count; i++)
      load_gamepak_page(i);

   idle_loop_target_pc = 0xFFFFFFFF;
   translation_gate_targets = 0;
   flash_device_id = FLASH_DEVICE_MACRONIX_64KB;
   flash_bank_cnt = FLASH_SIZE_64KB;
   rtc_enabled = false;
   rumble_enabled = false;
   backup_type_reset = BACKUP_UNKN;
   backup_type_eeprom_guessed = 0;
   eeprom_really_used = 0;
   serial_mode = SERIAL_MODE_DISABLED;

   load_game_config_over(info->game_code);

   switch (info->save_type)
   {
      case GBA_SAVE_SRAM:     backup_type_reset = BACKUP_SRAM; break;
      case GBA_SAVE_EEPROM:   backup_type_reset = BACKUP_EEPROM; break;
      case GBA_SAVE_FLASH64:
         backup_type_reset = BACKUP_FLASH;
         flash_bank_cnt = FLASH_SIZE_64KB;
         flash_device_id = FLASH_DEVICE_MACRONIX_64KB;
         break;
      case GBA_SAVE_FLASH128:
         backup_type_reset = BACKUP_FLASH;
         flash_bank_cnt = FLASH_SIZE_128KB;
         flash_device_id = FLASH_DEVICE_SANYO_128KB;
         break;
   }
   rtc_enabled = (info->flags & GBA_FLAG_RTC) != 0;     // the builder has looked, or was told
   update_gpio_romregs();
   serial_mode = SERIAL_MODE_DISABLED;

   backup_type = backup_type_reset;
   flash_mode = FLASH_BASE_MODE;
   flash_bank_num = 0;
}

#ifdef N64
/* For save states. What kind of save chip there is stays what it is, and so does the time of the clock: that goes on. */
const state_part state_memory[] =
{
  STATE("io", io_registers), STATE("palette", palette_ram), STATE("oam", oam_ram), STATE("dma", dma), STATE("bus", dma_bus_val),
  STATE("flash", flash_mode), STATE("flashat", flash_command_position), STATE("bank", flash_bank_num),
  STATE("eeprom", eeprom_mode), STATE("eeadr", eeprom_address), STATE("eecount", eeprom_counter),
  STATE("gpio", gpio), STATE("rtcmode", rtc_write_mode), STATE("rtccmd", rtc_command), STATE("rtcstat", rtc_status), STATE("rtcbits", rtc_bit_count),
  STATE_END
};
void memory_state_loaded(void)
{
  update_gpio_romregs();                /* gpio.seen is the one thing in there that is an address of ours */
  reload_timing_info();
#ifdef HAVE_DYNAREC
  if (code_timing() && dynarec_enable)
    rom_flush_wanted = true;
#endif
  colours_again();
  video_dirty = ~0;
}
#endif
