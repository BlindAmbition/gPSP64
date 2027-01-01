/* About 32768 Hz stereo to the N64's audio DMA.
 *
 * On NTSC consoles the video chip paces the game, see player.c: one frame of it for each field, so every picture is on the
 * screen for the same time. The sound follows. A frame of it is 548.6 samples, and the sound chip's divider is chosen so
 * that these last as long as a field; what is left of the difference goes into the frames, a sample more or less now and
 * then. (Until 4.2 the sound was the pace. 59.73 frames against 59.83 fields: every ten seconds, for some seconds, the
 * pictures were ready just when the screen wanted them, some a little too late, and the motion was rough.)
 * On PAL consoles, with 50 fields, the sound is still the pace.
 *
 * The hardware takes two buffers, one to play and one to go on with. What comes after that waits here, and goes to it the moment the first one has
 * been played: that is an interrupt (fastmem.S), so it does not matter how long the CPU is busy with something else. In all about three
 * frames are on their way. That is more than a game needs while it runs evenly, but some frames take three or four times as
 * long as the others: the ones where it loads something from the cartridge or gets into code that has to be translated
 * first. With that much sound ahead nobody hears that. (The picture is about two frames late itself.) Until 5.2 two frames shared a buffer
 * and the main loop brought it. In scenes that are a bit too much for the console the second buffer was often a little late: ten gaps a second.
 *
 * When a scene is too much for the console for longer than that, the sound of its frames is made longer. Gaps would crackle. */
#include "sys.h"
#include "audio.h"
#include "../core/platform.h"
#include <string.h>

#define BUFFERS 4
#define MAX_SAMPLES 2048                                /* in a buffer */
/* The sound chip has a bug: when a buffer ends exactly where an 8 KB block of memory ends, the next one is played from
 * 8 KB further on. One buffer to a block, never quite full, so that cannot happen. */
static s16 buf[BUFFERS][MAX_SAMPLES * 2] ALIGNED(8192);
static int next;
static u32 last;                                        /* samples in the newest one that the hardware has */
static u32 fill;                                        /* samples in the one after that */
volatile audio_state audio_irq ALIGNED(16);             /* addr: that one waits for the interrupt. taken: it has gone, so many bytes */
int audio_trim;                                         /* so many samples more in the next frame, a few at most */
u32 audio_underruns;
#define AHEAD 4
#define FULL (MAX_SAMPLES - AUDIO_MAX - 16)             /* no room for another frame in the same buffer */

void audio_init(void)
{
    u32 div = (vi_clock() + AUDIO_RATE / 2) / AUDIO_RATE;
    if (TV_TYPE) div = field_clocks() * 1000 / 548625;  /* 280896 cycles of a GBA are 548.625 samples */
    u32 bits = div / 66 < 16 ? div / 66 : 16;
    AI_CONTROL = 1;
    AI_DACRATE = div - 1;
    AI_BITRATE = bits - 1;
}

static void gone(u32 n)                                 /* the hardware has them: the next buffer begins with what was left over */
{
    u32 *rest = (u32 *)buf[next] + n;
    next = (next + 1) % BUFFERS;
    last = n;
    fill -= n;
    memcpy(buf[next], rest, fill * 4);
}
static void settle(void)                                /* has the interrupt done that? */
{
    u32 n = audio_irq.taken;
    if (n) { audio_irq.taken = 0; gone(n / 4); }
}
s16 *audio_buffer(void)
{
    audio_irq.addr = 0;                                 /* something is going to be added to it */
    settle();
    return buf[next] + fill * 2;
}
static u32 in_hardware(void)
{
    for (;;) {
        settle();
        u32 s = AI_STATUS, n = AI_LEN & 0x3FFFF;
        if (audio_irq.taken || (s ^ AI_STATUS) & (AI_FULL | AI_BUSY)) continue;     /* it has just begun with the next one */
        if (!(s & AI_BUSY)) return 0;
        return n / 4 + (s & AI_FULL ? last : 0);
    }
}
static u32 waiting(void) { u32 n = in_hardware(); return n + fill; }

/* What a frame takes the CPU, in samples played: a mean of the last ones; and of those with a picture, [1] if the one before had one, too. Then the
 * graphics chip may still be busy with that, and the CPU has to wait for it. */
static int lately, with_picture[2], drew;
/* If the next frame gets a picture and takes as long as the last ones that did, how many samples are missing to have `spare` left then?
 * 0 or less: none. */
int audio_missing(u32 spare) { return with_picture[drew] + (int)spare - (int)waiting(); }

/* What there is goes to the hardware: now, or as soon as it takes more */
static void offer(void)
{
    u32 *from = (u32 *)audio_buffer(), n = fill & ~3u;  /* DMA works in 8-byte steps; 16 keep cache lines apart */
    from = (u32 *)buf[next];
    if (!n) return;
    dcache_wb(from, n * 4);
    if (AI_STATUS & AI_FULL) {
        audio_irq.len = n * 4;
        audio_irq.addr = PHYS(from);
        if (AI_STATUS & AI_FULL) return;
        audio_buffer();                                 /* just now there was room: did the interrupt know already? */
        if (fill < 4) return;
    }
    AI_DRAM_ADDR = PHYS(from);
    AI_LEN = n * 4;
    gone(n);
}
int audio_waiting(void) { return (int)waiting(); }

