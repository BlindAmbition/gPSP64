/* A GBA program that does what a Pokemon-like game does, to test the player with: code in RAM that gets replaced
 * and changes itself, a cartridge bigger than the N64's memory, a 128 KB save chip, a clock, buttons, sound, two
 * scenes with about as much work per frame as walking around and as a heavy battle, and a third one with every effect the
 * GBA's picture chip has.  Contains no game data. */
#include "font8x8.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef signed char s8; typedef short s16; typedef int s32;
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
#define NOINLINE __attribute__((noinline))
#define EWRAM __attribute__((section(".ewram"), aligned(4)))
#define VRAM 0x06000000
#define PAL  0x05000000
#define OAM  0x07000000
#define KEYS (~R16(0x04000130) & 0x3FF)
enum { KA = 1, KB = 2, KSELECT = 4, KSTART = 8, KRIGHT = 16, KLEFT = 32, KUP = 64, KDOWN = 128, KR = 256, KL = 512 };

/* the builder looks for these names */
const char save_name[] __attribute__((used, aligned(4))) = "FLASH1M_V103";
const char clock_name[] __attribute__((used, aligned(4))) = "SIIRTC_V001";
extern const u32 rom_words;                     /* filled in by mkrom.py */
const volatile u32 far_info[4] __attribute__((used, aligned(4))) = { 0x46415231, 0, 0, 0 };  /* mark, first word, last word, code pages */

struct channel { const s8 *data; u32 pos, step, length, loop; u8 left, right; };
extern u32 mix_channel(struct channel *, s8 *, u32);
extern const u8 selfmod_code[], selfmod_code_end[], swap_a[], swap_b[], via[];

/* ------------------------------------------------------------------ small things */
static void *copy(void *d, const void *s, u32 n) { u32 *a = d; const u32 *b = s; for (n = (n + 3) >> 2; n; n--) *a++ = *b++; return d; }
static void fill(void *d, u32 v, u32 n) { u32 *a = d; for (n >>= 2; n; n--) *a++ = v; }
void *memcpy(void *d, const void *s, unsigned n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, unsigned n) { u8 *a = d; while (n--) *a++ = v; return d; }
static NOINLINE void swi_div(u32 *q, u32 *r, u32 a, u32 b)
{
    register u32 r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    __asm__ volatile("swi 6" : "+r"(r0), "+r"(r1) :: "r3");
    *q = r0; *r = r1;
}
static NOINLINE void swi_lz77_vram(const void *s, void *d)
{
    register u32 r0 __asm__("r0") = (u32)s, r1 __asm__("r1") = (u32)d;
    __asm__ volatile("swi 0x12" : "+r"(r0), "+r"(r1) :: "r2", "r3", "memory");
}
static NOINLINE void swi_cpufastset(const void *s, void *d, u32 n)
{
    register u32 r0 __asm__("r0") = (u32)s, r1 __asm__("r1") = (u32)d, r2 __asm__("r2") = n;
    __asm__ volatile("swi 0xC" : "+r"(r0), "+r"(r1), "+r"(r2) :: "r3", "memory");
}
static NOINLINE void swi_cpuset(const void *s, void *d, u32 n)
{
    register u32 r0 __asm__("r0") = (u32)s, r1 __asm__("r1") = (u32)d, r2 __asm__("r2") = n;
    __asm__ volatile("swi 0xB" : "+r"(r0), "+r"(r1), "+r"(r2) :: "r3", "memory");
}
static void dma3(const void *s, void *d, u32 control) { R32(0x040000D4) = (u32)s; R32(0x040000D8) = (u32)d; R32(0x040000DC) = control; }
#define DMA32(n) (0x84000000u | (n))
#define DMA16(n) (0x80000000u | (n))

/* ------------------------------------------------------------------ interrupts and frames */
void (*irq_table[14])(void);
static volatile u32 frames, vblank_flag;
static u16 oam_buffer[512] __attribute__((aligned(4)));          /* it is copied in words */
static u16 EWRAM pal_faded[512], pal_plain[512];
static u16 EWRAM hdma_table[2][160];
static u32 hdma_to = 0x04000014;                                    /* which register it is for: BG1's x scroll */
static u16 scroll[8], effect_regs[14];
static volatile u8 want_oam, want_pal, want_hdma, want_effect, sound_on;
static void sound_vsync(void);
static void sound_mix(void);

static void vblank(void)
{
    if (sound_on) sound_vsync();
    R16(0x040000BA) = 0;
    if (want_hdma) {
        R32(0x040000B0) = (u32)hdma_table[want_hdma - 1];
        R32(0x040000B4) = hdma_to;                                  /* DMA 0: another value on every line */
        R32(0x040000B8) = 0xA2400001;
    }
    for (u32 i = 0; i < 8; i++) R16(0x04000010 + i * 2) = scroll[i];
    if (want_effect) {
        static const u8 where[14] = { 0x00, 0x0A, 0x0C, 0x0E, 0x40, 0x42, 0x44, 0x46, 0x48, 0x4A, 0x4C, 0x50, 0x52, 0x54 };
        for (u32 i = 0; i < 14; i++) R16(0x04000000 + where[i]) = effect_regs[i];
    }
    if (want_oam) dma3(oam_buffer, (void *)OAM, DMA32(256));
    if (want_pal) dma3(pal_faded, (void *)PAL, DMA16(512));
    if (sound_on) sound_mix();
    frames++;
    vblank_flag = 1;
}
static NOINLINE void wait_frame(void)
{
    vblank_flag = 0;
    __asm__ volatile("movs r0, #0\n movs r1, #1\n swi 5" ::: "r0", "r1", "r2", "r3", "memory");     /* VBlankIntrWait */
}

