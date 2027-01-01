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

#define NOINLINE      __attribute__((noinline))
#define ALWAYS_INLINE inline __attribute__((always_inline))

direct_sound_struct direct_sound_channel[2];
gbc_sound_struct gbc_sound_channel[4];

u32 sound_frequency = GBA_SOUND_FREQUENCY;
u32 sound_freq_bits = 16;

u32 sound_on;
/* Mix bus. Accumulates all six channels at full 16-bit output scale
 * (PSG full swing +/-8192 per channel, direct sound +/-32768 per channel;
 * worst-case |sum| = 4*8192 + 2*32768 = 98304, so s32 entries are required).
 * Historically this was an s16 buffer at 12-bit scale with a x16 shift at
 * readout, which quantized every channel to a 12-bit grid before mixing and
 * left the bottom 4 bits of the libretro output permanently zero. */
static s32 sound_buffer[BUFFER_SIZE] __attribute__((aligned(16)));
static u32 sound_buffer_base;

/* The PSG frame sequencer (length, envelope, sweep) runs at 256 Hz: each
 * output sample moves it 256 / sound_frequency of a tick, in 16.16. It
 * follows the output rate (at 32768 Hz a fixed 256 ran it at half speed). */
#define gbc_sound_tick_step ((fixed16_16)(1u << (24 - sound_freq_bits)))

#ifdef FAST_SOUND
/* A timer that feeds a FIFO to the speakers only counts bytes here (sound_run). They stay in the FIFO's memory, which is
 * larger than the real one, and become sound when the frame is over: in the usual case, one channel left, one right,
 * both on the same timer, a single loop works out both, adds the GBC channels and writes the finished frames
 * (sound_read_samples). When a volume, a side or the timer changes, what was taken out until then is added to
 * sound_buffer first. So is everything unusual. */
static u32 read_at;                     /* the next frame to go out */
static u32 loose_end;                   /* sound_buffer is empty from this frame on */
static s32 pairs[2048] __attribute__((aligned(16)));                 /* the GBC channels: left * 65536 + right, which can be added up like that */
static u32 pairs_end;                   /* empty from this frame on */
#define PAIRS_MASK 2047
#define FIFO_MASK  (FIFO_BYTES - 1)
#define fifo_byte(ds, i) (*(const s8 *)&address8((ds)->fifo, (i) & FIFO_MASK))
#define after(a, b) ((s32)((a) - (b)) > 0)

/* What the timer has taken out up to now, but no further than to a certain frame. */
static NOINLINE void sound_loose(direct_sound_struct *ds, u32 until)
{
  u32 status = sound_on == 1 ? ds->status : DIRECT_SOUND_INACTIVE;
  u32 shift = 8 + ds->volume_halve, round = 1 << (shift - 1);

  while (ds->used != ds->fifo_base && after(until, ds->at))
  {
    s32 cur = fifo_byte(ds, ds->used), next = ds->used + 1 == ds->fifo_top ? cur : fifo_byte(ds, ds->used + 1);
    s32 diff = next - cur;
    cur = cur * 65536 + round;
    for (; ds->frac <= 0xFFFFFF && ds->at != until; ds->frac += ds->step, ds->at++)
    {
      s32 *p = sound_buffer + (ds->at * 2 & BUFFER_SIZE_MASK), v = (cur + diff * (s32)(ds->frac >> 8)) >> shift;
      if (status & DIRECT_SOUND_LEFT) p[0] += v;
      if (status & DIRECT_SOUND_RIGHT) p[1] += v;
    }
    if (ds->frac > 0xFFFFFF)
    {
      ds->frac -= 0x1000000;
      ds->used++;
    }
  }
  if (after(ds->at, loose_end))
    loose_end = ds->at;
}
#define sound_flush(ds) sound_loose(ds, (ds)->at + 0x40000000)

void sound_route(u32 channel, u32 status, u32 volume_halve)
{
  direct_sound_struct *ds = &direct_sound_channel[channel];
  if (ds->status == status && ds->volume_halve == volume_halve)
    return;
  sound_flush(ds);
  ds->status = status;
  ds->volume_halve = volume_halve;
}
void sound_switch(u32 on)
{
  if (on == sound_on)
    return;
  sound_flush(&direct_sound_channel[0]);
  sound_flush(&direct_sound_channel[1]);
  sound_on = on;
}
void sound_restart(u32 channel, u32 frame)      /* its timer has been started */
{
  direct_sound_struct *ds = &direct_sound_channel[channel];
  sound_flush(ds);
  ds->at = frame;
}

/* 4 samples from the game or a DMA */
void sound_timer_queue32(u32 channel, u32 value)
{
  direct_sound_struct *ds = &direct_sound_channel[channel];
  address32(ds->fifo, ds->fifo_top & FIFO_MASK) = eswap32(value);
  ds->fifo_top += 4;
  if (ds->fifo_top - ds->fifo_base > 32)        /* the real one is full: the oldest ones are gone */
  {
    ds->fifo_top -= 4;
    sound_flush(ds);
    ds->fifo_top += 4;
    ds->used = ds->fifo_base += 32;
  }
}