/* n samples become n + more, more being a few. The first and the last stay what they are. */
static void trim(s16 *s, int n, int more)
{
    int m = n + more, step = ((n - 1) << 16) / (m - 1);
    int from = more > 0 ? m - 1 : 0, d = more > 0 ? -1 : 1;
    for (int k = 0, i = from; k < m; k++, i += d) {     /* so that nothing is overwritten before it has been read */
        u32 at = (u32)(i * step), f = at >> 8 & 0xFF;
        s16 *a = s + (at >> 16) * 2;
        int l = a[0] + ((a[2] - a[0]) * (int)f >> 8), r = a[1] + ((a[3] - a[1]) * (int)f >> 8);
        s[i * 2] = (s16)l;
        s[i * 2 + 1] = (s16)r;
    }
}

/* Makes n samples longer by at least `more`: goes back a little at the end and plays the last part again. It goes back to where the
 * waves look most like the ones at the end, and blends the two there, so the pitch stays and the music only gets slower. */
#define BLEND 128
static u32 longer(s16 *s, u32 n, u32 more)
{
    s16 *end = s + (n - BLEND) * 2;                     /* what is blended with what comes `back` samples earlier */
    u32 back = 0, least = ~0u;
    for (u32 b = more; b <= n - BLEND; b += 4) {
        const s16 *a = end - b * 2;
        u32 sum = 0;
        for (int i = 0; i < BLEND * 2; i += 9) {        /* odd, so both sides are looked at */
            int d = end[i] - a[i];
            sum += (u32)(d < 0 ? -d : d);
        }
        if (sum < least) { least = sum; back = b; }
    }
    if (!back) return 0;
    memcpy(s + n * 2, s + (n - back) * 2, back * 4);
    for (int i = 0; i < BLEND * 2; i++) end[i] = (s16)(end[i] + (end[i - (int)back * 2] - end[i]) * (i >> 1) / BLEND);
    return back;
}

/* Waits until no more than AHEAD frames are to be played, so the caller runs at the speed the sound plays.
 * took: how long this frame took the CPU, as the number of samples that can be played in that time. picture: was it drawn? */
void audio_play(u32 frames, int wait, u32 took, int picture)
{
    if (frames > AUDIO_MAX) frames = AUDIO_MAX;
    if (!frames) return;
    if (audio_trim && frames > 400 && frames < AUDIO_MAX - 8) {
        s16 *s = audio_buffer();
        s[frames * 2] = s[frames * 2 - 2];
        s[frames * 2 + 1] = s[frames * 2 - 1];
        trim(s, (int)frames, audio_trim);
        frames += audio_trim;
    }
    if (!(AI_STATUS & AI_BUSY)) audio_underruns++;
    lately += ((int)took - lately) / 4;
    if (took > AUDIO_FRAME * 9 / 4) took = AUDIO_FRAME * 9 / 4;         /* something was loaded: that says nothing about the next one */
    if (picture) with_picture[drew] += ((int)took - with_picture[drew]) / 4;
    else if (with_picture[1] > with_picture[0]) with_picture[1] -= (with_picture[1] - with_picture[0] + 15) / 16;       /* so that it is tried again */
    drew = picture;
    int more = lately + (int)frames / 3 - (int)waiting() - (int)frames;
    if (wait && more > 0 && frames >= 4 * BLEND && fill + frames * 2 - BLEND < MAX_SAMPLES) {
        if (more < BLEND) more = BLEND;
        if (more > (int)frames / 2) more = (int)frames / 2;
        frames += longer(audio_buffer(), frames, (u32)more & ~3u);
    }
    fill += frames;
    for (;;) {
        if (!audio_irq.addr || !(AI_STATUS & AI_FULL)) offer();
        if ((!wait || waiting() <= AHEAD * AUDIO_RATE / 60) && fill <= FULL) return;
        if (!wait) {                                    /* nobody listens */
            audio_buffer();
            fill = 0;
            return;
        }
        if (video_busy) video_poll();
        gamepak_idle();
    }
}

/* Two simple filters after each other: 3 kHz 2 dB less, 5 kHz 5, 8 kHz 9, 12 kHz 12 */
void audio_soften(u32 frames)
{
    static int l1, l2, r1, r2;
    int a = l1, b = l2, c = r1, d = r2;
    s16 *s = audio_buffer();
    for (u32 i = 0; i < frames; i++, s += 2) {
        a += (s[0] * 16 - a) * 5 >> 3;
        c += (s[1] * 16 - c) * 5 >> 3;
        b += (a - b) * 5 >> 3;
        d += (c - d) * 5 >> 3;
        s[0] = (s16)(b >> 4);
        s[1] = (s16)(d >> 4);
    }
    l1 = a; l2 = b; r1 = c; r2 = d;
}

/* The game runs faster than it should, and makes more sound than there is time for. A frame of it is heard when there is room for one, with its
 * beginning blended into what would have come after the last one that was heard. So the music keeps its pitch, and jumps. */
void audio_turbo(u32 frames, int quiet)
{
    static s16 after[BLEND * 2];
    static int skipped;
    s16 *s = audio_buffer();
    if (frames < 2 * BLEND || frames > AUDIO_MAX) return;
    if (waiting() > AUDIO_AHEAD * AUDIO_FRAME || fill > FULL) {
        if (!skipped) memcpy(after, s, sizeof after);
        skipped = 1;
        return;
    }
    if (quiet) memset(s, 0, frames * 4);
    else if (skipped) for (int i = 0; i < BLEND * 2; i++) s[i] = (s16)(after[i] + (s[i] - after[i]) * (i >> 1) / BLEND);
    skipped = 0;
    fill += frames;
    offer();
}

/* Three frames of silence, so that the first ones of the game have somebody to follow */
void audio_start(void)
{
    for (int i = 0; i < AUDIO_AHEAD; i++) {
        memset(audio_buffer(), 0, AUDIO_FRAME * 4);
        audio_play(AUDIO_FRAME, 0, 0, 0);
    }
}