/* ------------------------------------------------------------------ text: BG0, map at 0x0600F800, letters at 0x06008000 */
#define MAP0 ((volatile u16 *)(VRAM + 0xF800))
static void text_init(void)
{
    volatile u32 *t = (volatile u32 *)(VRAM + 0x8000);
    for (u32 c = 0; c < 128; c++)
        for (u32 y = 0; y < 8; y++) {
            u32 row = __font_data[c * 8 + y], v = 0;
            for (u32 x = 0; x < 8; x++) if (row >> (7 - x) & 1) v |= 1u << (x * 4);
            *t++ = v;
        }
}
static void text_clear(void) { for (u32 i = 0; i < 1024; i++) MAP0[i] = 32; }
#define INK(p) ((12 + (p)) << 12)            /* the last four palettes: white, green, red, blue */
static void text(u32 x, u32 y, const char *s, u32 pal) { while (*s) MAP0[y * 32 + x++] = (u8)*s++ | INK(pal); }
static void text_dec(u32 x, u32 y, u32 v, u32 digits, u32 pal)
{
    while (digits--) { u32 q, r; swi_div(&q, &r, v, 10); MAP0[y * 32 + x + digits] = ('0' + r) | INK(pal); v = q; }
}
static void text_hex(u32 x, u32 y, u32 v, u32 digits, u32 pal)
{
    while (digits--) { u32 d = v & 15; MAP0[y * 32 + x + digits] = (d < 10 ? '0' + d : 'A' + d - 10) | INK(pal); v >>= 4; }
}
static u32 line, save_line, failures;
static void result(const char *name, u32 ok)
{
    text(1, line, name, 0);
    text(24, line, ok ? "OK    " : "FAILED", ok ? 1 : 2);
    if (!ok) failures++;
    line++;
}

/* ------------------------------------------------------------------ code in RAM */
static u32 iw_code[192];
static u32 EWRAM ew_code[192];
static u32 iw_swap[8], iw_via[8];
static u32 EWRAM ew_swap[8];
typedef u32 (*fn1)(u32);
typedef u32 (*fn2)(u32, const void *);

static u32 want_ahead(u32 n)  { u32 s = 0; for (u32 i = 0; i < n; i++) s += i & 255; return s; }
static u32 want_behind(u32 n) { u32 s = 1; for (u32 i = 0; i + 1 < n; i++) s += (i & 3) * 5; return s; }
static u32 want_block4(u32 n)
{
    u32 r = 0;
    for (u32 i = 0; i < n; i++)
        if (i & 1) { r += 7; r ^= r >> 3; r -= i; }
        else { r += 1; r += r << 1; r ^= 0x55; }
    return r;
}
static u32 want_thumbs(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += i & 63; return s; }
static u32 want_copier(u32 n)
{
    u32 r = 0;
    for (u32 i = 0; i < n; i++)
        if (i & 1) { r -= r >> 2; r += i; }
        else { r += 3; r ^= r << 5; }
    return r;
}
static u32 want_a(u32 x) { return x * 9 + 11; }
static u32 want_b(u32 x) { x ^= x >> 7; return x - 5; }

static NOINLINE void check_ram_code(u32 *at, const char *names[5])
{
    static u32 (*const want[5])(u32) = { want_ahead, want_behind, want_block4, want_thumbs, want_copier };
    copy(at, selfmod_code, selfmod_code_end - selfmod_code);
    u32 bad = 0;
    for (u32 k = 0; k < 5; k++)
        for (u32 n = 1; n < 1000; n = n * 3 + 1)
            if (((fn1)(at + k))(n) != want[k](n)) bad |= 1 << k;
    (void)names;
    text_hex(20, line, bad, 2, 3);
    result(at == iw_code ? "RAM code, IWRAM" : "RAM code, EWRAM", !bad);
}

static NOINLINE u32 swap_round(u32 *at, u32 how, u32 n)
{
    u32 x = 1, y = 1;
    for (u32 i = 0; i < n; i++) {
        const u8 *from = (i * 5 >> 2) & 1 ? swap_a : swap_b;
        if (how == 0) copy(at, from, 32);
        else if (how == 1) dma3(from, at, DMA32(8));
        else if (how == 2) swi_cpufastset(from, at, 8);
        else swi_cpuset(from, at, 16);
        x = i & 2 ? ((fn1)at)(x) : ((fn2)iw_via)(x, at);
        y = from == swap_a ? want_a(y) : want_b(y);
        if (x != y) return 0;
    }
    return 1;
}
static NOINLINE void check_swaps(void)
{
    u32 bad = 0;
    copy(iw_via, via, 32);
    for (u32 k = 0; k < 4; k++) {
        if (!swap_round(iw_swap, k, 60)) bad |= 1 << k;
        if (!swap_round(ew_swap, k, 60)) bad |= 16 << k;
    }
    text_hex(20, line, bad, 2, 3);
    result("Routines swapped", !bad);
}

/* ------------------------------------------------------------------ a big cartridge */
static inline u32 far_value(u32 i) { return i * 0x9E3779B1u ^ i << 13; }
static inline u32 far_code(u32 i) { return ((i * 4 + 8) & 0x1FFFF) < 16; }        /* room for the little routines */
static NOINLINE void check_cartridge(void)
{
    u32 first = far_info[1], last = far_info[2], bad = 0;
    const volatile u32 *rom = (const volatile u32 *)0x08000000;
    if (!last) { text(1, line, "Big cartridge", 0); text(24, line++, "-", 3); return; }
    for (u32 i = first; i < last; i += 8192 - 1021) if (!far_code(i) && rom[i] != far_value(i)) bad |= 1;
    u32 r = 12345;
    for (u32 k = 0; k < 3000; k++) {                                /* here and there, through all three mirrors */
        r = r * 1103515245 + 12345;
        u32 q, i;
        swi_div(&q, &i, r >> 4, last - first);
        i += first;
        if (far_code(i)) continue;
        const volatile u32 *m = (const volatile u32 *)(0x08000000 + ((r >> 2 & 1) << 25));
        if (m[i] != far_value(i)) bad |= 2;
        if (((const volatile u16 *)m)[i * 2 + 1] != far_value(i) >> 16) bad |= 2;
        if (((const volatile u8 *)m)[i * 4 + 1] != (far_value(i) >> 8 & 255)) bad |= 2;
    }
    for (u32 k = 0; k < far_info[3]; k++) {                         /* little routines that lie across the edge of two pages */
        u32 x = k * 77 + 3, y = x * 9 + 5;
        y ^= y >> 3;
        for (u32 again = 0; again < 3; again++)
            if (((fn1)(0x08000000 + ((k * 4 + 5) << 17) - 6 + 1))(x) != y) bad |= 4;
    }
    static u32 EWRAM big[4096];
    dma3((const void *)(rom + first + 1000), big, DMA32(4096));
    for (u32 i = 0; i < 4096; i++) if (big[i] != far_value(first + 1000 + i)) bad |= 8;
    text_hex(20, line, bad, 2, 3);
    result("Big cartridge", !bad);
}