/* The timer ran over n times. If it leaves 16 bytes or less in the FIFO, a DMA channel puts in some more. */
unsigned sound_run(fixed8_24 step, u32 channel, u32 n)
{
  direct_sound_struct *ds = &direct_sound_channel[channel];
  int cycles = 0;

  if (step != ds->step || ds->fifo_base - ds->used + n > FIFO_BYTES - 96)
  {
    sound_flush(ds);
    ds->step = step;
  }
  while (n)
  {
    u32 waiting = ds->fifo_top - ds->fifo_base, level = waiting & 31;
    u32 m = level == 0 ? 16 : level > 16 ? level - 16 : 1;      /* until the FIFO asks for more */
    m = MIN(m, n);
    n -= m;
    if (waiting < m)                    /* nothing left: silence. (gpSP plays what was in there again and again) */
    {
      u32 i;
      for (i = 0; i < 32; i += 4)
        address32(ds->fifo, (ds->fifo_top + i) & FIFO_MASK) = 0;
      ds->fifo_top += 32;
    }
    ds->fifo_base += m;
    if (((ds->fifo_top - ds->fifo_base) & 31) <= 16)
    {
      if (dma[1].direct_sound_channel == channel)
        dma_sound(1, channel, &cycles);
      if (dma[2].direct_sound_channel == channel)
        dma_sound(2, channel, &cycles);
    }
  }
  return cycles;
}

void sound_reset_fifo(u32 channel)
{
  direct_sound_struct *ds = &direct_sound_channel[channel];
  u32 i;
  sound_flush(ds);
  for (i = 1; i <= 32; i++)
    address8(ds->fifo, (ds->fifo_top - i) & FIFO_MASK) = 0;
}

#else
/* Queue 4 samples to the top of the DS FIFO, wrap around circularly */

void sound_timer_queue32(u32 channel, u32 value)
{
  direct_sound_struct *ds = &direct_sound_channel[channel];

  ds->fifo[ds->fifo_top++] = value & 0xFF;
  ds->fifo_top &= 31;

  ds->fifo[ds->fifo_top++] = (value >> 8) & 0xFF;
  ds->fifo_top &= 31;

  ds->fifo[ds->fifo_top++] = (value >> 16) & 0xFF;
  ds->fifo_top &= 31;

  ds->fifo[ds->fifo_top++] = (value >> 24);
  ds->fifo_top &= 31;
}


unsigned sound_timer(fixed8_24 frequency_step, u32 channel)
{
  int ret = 0;
  u32 sample_status = DIRECT_SOUND_INACTIVE;
  direct_sound_struct *ds = &direct_sound_channel[channel];

  fixed8_24 fifo_fractional = ds->fifo_fractional;
  u32 buffer_index = ds->buffer_index;
  s32 current_sample, next_sample;

  /* 8-bit FIFO samples placed at full 16-bit scale; x256 is exact, so no
   * precision is created or lost here, but the interpolator below now
   * resolves 4 more fractional bits than it did at the old x16 scale. */
  current_sample = ds->fifo[ds->fifo_base] * 256;
  ds->fifo_base = (ds->fifo_base + 1) % 32;
  next_sample = ds->fifo[ds->fifo_base] * 256;

  if(sound_on == 1)
  {
    current_sample >>= ds->volume_halve;
    next_sample >>= ds->volume_halve;

    sample_status = ds->status;
  }

  // Unqueue 1 sample from the base of the DS FIFO and place it on the audio
  // buffer for as many samples as necessary. If the DS FIFO is 16 bytes or
  // smaller and if DMA is enabled for the sound channel initiate a DMA transfer
  // to the DS FIFO.

  switch(sample_status)
  {
     case DIRECT_SOUND_INACTIVE:
        /* render samples NULL */
        while(fifo_fractional <= 0xFFFFFF)
        {
           fifo_fractional += frequency_step;
           buffer_index = (buffer_index + 2) % BUFFER_SIZE;
        }
        break;

     case DIRECT_SOUND_RIGHT:
        /* render samples RIGHT */
        while(fifo_fractional <= 0xFFFFFF)
        {
           /* diff can reach +/-65280 and the fraction 65535, so the
            * product needs 64 bits (single smull/mulh on 32-bit targets). */
           s32 dest_sample = current_sample + (s32)
              ((((s64)(next_sample - current_sample) * (fifo_fractional >> 8)) + (1 << 15)) >> 16);

           sound_buffer[buffer_index + 1]     += dest_sample;

           fifo_fractional += frequency_step;
           buffer_index = (buffer_index + 2) % BUFFER_SIZE;
        }
        break;

     case DIRECT_SOUND_LEFT:
        /* render samples LEFT */
        while(fifo_fractional <= 0xFFFFFF)
        {
           s32 dest_sample = current_sample + (s32)
              ((((s64)(next_sample - current_sample) * (fifo_fractional >> 8)) + (1 << 15)) >> 16);

           sound_buffer[buffer_index]     += dest_sample;

           fifo_fractional += frequency_step;
           buffer_index = (buffer_index + 2) % BUFFER_SIZE;
        }
        break;

     case DIRECT_SOUND_LEFTRIGHT:
        /* render samples LEFT and RIGHT. */
        while(fifo_fractional <= 0xFFFFFF)
        {
           s32 dest_sample = current_sample + (s32)
              ((((s64)(next_sample - current_sample) * (fifo_fractional >> 8)) + (1 << 15)) >> 16);

           sound_buffer[buffer_index]     += dest_sample;
           sound_buffer[buffer_index + 1] += dest_sample;
           fifo_fractional += frequency_step;
           buffer_index = (buffer_index + 2) % BUFFER_SIZE;
        }
        break;
  }

  ds->buffer_index = buffer_index;
  ds->fifo_fractional = fp8_24_fractional_part(fifo_fractional);

  if(((ds->fifo_top - ds->fifo_base) % 32) <= 16)
  {
    if(dma[1].direct_sound_channel == channel)
      dma_transfer(1, &ret);

    if(dma[2].direct_sound_channel == channel)
      dma_transfer(2, &ret);
  }
  return ret;
}