/* ------------------------------------------------------------------ save chip (128 KB flash) */
#define FLASH ((volatile u8 *)0x0E000000)
static void flash_cmd(u32 c) { FLASH[0x5555] = 0xAA; FLASH[0x2AAA] = 0x55; FLASH[0x5555] = c; }
static void flash_wait(u32 at, u32 v) { for (u32 t = 0; t < 200000 && FLASH[at] != v; t++) {} }
static void flash_bank(u32 b) { flash_cmd(0xB0); FLASH[0] = b; }
static u32 saves;
static u8 save_byte(u32 count, u32 i) { return (u8)(count * 7 + i * 13 + (i >> 8)); }
static NOINLINE u32 flash_sector_ok(u32 s, u32 count)
{
    flash_bank(s >> 4);
    u32 at = (s & 15) << 12, bad = 0;
    for (u32 i = 4; i < 4096; i++) if (FLASH[at + i] != save_byte(count, i)) bad++;
    return !bad;
}
static u32 flash_count(u32 s)
{
    flash_bank(s >> 4);
    volatile u8 *p = FLASH + ((s & 15) << 12);
    return p[0] | p[1] << 8 | p[2] << 16 | p[3] << 24;
}
static NOINLINE void flash_write_sector(u32 s, u32 count)
{
    flash_bank(s >> 4);
    u32 at = (s & 15) << 12;
    flash_cmd(0x80); FLASH[0x5555] = 0xAA; FLASH[0x2AAA] = 0x55; FLASH[at] = 0x30;
    flash_wait(at, 0xFF);
    for (u32 i = 0; i < 4096; i++) {
        u32 v = i < 4 ? count >> (i * 8) & 255 : save_byte(count, i);
        flash_cmd(0xA0);
        FLASH[at + i] = v;
        flash_wait(at + i, v);
    }
}
static NOINLINE void check_save(void)
{
    static const u8 sectors[3] = { 1, 13, 30 };
    flash_cmd(0x90);
    u32 id = FLASH[0] | FLASH[1] << 8;
    flash_cmd(0xF0);
    u32 bad = 0;
    saves = flash_count(1);
    if (saves == 0xFFFFFFFF) saves = 0;
    else for (u32 k = 0; k < 3; k++) if (flash_count(sectors[k]) != saves || !flash_sector_ok(sectors[k], saves)) bad |= 1 << k;
    text_hex(15, line, id, 4, 3);
    text_hex(20, line, bad, 2, 3);
    result("Save chip", !bad && (id == 0x09C2 || id == 0x1362));
}
static void do_save(void)
{
    static const u8 sectors[3] = { 1, 13, 30 };
    saves++;
    for (u32 k = 0; k < 3; k++) flash_write_sector(sectors[k], saves);
}

/* ------------------------------------------------------------------ clock */
#define GPIO_DATA R16(0x080000C4)
#define GPIO_DIR  R16(0x080000C6)
#define GPIO_ON   R16(0x080000C8)
static u8 clock_bytes[7];
static void clock_send(u32 v) { for (u32 i = 0; i < 8; i++) { u32 b = (v >> (7 - i) & 1) << 1; GPIO_DATA = 4 | b; GPIO_DATA = 4 | b; GPIO_DATA = 5 | b; } }
static NOINLINE void clock_read(void)
{
    GPIO_ON = 1;
    GPIO_DATA = 1; GPIO_DIR = 7; GPIO_DATA = 1; GPIO_DATA = 5;
    clock_send(0x65);                                               /* read date and time */
    GPIO_DIR = 5;
    for (u32 i = 0; i < 7; i++) {
        u32 v = 0;
        for (u32 b = 0; b < 8; b++) { GPIO_DATA = 4; GPIO_DATA = 4; GPIO_DATA = 5; v |= (GPIO_DATA >> 1 & 1) << b; }
        clock_bytes[i] = v;
    }
    GPIO_DATA = 1;
    GPIO_ON = 0;
}
static u32 bcd_ok(u32 v, u32 lo, u32 hi) { u32 d = (v >> 4) * 10 + (v & 15); return (v & 15) < 10 && d >= lo && d <= hi; }
static void check_clock(void)
{
    clock_read();
    result("Clock", bcd_ok(clock_bytes[0], 0, 99) && bcd_ok(clock_bytes[1], 1, 12) && bcd_ok(clock_bytes[2], 1, 31)
           && clock_bytes[3] < 7 && bcd_ok(clock_bytes[4] & 0x3F, 0, 23) && bcd_ok(clock_bytes[5], 0, 59) && bcd_ok(clock_bytes[6], 0, 59));
}

/* ------------------------------------------------------------------ sound: 13379 Hz, 224 samples a frame, five channels and two beeps */
#define PER_FRAME 224
static s8 mix_buffer[2][1584] __attribute__((aligned(4)));
static struct channel chan[5];
static s8 waves[3][260];
static u32 mix_frame, tune_pos, tune_wait;
static const u16 steps[8] = { 5000, 5612, 6300, 6674, 7492, 8409, 9439, 10000 };
static void sound_start(void)
{
    for (u32 i = 0; i < 260; i++) {
        u32 p = i & 63;
        waves[0][i] = p < 32 ? (s8)(p * 5 - 80) : (s8)(240 - p * 5);
        waves[1][i] = p < 24 ? 60 : -40;
        waves[2][i] = (s8)((p * 3 - 96) ^ (i >> 6));
    }
    for (u32 c = 0; c < 5; c++) {
        chan[c].data = waves[c % 3];
        chan[c].length = chan[c].loop = 256 << 14;
        chan[c].step = steps[c];
        chan[c].left = c & 1 ? 40 : 20;
        chan[c].right = c & 1 ? 20 : 40;
    }
    R16(0x04000084) = 0x80;
    R16(0x04000082) = 0x9A0E;                                       /* A to the right, B to the left, both on timer 0 */
    R16(0x04000080) = 0xFF77;
    R32(0x040000BC) = (u32)mix_buffer[1]; R32(0x040000C0) = 0x040000A0; R32(0x040000C4) = 0xB6400004;
    R32(0x040000C8) = (u32)mix_buffer[0]; R32(0x040000CC) = 0x040000A4; R32(0x040000D0) = 0xB6400004;
    mix_frame = 0;
    R16(0x04000100) = 0x10000 - 1254;                               /* 224 samples in 280896 cycles */
    R16(0x04000102) = 0x80;
    sound_on = 1;
}
static void sound_vsync(void)
{
    if (++mix_frame == 7) {                                         /* start of the buffer again */
        mix_frame = 0;
        R16(0x040000C6) = 0; R16(0x040000D2) = 0;
        R32(0x040000BC) = (u32)mix_buffer[1]; R32(0x040000C4) = 0xB6400004;
        R32(0x040000C8) = (u32)mix_buffer[0]; R32(0x040000D0) = 0xB6400004;
    }
}
static void sound_mix(void)
{
    static const u8 tune[32] = { 0, 2, 4, 7, 4, 2, 1, 3, 5, 7, 5, 3, 0, 4, 2, 4, 0, 2, 4, 7, 6, 4, 2, 1, 3, 1, 4, 2, 0, 0, 4, 7 };
    u32 f = mix_frame + 2 >= 7 ? mix_frame + 2 - 7 : mix_frame + 2;
    s8 *out = mix_buffer[0] + f * PER_FRAME;
    fill(out, 0, PER_FRAME);
    fill(out + 1584, 0, PER_FRAME);
    if (++tune_wait == 12) {
        tune_wait = 0;
        tune_pos = (tune_pos + 1) & 31;
        for (u32 c = 0; c < 5; c++) chan[c].step = steps[(tune[tune_pos] + c * 2) & 7] >> (c & 1);
        if (!(tune_pos & 3)) { R16(0x04000068) = 0xF280; R16(0x0400006C) = 0x8000 | (1700 + tune[tune_pos] * 24); }
    }
    for (u32 c = 0; c < 5; c++) mix_channel(&chan[c], out, PER_FRAME);
}

/* ------------------------------------------------------------------ the two scenes: a lot of different small routines */
struct sprite {
    s16 x, y, vx, vy; u16 frame, timer; u16 tile; u8 kind, pal, flags, prio, shape, size; s16 data[8]; u16 angle, zoom;
};
static struct sprite sprites[128];
static u8 order[128];
static u32 seed = 1;
static u32 rnd(void) { seed = seed * 1103515245 + 24691; return seed >> 16; }
static const s16 sines[64] = { 0, 25, 49, 74, 97, 120, 142, 162, 181, 197, 212, 225, 236, 244, 251, 254, 256, 254, 251, 244, 236, 225, 212, 197, 181,
    162, 142, 120, 97, 74, 49, 25, 0, -25, -49, -74, -97, -120, -142, -162, -181, -197, -212, -225, -236, -244, -251, -254, -256, -254, -251, -244, -236,
    -225, -212, -197, -181, -162, -142, -120, -97, -74, -49, -25 };
static u16 EWRAM world_vars[256];
static const u16 rom_table[256] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3, 2, 3, 8, 4, 6, 2, 6, 4, 3, 3, 8, 3, 2, 7, 9, 5 };

#define SPRITE_FN(n)                                                                                                  \
static NOINLINE void sprite_fn_##n(struct sprite *s)                                                                  \
{                                                                                                                     \
    s->timer++;                                                                                                       \
    s->data[n & 7] += s->vx + (n);                                                                                    \
    if (s->timer > 7 + (n & 15)) {                                                                                    \
        s->timer = 0;                                                                                                 \
        s->frame = (s->frame + 1) & 3;                                                                                \
        s->tile = (s->tile & ~0x18) | s->frame << 3;                                                                  \
        if (s->data[(n + 3) & 7] & (1 << (n & 7))) s->flags ^= 1; else s->pal = (s->pal + (n & 1)) & 15;              \
    }                                                                                                                 \
    s->x += s->vx; s->y += s->vy;                                                                                     \
    if (s->x < -32) s->x = 240; else if (s->x > 240) s->x = -32;                                                      \
    if (s->y < -32) { s->y = 160; s->data[(n + 1) & 7] = rom_table[(s->x + n) & 255]; }                               \
    else if (s->y > 160) { s->y = -32; s->data[(n + 1) & 7] ^= n * 5; }                                               \
    s->angle += n + 3;                                                                                                \
    s->data[(n + 2) & 7] = (sines[(s->angle >> (2 + (n & 1))) & 63] * (s16)((n & 31) + 9)) >> 8;                      \
    u32 v = world_vars[(n * 7 + s->kind) & 255];                                                                      \
    if (v & 4) world_vars[(n * 7 + s->kind) & 255] = v + rom_table[(v + n) & 255];                                    \
    else world_vars[(n * 3) & 255] = v | (s->timer & 7);                                                              \
}
#define FN4(m, n) m(n##0) m(n##1) m(n##2) m(n##3)
#define FN16(m, n) FN4(m, n) m(n##4) m(n##5) m(n##6) m(n##7) m(n##8) m(n##9)
FN16(SPRITE_FN, 1) FN16(SPRITE_FN, 2) FN16(SPRITE_FN, 3) FN16(SPRITE_FN, 4) FN16(SPRITE_FN, 5) FN16(SPRITE_FN, 6)
#define PTR(n) sprite_fn_##n,
static void (*const sprite_fns[60])(struct sprite *) = { FN16(PTR, 1) FN16(PTR, 2) FN16(PTR, 3) FN16(PTR, 4) FN16(PTR, 5) FN16(PTR, 6) };