void sound_reset_fifo(u32 channel)
{
  memset(direct_sound_channel[channel].fifo, 0, 32);
}
#endif

// Initial pattern data = 4bits (signed)
// Channel volume = 12bits
// Envelope volume = 14bits
// Master volume = 2bits

// Recalculate left and right volume as volume changes.
// To calculate the current sample, use (sample * volume) >> 16

// Square waves range from -8 (low) to 7 (high)

const s8 square_pattern_duty[4][8] =
{
  { -8, -8, -8, -8,  7, -8, -8, -8 },
  { -8, -8, -8, -8,  7,  7, -8, -8 },
  { -8, -8,  7,  7,  7,  7, -8, -8 },
  {  7,  7,  7,  7, -8, -8,  7,  7 },
};

s8 wave_samples[64];

u32 noise_table15[1024];
u32 noise_table7[4];

const u32 gbc_sound_master_volume_table[4] = { 1, 2, 4, 0 };

/* (n + 1) / 8: even 0 is not silent */
const u32 gbc_sound_channel_volume_table[8] =
{
  fixed_div(1, 8, 12),
  fixed_div(2, 8, 12),
  fixed_div(3, 8, 12),
  fixed_div(4, 8, 12),
  fixed_div(5, 8, 12),
  fixed_div(6, 8, 12),
  fixed_div(7, 8, 12),
  fixed_div(8, 8, 12)
};

const u32 gbc_sound_envelope_volume_table[16] =
{
  fixed_div(0, 15, 14),
  fixed_div(1, 15, 14),
  fixed_div(2, 15, 14),
  fixed_div(3, 15, 14),
  fixed_div(4, 15, 14),
  fixed_div(5, 15, 14),
  fixed_div(6, 15, 14),
  fixed_div(7, 15, 14),
  fixed_div(8, 15, 14),
  fixed_div(9, 15, 14),
  fixed_div(10, 15, 14),
  fixed_div(11, 15, 14),
  fixed_div(12, 15, 14),
  fixed_div(13, 15, 14),
  fixed_div(14, 15, 14),
  fixed_div(15, 15, 14)
};

u32 gbc_sound_buffer_index = 0;
u32 gbc_sound_last_cpu_ticks = 0;
u32 gbc_sound_partial_ticks = 0;

u32 gbc_sound_master_volume_left;
u32 gbc_sound_master_volume_right;
u32 gbc_sound_master_volume;