#define TASK_FN(n)                                                                                                    \
static NOINLINE u32 task_fn_##n(u32 a)                                                                                \
{                                                                                                                     \
    u32 r = a * (n * 2 + 1);                                                                                          \
    for (u32 i = 0; i < 4 + (n & 3); i++) {                                                                           \
        u16 *v = &world_vars[(r + i * n) & 255];                                                                      \
        if (*v > 1000 + n) *v -= 900; else *v += rom_table[(r >> 3) & 255] + (n & 3);                                 \
        r = (r >> 5 | r << 27) ^ (*v * (n + 3));                                                                      \
        if ((r & 0x70) == 0x30) r += a >> (n & 7); else if (r & 8) r ^= n << 9;                                       \
    }                                                                                                                 \
    return r;                                                                                                         \
}
FN16(TASK_FN, 1) FN16(TASK_FN, 2) FN16(TASK_FN, 3) FN16(TASK_FN, 4) FN16(TASK_FN, 5) FN16(TASK_FN, 6)
#define TPTR(n) task_fn_##n,
static u32 (*const task_fns[60])(u32) = { FN16(TPTR, 1) FN16(TPTR, 2) FN16(TPTR, 3) FN16(TPTR, 4) FN16(TPTR, 5) FN16(TPTR, 6) };

static NOINLINE void sort_sprites(u32 n)
{
    for (u32 i = 1; i < n; i++) {
        u32 k = order[i], key = sprites[k].prio << 9 | (255 - ((sprites[k].y + 40) & 255));
        s32 j = i - 1;
        while (j >= 0) {
            u32 o = order[j];
            if ((u32)(sprites[o].prio << 9 | (255 - ((sprites[o].y + 40) & 255))) <= key) break;
            order[j + 1] = o;
            j--;
        }
        order[j + 1] = k;
    }
}
static NOINLINE void build_oam(u32 n, u32 affine)
{
    u16 *o = oam_buffer;
    for (u32 i = 0; i < n; i++, o += 4) {
        struct sprite *s = &sprites[order[i]];
        u32 a0 = (s->y & 255) | s->shape << 14, a1 = (s->x & 511) | s->size << 14;
        if (affine && i < 64 && s->flags & 2) { a0 |= 0x100; a1 |= (i & 31) << 9; }
        else if (s->flags & 1) a1 |= 0x1000;
        if (s->flags & 4) a0 |= 0x400;
        o[0] = a0; o[1] = a1; o[2] = s->tile | s->prio << 10 | s->pal << 12;
    }
    for (u32 i = n; i < 128; i++, o += 4) o[0] = 0x200;
    if (affine)
        for (u32 i = 0; i < 32; i++) {
            struct sprite *s = &sprites[order[i]];
            s32 c = sines[(s->angle + 1024 >> 6) & 63], d = sines[(s->angle >> 6) & 63], z = 256 + (s->zoom & 127);
            oam_buffer[i * 16 + 3] = c * z >> 8; oam_buffer[i * 16 + 7] = d * z >> 8;
            oam_buffer[i * 16 + 11] = -d * z >> 8; oam_buffer[i * 16 + 15] = c * z >> 8;
        }
}
static NOINLINE void fade(u32 first, u32 count, u32 level, u32 to)
{
    u32 tr = to & 31, tg = to >> 5 & 31, tb = to >> 10 & 31;
    for (u32 i = first; i < first + count; i++) {
        u32 c = pal_plain[i], r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
        pal_faded[i] = (r + (((s32)(tr - r) * (s32)level) >> 4)) | (g + (((s32)(tg - g) * (s32)level) >> 4)) << 5
                     | (b + (((s32)(tb - b) * (s32)level) >> 4)) << 10;
    }
}

/* pictures worked out here: grass, paths, trees, balls */
static u32 lz_words;
static u8 EWRAM scratch[0x8000];
static u8 EWRAM packed[0x9400];
static void draw_tiles(void)
{
    u32 *t = (u32 *)scratch;
    seed = 7;
    for (u32 n = 0; n < 512; n++)
        for (u32 y = 0; y < 8; y++) {
            u32 v = 0;
            for (u32 x = 0; x < 8; x++) {
                u32 c = (n & 3) == 0 ? 1 + (rnd() & 1) : (n & 3) == 1 ? 3 + ((x ^ y) >> 2) + (rnd() & 1) : (n & 3) == 2 ? 5 + ((x + y * n) >> 2 & 3)
                      : (x - 4) * (x - 4) + (y - 4) * (y - 4) < 14 ? 9 + (n >> 3 & 3) : 0;
                v |= c << (x * 4);
            }
            *t++ = v;
        }
}
static u32 pack(const u8 *s, u32 n, u8 *d)                           /* LZ77 as the BIOS reads it, matches at a few fixed distances */
{
    u8 *start = d;
    *d++ = 0x10; *d++ = n; *d++ = n >> 8; *d++ = n >> 16;
    for (u32 i = 0; i < n;) {
        u8 *flags = d++;
        *flags = 0;
        for (u32 b = 0; b < 8 && i < n; b++) {
            u32 best = 0, dist = 0;
            for (u32 k = 0; k < 4; k++) {
                static const u16 try_at[4] = { 32, 4, 128, 1024 };
                u32 at = try_at[k], l = 0;
                if (at > i) continue;
                while (l < 18 && i + l < n && s[i + l] == s[i + l - at]) l++;
                if (l > best) { best = l; dist = at; }
            }
            if (best >= 3) { *flags |= 0x80 >> b; *d++ = (best - 3) << 4 | (dist - 1) >> 8; *d++ = dist - 1; i += best; }
            else *d++ = s[i++];
        }
    }
    while ((u32)d & 3) *d++ = 0;
    return d - start;
}
static const u16 ink[4] = { 0x7FFF, 0x03E6, 0x001F, 0x7E10 };
static void scene_palettes(u32 battle)
{
    for (u32 p = 0; p < 32; p++)
        for (u32 i = 0; i < 16; i++) {
            static const u16 base[16] = { 0x2A85, 0x2B06, 0x1E64, 0x2EF7, 0x3318, 0x1184, 0x0D43, 0x1605, 0x0902, 0x19FF, 0x7E94, 0x03FF, 0x7FFF, 0x5294, 0x294A, 0x0842 };
            u32 c = base[i], add = battle ? p * 0x0C21 : (p & 7) * 0x0421;
            pal_plain[p * 16 + i] = (c + add) & 0x7FFF;
        }
    for (u32 p = 0; p < 4; p++) pal_plain[(12 + p) * 16 + 1] = ink[p];
}
static void put_map(u32 at, u32 kind)
{
    volatile u16 *m = (volatile u16 *)(VRAM + at);
    for (u32 y = 0; y < 32; y++)
        for (u32 x = 0; x < 32; x++) {
            u32 cell = rom_table[(x >> 1) + (y >> 1) * 3 & 31], t;
            if (kind == 0) t = (cell & 7) << 2 | (cell & 1);
            else if (kind == 1) t = cell > 5 ? (cell << 2 | 2) : 3 + ((x + y) & 1) * 1020;
            else t = (x * 5 + y * 3) % 23 == 0 ? (cell << 2 | 3) : 1023;
            m[y * 32 + x] = (t & 511) | (t == 1023 || (kind && t >= 1000) ? 0 : (2 + kind * 2 + (cell & 1)) << 12) | (x & 1 && kind == 1 ? 0x400 : 0);
            if (t >= 1000) m[y * 32 + x] = 511;
        }
}

static void scene_start(u32 battle)
{
    want_oam = want_pal = want_hdma = want_effect = 0;
    R16(0x04000000) = 0x80;
    swi_lz77_vram(packed, (void *)VRAM);                            /* unpack 16 KB of tiles, twice */
    swi_lz77_vram(packed, (void *)(VRAM + 0x10000));
    swi_lz77_vram(packed, (void *)(VRAM + 0x14000));
    for (u32 i = 0; i < 8; i++) ((volatile u32 *)(VRAM + 511 * 32))[i] = 0;
    text_init();
    text_clear();
    put_map(0xE000, 0); put_map(0xE800, 1); put_map(0xF000, 2);
    scene_palettes(battle);
    fade(0, 512, 0, 0);
    copy((void *)PAL, pal_faded, 1024);
    seed = 99 + battle;
    for (u32 i = 0; i < 128; i++) {
        struct sprite *s = &sprites[i];
        order[i] = i;
        s->x = rnd() % 240; s->y = rnd() % 160;
        s->vx = (s32)(rnd() % 3) - 1; s->vy = (s32)(rnd() % 3) - 1;
        s->kind = i; s->pal = 2 + (i & 7); s->flags = i & 1; s->prio = 1 + (i & 1); s->tile = (i * 32) & 0x3E0;
        s->shape = battle ? 0 : 2; s->size = battle ? (i < 2 ? 3 : i < 6 ? 2 : 1) : 2;
        s->angle = i * 100; s->zoom = i * 9; s->timer = i & 7; s->frame = 0;
        for (u32 k = 0; k < 8; k++) s->data[k] = rnd();
        if (battle && i >= 6) { s->flags |= i & 2; if (i & 4) s->flags |= 4; }
        if (i < 2) { s->vx = s->vy = 0; s->x = 30 + i * 110; s->y = 60 - i * 40; s->prio = 2; }
    }
    R16(0x04000008) = 0x1F08;                                       /* text: letters at 0x8000, map 31 */
    R16(0x0400000A) = 0x1E01; R16(0x0400000C) = 0x1D02; R16(0x0400000E) = 0x1C03;
    if (battle) {
        R16(0x04000050) = 0x3F42; R16(0x04000052) = 0x0808;         /* BG1 half transparent, sprites too where they ask for it */
        R16(0x04000040) = 0x08E8; R16(0x04000044) = 0x0898;         /* a window */
        R16(0x04000048) = 0x003F; R16(0x0400004A) = 0x003D;
        R16(0x04000000) = 0x3F40;
        want_hdma = 1;
    } else {
        R16(0x04000050) = 0;
        R16(0x04000000) = 0x1F40;
    }
    want_oam = want_pal = 1;
}

static u32 scene_work = 128;
static NOINLINE void scene_frame(u32 battle, u32 t)
{
    u32 count = battle ? 60 : 16, tasks = (battle ? 215 : 60) * scene_work >> 7, r = t;
    for (u32 i = 0; i < count; i++) sprite_fns[(i * 7 + (t >> 5)) & 31](&sprites[i]);
    for (u32 i = 0, k = 0; i < tasks; i++) { r += task_fns[k](r + i); k += 11; if (k >= 60) k -= 60; }
    world_vars[0] = r;
    sort_sprites(count);
    build_oam(count, battle);
    if (battle) {
        fade(0, 512, 4 + (sines[t & 63] >> 6), 0x7C1F >> (t >> 6 & 7));
        u16 *h = hdma_table[t & 1];
        for (u32 y = 0; y < 160; y++) h[y] = (sines[(y + t) & 63] >> 4) + t;
        want_hdma = 1 + (t & 1);
        scroll[2] = h[0];
        scroll[4] = t >> 1; scroll[5] = t >> 2; scroll[6] = 0; scroll[7] = 0;
    } else {
        for (u32 k = 1; k < 4; k++) { scroll[k * 2] = t; scroll[k * 2 + 1] = t >> 1; }
        if (!(t & 15)) {                                            /* the next column of the map */
            u32 x = (t >> 3) & 31;
            for (u32 y = 0; y < 32; y++) ((volatile u16 *)(VRAM + 0xE000))[y * 32 + x] ^= 4;
        }
        if (!(t & 7)) fade(0, 64, t >> 5 & 7, 0x2000);
    }
}

/* ------------------------------------------------------------------ the third scene: one effect after the other, a second each */
#define EFFECTS 32
/* sprites that keep crossing all four edges. kind: bit 0 turned, 1 see-through, 2 shape of a window (every third), 3 with 256 colours,
 * 4 small ones only */