#define update_volume_channel_envelope(channel)                               \
  volume_##channel = gbc_sound_envelope_volume_table[envelope_volume] *       \
   gbc_sound_channel_volume_table[gbc_sound_master_volume_##channel] *        \
   gbc_sound_master_volume_table[gbc_sound_master_volume]                     \

#define update_volume_channel_noenvelope(channel)                             \
  volume_##channel = gs->wave_volume *                                        \
   gbc_sound_channel_volume_table[gbc_sound_master_volume_##channel] *        \
   gbc_sound_master_volume_table[gbc_sound_master_volume]                     \

#define update_volume(type)                                                   \
  update_volume_channel_##type(left);                                         \
  update_volume_channel_##type(right)                                         \

#define update_tone_sweep()                                                   \
  if(gs->sweep_status)                                                        \
  {                                                                           \
    u32 sweep_ticks = gs->sweep_ticks - 1;                                    \
                                                                              \
    if(sweep_ticks == 0)                                                      \
    {                                                                         \
      u32 rate = gs->rate;                                                    \
                                                                              \
      if(gs->sweep_direction)                                                 \
        rate = rate - (rate >> gs->sweep_shift);                              \
      else                                                                    \
        rate = rate + (rate >> gs->sweep_shift);                              \
                                                                              \
      if(rate > 2047) {                                                       \
        rate = 2047;                                                          \
        gs->active_flag = 0;                                                  \
        break;                                                                \
      }                                                                       \
                                                                              \
      frequency_step = psg_tone_step(rate);                                   \
                                                                              \
      gs->frequency_step = frequency_step;                                    \
      gs->rate = rate;                                                        \
                                                                              \
      sweep_ticks = gs->sweep_initial_ticks;                                  \
    }                                                                         \
    gs->sweep_ticks = sweep_ticks;                                            \
  }                                                                           \

#define update_tone_nosweep()                                                 \

#define update_tone_envelope()                                                \
  if(gs->envelope_status)                                                     \
  {                                                                           \
    u32 envelope_ticks = gs->envelope_ticks - 1;                              \
    envelope_volume = gs->envelope_volume;                                    \
                                                                              \
    if(envelope_ticks == 0)                                                   \
    {                                                                         \
      if(gs->envelope_direction)                                              \
      {                                                                       \
        if(envelope_volume != 15)                                             \
          envelope_volume = gs->envelope_volume + 1;                          \
      }                                                                       \
      else                                                                    \
      {                                                                       \
        if(envelope_volume != 0)                                              \
          envelope_volume = gs->envelope_volume - 1;                          \
      }                                                                       \
                                                                              \
      update_volume(envelope);                                                \
                                                                              \
      gs->envelope_volume = envelope_volume;                                  \
      gs->envelope_ticks = gs->envelope_initial_ticks;                        \
    }                                                                         \
    else                                                                      \
      gs->envelope_ticks = envelope_ticks;                                    \
  }                                                                           \

#define update_tone_noenvelope()                                              \

#define update_tone_counters(envelope_op, sweep_op)                           \
  tick_counter += gbc_sound_tick_step;                                        \
  if(tick_counter > 0xFFFF)                                                   \
  {                                                                           \
    if(gs->length_status)                                                     \
    {                                                                         \
      u32 length_ticks = gs->length_ticks - 1;                                \
      gs->length_ticks = length_ticks;                                        \
                                                                              \
      if(length_ticks == 0)                                                   \
      {                                                                       \
        gs->active_flag = 0;                                                  \
        break;                                                                \
      }                                                                       \
    }                                                                         \
                                                                              \
    update_tone_##envelope_op();                                              \
    update_tone_##sweep_op();                                                 \
                                                                              \
    tick_counter &= 0xFFFF;                                                   \
  }                                                                           \

/* Volume product carries 22 fractional bits below the old 12-bit grid;
 * keep 4 of them by accumulating at 16-bit scale, rounding to nearest.
 * Overflow-safe in s32: the product spans [-2^31, 7 * 2^28] and adding the
 * half-LSB 2^17 cannot exceed INT32_MAX nor underflow INT32_MIN. */
#define gbc_sound_render_sample_right()                                       \
  sound_buffer[buffer_index + 1] +=                                           \
   (current_sample * volume_right + (1 << 17)) >> 18                          \

#define gbc_sound_render_sample_left()                                        \
  sound_buffer[buffer_index] +=                                               \
   (current_sample * volume_left + (1 << 17)) >> 18                           \

#define gbc_sound_render_sample_both()                                        \
{                                                                             \
  gbc_sound_render_sample_right();                                            \
  gbc_sound_render_sample_left();                                             \
}                                                                             \

#ifdef FAST_SOUND
/* Square and wave channels. The volume only changes with the 256 Hz ticks, so the output values are worked out once
 * per tick, and in between it is one table look-up a sample. */
static s32 psg_pair[64];
static s32 psg_heard;                                   /* 0: all of them are 0. Many games leave channels on without any volume */
static NOINLINE void psg_volumes(const s8 *data, u32 length, s32 volume_left, s32 volume_right, u32 sides)
{
  u32 i;
  if (length == 4)                                      /* sums of two noise values */
  {
    volume_left >>= 1;
    volume_right >>= 1;
  }
  if (!(sides & GBC_SOUND_LEFT))
    volume_left = 0;
  if (!(sides & GBC_SOUND_RIGHT))
    volume_right = 0;
  psg_heard = volume_left | volume_right;
  if (!psg_heard)
    return;
  for (i = 0; i < length; i++)
    psg_pair[i] = ((data[i] * volume_left + (1 << 17)) >> 18) * 65536 + ((data[i] * volume_right + (1 << 17)) >> 18);
}
static NOINLINE u32 psg_samples(u32 at, u32 *index, u32 step, u32 mask, u32 n)
{
  u32 i = *index;
  if (!psg_heard)
  {
    *index = i + step * n;
    return at + n;
  }
  while (n)
  {
    u32 m = MIN(n, PAIRS_MASK + 1 - (at & PAIRS_MASK));
    s32 *p = pairs + (at & PAIRS_MASK), *end = p + m;
    n -= m;
    at += m;
    for (; p != end; p++, i += step)
      *p += psg_pair[(i >> 16) & mask];
  }
  *index = i;
  return at;
}
/* Noise without any volume: only its place in the row of bits */
static NOINLINE u32 psg_quiet(u32 at, u32 *index, u32 step, u32 wrap, u32 n)
{
  while (n)                                             /* wrap is less than 2^31, so there is room for that many */
  {
    u32 m = MIN(n, step ? 0x7FFFFFFF / step : n);
    if (!m)
      m = 1;
    *index = (*index + step * m) % wrap;
    n -= m;
    at += m;
  }
  return at;
}
/* Noise: a long row of bits, each for the highest or the lowest value */
static NOINLINE u32 psg_noise(u32 at, u32 *index, u32 step, const u32 *bits, u32 wrap, u32 n)
{
  u32 i = *index;
  if (!psg_heard)
    return psg_quiet(at, index, step, wrap, n);
  while (n)
  {
    u32 m = MIN(n, PAIRS_MASK + 1 - (at & PAIRS_MASK));
    s32 *p = pairs + (at & PAIRS_MASK), *end = p + m, low = psg_pair[1], high = psg_pair[0];
    n -= m;
    at += m;
    for (; p != end; p++)
    {
      *p += (s32)(bits[i >> 21] << (i >> 16 & 31)) < 0 ? low : high;
      i += step;
      while (i >= wrap)
        i -= wrap;
    }
  }
  *index = i;
  return at;
}

/* Noise that changes more often than there are output samples: the average of two looks a sample. The GBA puts out 65536
 * values a second; with one look, all of the hiss above 16 kHz would come back as louder hiss below. */
static NOINLINE u32 psg_fast_noise(u32 at, u32 *index, u32 step, const u32 *bits, u32 wrap, u32 n)
{
  u32 i = *index;
  if (!psg_heard)
    return psg_quiet(at, index, step, wrap, n);
  while (n)
  {
    u32 m = MIN(n, PAIRS_MASK + 1 - (at & PAIRS_MASK));
    s32 *p = pairs + (at & PAIRS_MASK), *end = p + m;
    n -= m;
    at += m;
    for (; p != end; p++)
    {
      u32 a = bits[i >> 21] << (i >> 16 & 31) >> 31;
      i += step >> 1;
      while (i >= wrap)
        i -= wrap;
      *p += psg_pair[a * 2 + (bits[i >> 21] << (i >> 16 & 31) >> 31)];
      i += step - (step >> 1);
      while (i >= wrap)
        i -= wrap;
    }
  }
  *index = i;
  return at;
}

/* Up to and including the sample with the next tick; then the counters, as below. */
#define gbc_sound_render_runs(data, length, draw, envelope_op, sweep_op)      \
  psg_volumes(data, length, volume_left, volume_right, gs->status);           \
  for(i = 0; i < buffer_ticks; )                                              \
  {                                                                           \
    u32 run_ = (0x10000 - tick_counter + gbc_sound_tick_step - 1) /           \
     gbc_sound_tick_step;                                                     \
    s32 was_left_ = volume_left, was_right_ = volume_right;                   \
    run_ = MIN(run_, buffer_ticks - i);                                       \
    draw;                                                                     \
    i += run_;                                                                \
    tick_counter += gbc_sound_tick_step * (run_ - 1);                         \
    if(psg_heard && after(buffer_index, pairs_end))                           \
      pairs_end = buffer_index;                                               \
    update_tone_counters(envelope_op, sweep_op);                              \
    if(volume_left != was_left_ || volume_right != was_right_)                \
    {                                                                         \
      psg_volumes(data, length, volume_left, volume_right, gs->status);       \
    }                                                                         \
  }                                                                           \

#define gbc_sound_render_samples(type, sample_length, envelope_op, sweep_op)  \
  gbc_sound_render_runs(sample_data, sample_length,                           \
   buffer_index = psg_samples(buffer_index, &sample_index, frequency_step,    \
    (sample_length) - 1, run_), envelope_op, sweep_op)                        \

static const s8 noise_values[2] = { 7, -8 }, noise_sums[4] = { 14, -1, -1, -16 };
#define gbc_noise_bits_full noise_table15
#define gbc_noise_bits_half noise_table7

#else
#define gbc_sound_render_samples(type, sample_length, envelope_op, sweep_op)  \
  for(i = 0; i < buffer_ticks; i++)                                           \
  {                                                                           \
    current_sample =                                                          \
     sample_data[fp16_16_to_u32(sample_index) % sample_length];               \
    gbc_sound_render_sample_##type();                                         \
                                                                              \
    sample_index += frequency_step;                                           \
    buffer_index = (buffer_index + 2) % BUFFER_SIZE;                          \
                                                                              \
    update_tone_counters(envelope_op, sweep_op);                              \
  }                                                                           \

#endif

#define gbc_noise_wrap_full 32767

#define gbc_noise_wrap_half 127

#define get_noise_sample_full()                                               \
  current_sample =                                                            \
   ((s32)(noise_table15[fp16_16_to_u32(sample_index) >> 5] <<                 \
   (fp16_16_to_u32(sample_index) & 0x1F)) >> 31) ^ 0x07                       \

#define get_noise_sample_half()                                               \
  current_sample =                                                            \
   ((s32)(noise_table7[fp16_16_to_u32(sample_index) >> 5] <<                  \
   (fp16_16_to_u32(sample_index) & 0x1F)) >> 31) ^ 0x07                       \

/* The index stays inside the table: it may come from the other (longer)
 * noise mode, or step past more than a whole table at high frequencies. */
#ifdef FAST_SOUND
#define gbc_sound_render_noise(type, noise_type, envelope_op, sweep_op)       \
  sample_index %= u32_to_fp16_16(gbc_noise_wrap_##noise_type);                \
  if(frequency_step > 0x10000)                                                \
  {                                                                           \
    gbc_sound_render_runs(noise_sums, 4,                                      \
     buffer_index = psg_fast_noise(buffer_index, &sample_index,               \
      frequency_step, gbc_noise_bits_##noise_type,                            \
      u32_to_fp16_16(gbc_noise_wrap_##noise_type), run_), envelope_op, sweep_op) \
  }                                                                           \
  else                                                                        \
  {                                                                           \
    gbc_sound_render_runs(noise_values, 2,                                    \
     buffer_index = psg_noise(buffer_index, &sample_index, frequency_step,    \
      gbc_noise_bits_##noise_type,                                            \
      u32_to_fp16_16(gbc_noise_wrap_##noise_type), run_), envelope_op, sweep_op) \
  }                                                                           \

#else
#define gbc_sound_render_noise(type, noise_type, envelope_op, sweep_op)       \
  sample_index %= u32_to_fp16_16(gbc_noise_wrap_##noise_type);                \
  for(i = 0; i < buffer_ticks; i++)                                           \
  {                                                                           \
    get_noise_sample_##noise_type();                                          \
    if(frequency_step > 0x10000)                                              \
    {                                                                         \
      s32 first = current_sample, was_left = volume_left;                     \
      s32 was_right = volume_right;                                           \
      fixed16_16 was_index = sample_index;                                    \
      sample_index += frequency_step >> 1;                                    \
      while(sample_index >= u32_to_fp16_16(gbc_noise_wrap_##noise_type))      \
        sample_index -= u32_to_fp16_16(gbc_noise_wrap_##noise_type);          \
      get_noise_sample_##noise_type();                                        \
      current_sample += first;                                                \
      volume_left >>= 1;                                                      \
      volume_right >>= 1;                                                     \
      gbc_sound_render_sample_##type();                                       \
      volume_left = was_left;                                                 \
      volume_right = was_right;                                               \
      sample_index = was_index;                                               \
    }                                                                         \
    else                                                                      \
      gbc_sound_render_sample_##type();                                       \
                                                                              \
    sample_index += frequency_step;                                           \
                                                                              \
    while(sample_index >= u32_to_fp16_16(gbc_noise_wrap_##noise_type))        \
      sample_index -= u32_to_fp16_16(gbc_noise_wrap_##noise_type);            \
                                                                              \
    buffer_index = (buffer_index + 2) % BUFFER_SIZE;                          \
    update_tone_counters(envelope_op, sweep_op);                              \
  }                                                                           \

#endif

#define gbc_sound_render_channel(type, sample_length, envelope_op, sweep_op)  \
  buffer_index = gbc_sound_buffer_index;                                      \
  sample_index = gs->sample_index;                                            \
  frequency_step = gs->frequency_step;                                        \
  tick_counter = gs->tick_counter;                                            \
                                                                              \
  update_volume(envelope_op);                                                 \
                                                                              \
  switch(gs->status)                                                          \
  {                                                                           \
    case GBC_SOUND_INACTIVE:                                                  \
      break;                                                                  \
                                                                              \
    case GBC_SOUND_LEFT:                                                      \
      gbc_sound_render_##type(left, sample_length, envelope_op, sweep_op);    \
      break;                                                                  \
                                                                              \
    case GBC_SOUND_RIGHT:                                                     \
      gbc_sound_render_##type(right, sample_length, envelope_op, sweep_op);   \
      break;                                                                  \
                                                                              \
    case GBC_SOUND_LEFTRIGHT:                                                 \
      gbc_sound_render_##type(both, sample_length, envelope_op, sweep_op);    \
      break;                                                                  \
  }                                                                           \
                                                                              \
  gs->sample_index = sample_index;                                            \
  gs->tick_counter = tick_counter;                                            \

void render_gbc_sound()
{
  u32 i;
  gbc_sound_struct *gs = gbc_sound_channel;
  fixed16_16 sample_index, frequency_step;
  fixed16_16 tick_counter;
  u32 buffer_index;
  s32 volume_left, volume_right;
  u32 envelope_volume;
  s32 current_sample;
  u16 sound_status = read_ioreg(REG_SOUNDCNT_X) & 0xFFF0;
  const s8 *sample_data;
  u32 tick_delta = cpu_ticks - gbc_sound_last_cpu_ticks;
  /* tick_delta * sound_frequency / GBC_BASE_RATE, in 16.16 fixed point.
   * Done in 64-bit integer so the result is exact and bit-reproducible
   * across toolchains/arches (the old float form depended on x87 vs SSE
   * rounding and FMA contraction, and lost mantissa bits for large deltas
   * in the overclock build). In the default build this is exactly
   * tick_delta * 256 at 65536 Hz, tick_delta * 128 at 32768 Hz. */
  fixed16_16 buffer_ticks = (fixed16_16)
   ((((u64)tick_delta * sound_frequency) << 16) / GBC_BASE_RATE_INT);
  if (!tick_delta)
    return;

  gbc_update_count++;
  gbc_sound_partial_ticks += fp16_16_fractional_part(buffer_ticks);
  buffer_ticks = fp16_16_to_u32(buffer_ticks);

  if(gbc_sound_partial_ticks > 0xFFFF)
  {
    buffer_ticks += 1;
    gbc_sound_partial_ticks &= 0xFFFF;
  }

  if(sound_on == 1)
  {
    gs = gbc_sound_channel + 0;
    if(gs->active_flag)
    {
      sound_status |= 0x01;
      sample_data = &square_pattern_duty[gs->sample_table_idx][0];
      envelope_volume = gs->envelope_volume;
      gbc_sound_render_channel(samples, 8, envelope, sweep);
    }

    gs = gbc_sound_channel + 1;
    if(gs->active_flag)
    {
      sound_status |= 0x02;
      sample_data = &square_pattern_duty[gs->sample_table_idx][0];
      envelope_volume = gs->envelope_volume;
      gbc_sound_render_channel(samples, 8, envelope, nosweep);
    }

    gs = gbc_sound_channel + 2;
    if((gs->active_flag) && (gs->master_enable))
    {
      sound_status |= 0x04;
      sample_data = wave_samples;
      if(gs->wave_type == 0)
      {
        if(gs->wave_bank == 1)
          sample_data += 32;

        gbc_sound_render_channel(samples, 32, noenvelope, nosweep);
      }
      else
      {
        gbc_sound_render_channel(samples, 64, noenvelope, nosweep);
      }
    }

    gs = gbc_sound_channel + 3;
    if(gs->active_flag)
    {
      sound_status |= 0x08;
      envelope_volume = gs->envelope_volume;

      if(gs->noise_type == 1)
      {
        gbc_sound_render_channel(noise, half, envelope, nosweep);
      }
      else
      {
        gbc_sound_render_channel(noise, full, envelope, nosweep);
      }
    }
  }

  write_ioreg(REG_SOUNDCNT_X, sound_status);

  gbc_sound_last_cpu_ticks = cpu_ticks;
#ifdef FAST_SOUND
  gbc_sound_buffer_index += buffer_ticks;
#else
  gbc_sound_buffer_index =
   (gbc_sound_buffer_index + (buffer_ticks * 2)) % BUFFER_SIZE;
#endif
}

// Special thanks to blarrg for the LSFR frequency used in Meridian, as posted
// on the forum at http://meridian.overclocked.org:
// http://meridian.overclocked.org/cgi-bin/wwwthreads/showpost.pl?Board=merid
// angeneraldiscussion&Number=2069&page=0&view=expanded&mode=threaded&sb=4
// Hope you don't mind me borrowing it ^_-

static void init_noise_table(u32 *table, u32 period, u32 bit_length)
{
  u32 shift_register = 0xFF;
  u32 mask = ~(1 << bit_length);
  s32 table_pos, bit_pos;
  u32 current_entry;
  u32 table_period = (period + 31) / 32;

  // Bits are stored in reverse order so they can be more easily moved to
  // bit 31, for sign extended shift down.

  for(table_pos = 0; table_pos < table_period; table_pos++)
  {
    current_entry = 0;
    for(bit_pos = 31; bit_pos >= 0; bit_pos--)
    {
      current_entry |= (shift_register & 0x01) << bit_pos;

      shift_register =
       ((1 & (shift_register ^ (shift_register >> 1))) << bit_length) |
       ((shift_register >> 1) & mask);
    }

    table[table_pos] = current_entry;
  }
}

void reset_sound(void)
{
  direct_sound_struct *ds = direct_sound_channel;
  gbc_sound_struct *gs = gbc_sound_channel;
  u32 i;

  sound_on = 0;
  sound_buffer_base = 0;
  memset(sound_buffer, 0, sizeof(sound_buffer));

  for(i = 0; i < 2; i++, ds++)
  {
#ifdef FAST_SOUND
    memset(ds, 0, sizeof(*ds));
    ds->volume_halve = 1;
#else
    ds->buffer_index = 0;
    ds->status = DIRECT_SOUND_INACTIVE;
    ds->fifo_top = 0;
    ds->fifo_base = 0;
    ds->fifo_fractional = 0;
    ds->volume_halve = 1;
    memset(ds->fifo, 0, 32);
#endif
  }

#ifdef FAST_SOUND
  read_at = loose_end = pairs_end = 0;
  memset(pairs, 0, sizeof(pairs));
#endif
  gbc_sound_buffer_index = 0;
  gbc_sound_last_cpu_ticks = 0;
  gbc_sound_partial_ticks = 0;

  gbc_sound_master_volume_left = 0;
  gbc_sound_master_volume_right = 0;
  gbc_sound_master_volume = 0;
  memset(wave_samples, 0, 64);

  memset(&gbc_sound_channel[0], 0, sizeof(gbc_sound_channel));
  for(i = 0; i < 4; i++, gs++)
  {
    gs->status = GBC_SOUND_INACTIVE;
    gs->sample_table_idx = 2;
    gs->active_flag = 0;
  }
}

void init_sound()
{
  init_noise_table(noise_table15, 32767, 14);
  init_noise_table(noise_table7, 127, 6);

  reset_sound();
}


#ifdef FAST_SOUND
/* n frames from two channels that run in step, l on the left, r on the right */
static ALWAYS_INLINE void mix(s16 *out, u32 n, direct_sound_struct *l, direct_sound_struct *r, bool gbc)
{
  u32 frac = l->frac, step = l->step, ul = l->used, ur = r->used, at = l->at & PAIRS_MASK;
  u32 shift_l = 8 + l->volume_halve, shift_r = 8 + r->volume_halve;
  u32 most = 0xFFFFFF / step + 1;                       /* that many frames come from one byte at most */
  s32 next_l = fifo_byte(l, ul), next_r = fifo_byte(r, ur);
  s16 *end = out + n * 2;

  while (1)
  {
    s32 dl = -next_l, dr = -next_r, cl = next_l * 65536 + (1 << (shift_l - 1)), cr = next_r * 65536 + (1 << (shift_r - 1));
    s16 *stop = (u32)(end - out) >= most * 2 ? NULL : end;
    next_l = fifo_byte(l, ul + 1);
    next_r = fifo_byte(r, ur + 1);
    dl += next_l;
    dr += next_r;
    do
    {
      s32 f = frac >> 8;
      s32 a = (cl + dl * f) >> shift_l, b = (cr + dr * f) >> shift_r;
      if (gbc)
      {
        s32 p = pairs[at], right = (s16)p;
        pairs[at] = 0;
        at = (at + 1) & PAIRS_MASK;
        a += (p - right) >> 16;
        b += right;
        if ((u32)((a + 32768) | (b + 32768)) > 65535)
        {
          a = MAX(MIN(a, 32767), -32768);
          b = MAX(MIN(b, 32767), -32768);
        }
      }
#ifdef N64
      *(u32 *)out = (u32)a << 16 | (b & 0xFFFF);
#else
      out[0] = a;
      out[1] = b;
#endif
      out += 2;
      frac += step;
    } while (frac <= 0xFFFFFF && out != stop);
    if (frac > 0xFFFFFF)
    {
      u32 whole = frac >> 24;                           /* more than one if the timer is faster than the output */
      ul += whole;
      ur += whole;
      frac &= 0xFFFFFF;
      if (whole > 1)
      {
        next_l = fifo_byte(l, ul);
        next_r = fifo_byte(r, ur);
      }
    }
    if (out == end)
      break;
  }
  l->used = ul;
  r->used = ur;
  l->frac = r->frac = frac;
  l->at += n;
  r->at += n;
}
static NOINLINE void mix_two(s16 *out, u32 n, direct_sound_struct *l, direct_sound_struct *r) { mix(out, n, l, r, false); }
static NOINLINE void mix_all(s16 *out, u32 n, direct_sound_struct *l, direct_sound_struct *r) { mix(out, n, l, r, true); }

/* The finished frames. The last 256 stay until the next time: not everybody may be there yet. */
u32 sound_read_samples(s16 *out, u32 frames)
{
  direct_sound_struct *a = &direct_sound_channel[0], *b = &direct_sound_channel[1], *one, *other;
  u32 n = gbc_sound_buffer_index - read_at, end, i;
  bool gbc = after(pairs_end, read_at);

  n = MIN(n > 256 ? n - 256 : 0, frames);
  if (!n)
    return 0;
  end = read_at + n;
  if (sound_on == 1 && a->status + b->status == DIRECT_SOUND_LEFT + DIRECT_SOUND_RIGHT && a->status && b->status &&
      a->at == read_at && b->at == read_at && a->frac == b->frac && a->step == b->step && a->step && !after(loose_end, read_at) &&
      (u32)((a->frac + (u64)(n - 1) * a->step) >> 24) < MIN(a->fifo_base - a->used, b->fifo_base - b->used))
  {
    direct_sound_struct *l = a->status == DIRECT_SOUND_LEFT ? a : b, *r = l == a ? b : a;
    if (gbc)
      mix_all(out, n, l, r);
    else
      mix_two(out, n, l, r);
  }
  /* Or only one of them is heard, on both sides (Mario Kart) */
  else if (sound_on == 1 && (one = a->status ? a : b)->status == DIRECT_SOUND_LEFTRIGHT && !(other = one == a ? b : a)->status &&
           one->at == read_at && one->step && !after(loose_end, read_at) &&
           (u32)((one->frac + (u64)(n - 1) * one->step) >> 24) < one->fifo_base - one->used)
  {
    u32 was = one->used;
    bool follows = other->at == read_at && other->frac == one->frac && other->step == one->step && other->fifo_base - other->used == one->fifo_base - was;
    if (gbc)
      mix_all(out, n, one, one);
    else
      mix_two(out, n, one, one);
    one->at = end;
    if (follows)
    {
      other->at = end;
      other->frac = one->frac;
      other->used += one->used - was;
    }
    else
    {
      if (after(read_at, other->at)) other->at = read_at;
      sound_loose(other, end);
    }
  }
  else
  {
    if (after(read_at, a->at)) a->at = read_at;         /* too late */
    if (after(read_at, b->at)) b->at = read_at;
    sound_loose(a, end);
    sound_loose(b, end);
    for (i = read_at; i != end; i++, out += 2)
    {
      s32 *p = sound_buffer + (i * 2 & BUFFER_SIZE_MASK), *q = pairs + (i & PAIRS_MASK);
      s32 right = (s16)*q, left = p[0] + ((*q - right) >> 16);
      right += p[1];
      p[0] = p[1] = *q = 0;
      out[0] = MAX(MIN(left, 32767), -32768);
      out[1] = MAX(MIN(right, 32767), -32768);
    }
  }
  read_at = end;
  return n;
}

#else
u32 sound_read_samples(s16 *out, u32 frames)
{
   u32 i;
   u32 samples_to_read   = frames << 1;
   /* Get total number of samples in the buffer */
   u32 samples_available = (gbc_sound_buffer_index - sound_buffer_base) & BUFFER_SIZE_MASK;
   /* The last 512 samples are 'in use', and cannot
    * be read out yet */
   samples_available     = (samples_available > 512) ? (samples_available - 512) : 0;
   /* Available sample count must be an even number */
   samples_available     = (samples_available >> 1) << 1;

   if (samples_to_read > samples_available)
      samples_to_read = samples_available;

   for(i = 0; i < samples_to_read; i++)
   {
      u32 source_index   = (sound_buffer_base + i) & BUFFER_SIZE_MASK;
      s32 current_sample = sound_buffer[source_index];

      sound_buffer[source_index] = 0;

      if(current_sample > 32767)
         current_sample = 32767;
      if(current_sample < -32768)
         current_sample = -32768;

      out[i] = current_sample;
   }

   sound_buffer_base += samples_to_read;
   sound_buffer_base &= BUFFER_SIZE_MASK;

   /* Function returns number of frames read */
   return (samples_to_read >> 1);
}

/* Discard everything queued in the ring and realign all producers and the
 * consumer. Called on an output-rate change: pending samples were rendered
 * at the old rate. Costs up to the 512-sample readout holdback of silence
 * while the ring refills; deterministic. */
void sound_flush_ring(void)
{
   memset(sound_buffer, 0, sizeof(sound_buffer));
   sound_buffer_base = gbc_sound_buffer_index;
   direct_sound_channel[0].buffer_index = gbc_sound_buffer_index;
   direct_sound_channel[1].buffer_index = gbc_sound_buffer_index;
}
#endif

#ifdef FAST_SOUND
/* For save states */
const state_part state_sound[] =
{
  STATE("sndon", sound_on), STATE("direct", direct_sound_channel), STATE("psg", gbc_sound_channel), STATE("wave", wave_samples),
  STATE("sndread", read_at), STATE("sndend", loose_end), STATE("pairend", pairs_end), STATE("volumes", psg_pair),
  STATE("psgat", gbc_sound_buffer_index), STATE("psglast", gbc_sound_last_cpu_ticks), STATE("psgpart", gbc_sound_partial_ticks),
  STATE("left", gbc_sound_master_volume_left), STATE("right", gbc_sound_master_volume_right), STATE("master", gbc_sound_master_volume), STATE_END
};
const state_part state_big[] =
{
  { "iwram", iwram + 0x8000, 0x8000 }, { "ewram", ewram, 0x40000 }, { "vram", vram, 0x18000 },
  STATE("sound", sound_buffer), STATE("pairs", pairs), STATE_END
};
#endif