static NOINLINE void effect_sprites(u32 count, u32 kind, u32 t)
{
    u16 *o = oam_buffer;
    for (u32 i = 0; i < 128; i++, o += 4) {
        u32 shape = i % 3, size = kind & 16 ? i >> 2 & 1 : (i * 7 >> 2) & 3, mode = kind & 4 ? (i % 3 ? 0 : 2) : kind & 2 ? 1 : 0;
        u32 x = (i * 53 + t * (1 + (i & 3))) % 320, y = (i * 91 + t * (i >> 2 & 1) + (t >> 1)) % 224;
        if (i & 1) x = 319 - x;
        if (i >= count) { o[0] = 0x200; continue; }
        o[0] = (y + 192 & 255) | (kind & 1 ? (i & 8 ? 0x300 : 0x100) : 0) | mode << 10 | (kind & 8 ? 0x2000 : 0) | shape << 14;
        o[1] = (x + 448 & 511) | (kind & 1 ? (i & 31) << 9 : (i & 3) << 12) | size << 14;
        o[2] = (i * 40 & 0x3E0) | (1 + (i & 1)) << 10 | (2 + (i & 7)) << 12;
    }
    if (kind & 1)
        for (u32 i = 0; i < 32; i++) {
            u32 a = t * (1 + (i & 3)) + i * 9 >> 1; s32 z = 96 + (i * 57 + t * 2 & 511);
            oam_buffer[i * 16 + 3] = sines[a + 16 & 63] * z >> 8; oam_buffer[i * 16 + 7] = sines[a & 63] * z >> 8;
            oam_buffer[i * 16 + 11] = -sines[a & 63] * z >> 8; oam_buffer[i * 16 + 15] = sines[a + 16 & 63] * z >> 8;
        }
}
static NOINLINE void effect_frame(u32 t)
{
    static const u8 sprite_kind[EFFECTS] = { 0, 0, 0, 0, 0, 0, 0, 1, 0, 4, 5, 4, 1, 0, 0, 0, 2, 3, 3, 2, 0, 0, 0, 1, 0, 8, 0, 1, 1, 0, 18, 5 };
    static const u8 sprite_count[EFFECTS] = { 16, 16, 16, 16, 16, 16, 24, 24, 24, 24, 24, 24, 24, 24, 16, 16, 24, 32, 32, 40, 16, 16, 16, 24, 96, 48, 96, 32, 64, 24, 64, 32 };
    u32 n = (t >> 6) % EFFECTS, f = t & 63, disp = 0x1F40, mosaic = 0, blend = 0, alpha = 0, bright = 0, h0 = 0, h1 = 0, v0 = 160, v1 = 160;
    u32 in = 0x3F3F, out = 0x3F3F, cnt1 = 0x1E01, cnt2 = 0x1D02, cnt3 = 0x1C03, back = 0x3F00, x = t * 7 % 240;
    u16 *h = hdma_table[t & 1];
    if (!f) {
        want_hdma = 0;
        if (n == 1)                                                 /* mirror tiles, others in every round */
            for (u32 i = 0; i < 0xC00; i++) if (((volatile u16 *)(VRAM + 0xE000))[i] != 511) ((volatile u16 *)(VRAM + 0xE000))[i] ^= (i ^ i >> 5) << 10 & 0xC00;
        text_dec(17, 0, n, 2, 0);
        text_dec(26, 0, t / (64 * EFFECTS) + 1, 3, 1);
    }
    for (u32 k = 1; k < 4; k++) { scroll[k * 2] = t * k; scroll[k * 2 + 1] = t >> (k & 1); }
    switch (n) {
    case 0: cnt3 |= (f >> 4) << 14; cnt2 |= (3 - (f >> 4)) << 14; scroll[6] = t * 5; scroll[7] = t * 3; break;      /* sizes of maps */
    case 1: break;
    case 2: cnt3 |= 0x80; cnt2 |= f & 32 ? 0x80 : 0; break;                                                         /* 256 colours */
    case 3: mosaic = (f >> 2) * 0x11; cnt1 |= 0x40; cnt2 |= 0x40; cnt3 |= 0x40; break;                              /* mosaic */
    case 4: mosaic = (f & 15) | (15 - (f >> 2)) << 4; cnt2 |= 0x40; cnt3 |= 0x40; break;
    case 5: mosaic = (f & 15) | (f >> 2) << 4; cnt3 |= 0x40; cnt1 |= 0x40; disp |= 0x2000; h0 = x << 8 | (x + f + 1 > 240 ? 240 : x + f + 1); v0 = 20 << 8 | 120; out = 0x3F19; break;
    case 6: disp |= 0x2000; h0 = x << 8 | (x + (f >> 2) > 240 ? 240 : x + (f >> 2)); v0 = 8 << 8 | 150; out = 0x3F19; break;     /* windows, narrow ones too */
    case 7: disp |= 0x6000; h0 = f << 8 | 200; v0 = 10 << 8 | 100; h1 = 20 << 8 | (150 - f); v1 = f << 8 | 140; in = 0x1735; out = 0x3F19; break;
    case 8: disp |= 0x6000; h0 = f >> 2; v0 = 160; h1 = (240 - (f >> 2)) << 8 | 240; v1 = 160; in = 0x1115; out = 0x3F1F; break;
    case 9: disp |= 0x8000; out = f & 32 ? 0x1D13 : 0x1B1D; break;                                                  /* sprites as windows */
    case 10: disp |= 0x8000; out = f & 32 ? 0x331D : 0x1D33; blend = 0xBE; bright = f >> 2; break;
    case 11: disp |= 0xA000; h0 = 60 << 8 | 180; v0 = 40 << 8 | 120; in = 0x1F3F; out = 0x371B; blend = 0x3C42; alpha = 0x0A0A; break;
    case 12: blend = 0x9E; bright = f >> 2; break;                                                                  /* lighter, darker */
    case 13: blend = 0xDE; bright = f >> 2; break;
    case 14: blend = 0x3C42; alpha = (f >> 2) | (16 - (f >> 2)) << 8; break;                                        /* see-through backgrounds */
    case 15: blend = 0x3C42; alpha = 0x0C0C + (f >> 4) * 0x0101; break;
    case 16: blend = back; alpha = 0x080C; break;                                                                   /* see-through sprites */
    case 17: blend = back; alpha = 0x080C; break;
    case 18: blend = back; alpha = 0x1010; break;
    case 19: blend = back; alpha = 0x0C0C; disp |= 0x2000; h0 = x << 8 | (x + f > 240 ? 240 : x + f); v0 = 160; out = 0x3F3B; break;
    case 20: for (u32 y = 0; y < 160; y++) h[y] = (sines[(y * 2 + t) & 63] >> 4) + t; hdma_to = 0x04000014; break;  /* another value on every line: x scroll, */
    case 21: for (u32 y = 0; y < 160; y++) h[y] = (sines[(y + t) & 63] >> 5) + t; hdma_to = 0x04000016; break;      /* y scroll, */
    case 22: for (u32 y = 0; y < 160; y++) { u32 w = sines[(y >> 2) + (t >> 2) & 63] + 256 >> 2; h[y] = (120 - (w * 15 >> 4)) << 8 | (120 + (w * 15 >> 4)); }
        hdma_to = 0x04000040; disp |= 0x2000; v0 = 160; h0 = h[0]; out = 0x3F19; break;                             /* the edges of a window, */
    case 23: for (u32 y = 0; y < 160; y++) h[y] = (sines[(y >> 1) + t & 63] + 256) >> 5; hdma_to = 0x04000054; blend = 0xDE; bright = h[0]; break;       /* brightness */
    case 26: disp &= ~0x40; break;                                                                                  /* the other order of a sprite's tiles */
    case 28: break;
    case 29: disp = f & 32 ? 0x1D41 : 0x1540; break;                                                                /* a turned background; some layers off */
    case 30: blend = back; alpha = 0x0810; break;
    case 31: disp |= 0xE000; h0 = x << 8 | (x + f > 240 ? 240 : x + f); v0 = 160; h1 = 40 << 8 | 200; v1 = 50 << 8 | 110; in = 0x3F2F; out = 0x371D;
        blend = 0x3C44; alpha = 0x080C; mosaic = 0x33; cnt3 |= 0x40; break;
    }
    effect_sprites(sprite_count[n], sprite_kind[n], t);
    if (n >= 20 && n <= 23) want_hdma = 1 + (t & 1);
    const u16 now[14] = { disp, cnt1, cnt2, cnt3, h0, h1, v0, v1, in, out, mosaic, blend, alpha, bright };
    for (u32 i = 0; i < 14; i++) effect_regs[i] = now[i];
    want_effect = 1;
}
static void effects_start(void)
{
    static const u16 turned[8] = { 0x0100, 0x0020, 0xFFE0, 0x0100, 0, 0, 0, 0 };
    scene_start(0);
    for (u32 i = 0; i < 8; i++) R16(0x04000020 + i * 2) = turned[i];
    text(10, 0, "EFFECT", 0); text(20, 0, "ROUND", 0);
}

/* ------------------------------------------------------------------ first screen */
static void check_screen(void)
{
    want_oam = want_pal = want_hdma = want_effect = 0;
    R16(0x04000050) = 0; R16(0x0400004C) = 0;
    hdma_to = 0x04000014;
    for (u32 i = 0; i < 8; i++) scroll[i] = 0;
    fill((void *)OAM, 0x200, 1024);
    ((volatile u16 *)PAL)[0] = 0x2000;
    for (u32 p = 0; p < 4; p++) ((volatile u16 *)PAL)[(12 + p) * 16 + 1] = ink[p];
    text_init();
    text_clear();
    R16(0x04000008) = 0x1F08;
    R16(0x04000000) = 0x0140;
    text(10, 0, "gPSP64 TEST PROGRAM", 1);
    line = 2;
    failures = 0;
    static const char *names[5] = { 0 };
    check_ram_code(iw_code, names);
    check_ram_code(ew_code, names);
    check_swaps();
    check_cartridge();
    save_line = line;
    check_save();
    check_clock();
    text(1, 9, "Saved so far:", 0);
    text(1, 10, "Clock:", 0);
    text(1, 11, "Buttons:", 0);
    text(1, 13, "START  save something", 3);
    text(1, 14, "A      walking scene", 3);
    text(1, 15, "B      battle scene", 3);
    text(1, 16, "R      effects    SELECT back", 3);
    text(1, 18, failures ? "Something FAILED, see above" : "All checks passed", failures ? 2 : 1);
}
static void two(u32 x, u32 y, u32 bcd) { text_hex(x, y, bcd, 2, 0); }

int main(void)
{
    draw_tiles();
    lz_words = pack(scratch, 0x4000, packed);
    R16(0x04000204) = 0x4014;                                       /* cartridge speed as commercial games set it */
    irq_table[0] = vblank;
    R16(0x04000004) = 8;
    R16(0x04000200) = 1;
    R16(0x04000208) = 1;
    check_screen();
    sound_start();
    u32 before = 0x3FF, mode = 0, t = 0;
    for (;;) {
        wait_frame();
        u32 k = KEYS, new = k & ~before;
        before = k;
        if (mode == 0) {
            static const char *const key_names[10] = { "A", "B", "SEL", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L" };
            if (!(frames & 7)) clock_read();
            two(10, 10, 0x20); two(12, 10, clock_bytes[0]); text(14, 10, "-", 0); two(15, 10, clock_bytes[1]); text(17, 10, "-", 0); two(18, 10, clock_bytes[2]);
            two(21, 10, clock_bytes[4] & 0x3F); text(23, 10, ":", 0); two(24, 10, clock_bytes[5]); text(26, 10, ":", 0); two(27, 10, clock_bytes[6]);
            text_dec(15, 9, saves, 6, 0);
            text(10, 11, "                    ", 0);
            for (u32 i = 0, x = 10; i < 10 && x < 26; i++) if (k >> i & 1) { text(x, 11, key_names[i], 1); for (const char *c = key_names[i]; *c; c++) x++; x++; }
            if (new & KSTART) { text(23, 9, "saving", 2); do_save(); text(23, 9, "      ", 0); line = save_line; check_save(); }
            if (new & KR) { mode = 3; t = 0; effects_start(); }
            else if (new & (KA | KB)) { mode = new & KA ? 1 : 2; t = 0; scene_start(mode - 1); text(10, 0, mode == 1 ? "WALKING" : "BATTLE", 0); }
        } else {
            if (new & KSELECT) { mode = 0; check_screen(); continue; }
            if (mode == 3) { effect_frame(t++); continue; }
            if (new & KUP) scene_work += 16;
            if (new & KDOWN) scene_work -= 16;
            scene_frame(mode - 1, t++);
            if (!(t & 31)) text_dec(20, 0, frames, 6, 0);
        }
    }
}
