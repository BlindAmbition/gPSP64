#include "sys.h"
#include <string.h>
#include "font8x8.h"

u32 boot_memsize, boot_flags;
u32 exc_regs[8];
extern u8 exc_stub[], exc_stub_end[];

/* ------------------------------------------------------------------ small C library */
int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) { if (*a != *b) return (u8)*a - (u8)*b; if (!*a) break; }
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

/* %d %i %u %x %s %c %%, optional zero flag, width and 'l' */
int vsnprintf(char *out, size_t size, const char *f, __builtin_va_list ap)
{
    size_t n = 0;
#define PUT(c) do { if (n + 1 < size) out[n] = (c); n++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { PUT(*f); continue; }
        f++;
        int zero = 0, width = 0;
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        while (*f == 'l') f++;
        if (*f == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            if (!s) s = "(null)";
            for (int k = strlen(s); k < width; k++) PUT(' ');
            while (*s) PUT(*s++);
        } else if (*f == 'c') {
            PUT((char)__builtin_va_arg(ap, int));
        } else if (*f == '%') {
            PUT('%');
        } else if (*f) {
            u32 v = __builtin_va_arg(ap, u32), base = *f == 'x' || *f == 'X' || *f == 'p' ? 16 : 10;
            int neg = 0, len = 0;
            char tmp[12];
            if ((*f == 'd' || *f == 'i') && (s32)v < 0) { neg = 1; v = -v; }
            do { tmp[len++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
            if (neg && zero) { PUT('-'); width--; }
            if (neg && !zero) tmp[len++] = '-';
            for (; width > len; width--) PUT(zero ? '0' : ' ');
            while (len) PUT(tmp[--len]);
        } else break;
    }
#undef PUT
    if (size) out[n < size ? n : size - 1] = 0;
    return n;
}
int snprintf(char *out, size_t size, const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = vsnprintf(out, size, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

/* Messages go to the IS-Viewer port, which emulators print. Off in normal builds: it is cart address space. */
int printf(const char *fmt, ...)
{
#ifdef DEBUG_LOG
    static char buf[256];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    __builtin_va_end(ap);
    if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
    for (int i = 0; i < n; i += 4) {
        u32 w = (u32)(u8)buf[i] << 24 | (u32)(u8)buf[i + 1] << 16 | (u32)(u8)buf[i + 2] << 8 | (u8)buf[i + 3];
        cart_word_write(0x13FF0020 + i, w);
    }
    cart_word_write(0x13FF0014, n);
    return n;
#else
    (void)fmt;
    return 0;
#endif
}

/* ------------------------------------------------------------------ time */
u32 tick_hz = 46875000;

u32 vi_clock(void)
{
    if (TV_TYPE == 0) return 49656530;
    if (TV_TYPE == 2) return 48628316;
    return 48681818;
}
u32 field_clocks(void)
{
    if (TV_TYPE == 0) return 313 * 3178;
    if (TV_TYPE == 2) return 263 * 3090;
    return 263 * 3094;
}
int wait_vblank(void)
{
    u32 t0 = ticks();
    while (!(MI_INTR & INTR_VI))
        if (ticks() - t0 > 9000000) return 0;
    VI_CURRENT = 0;
    return 1;
}
/* An overclocked console may or may not run this counter faster, so measure it against the TV signal. */
void time_calibrate(void)
{
    enum { FIELDS = 8 };
    VI_CURRENT = 0;
    if (!wait_vblank()) return;
    u32 a = ticks();
    for (int i = 0; i < FIELDS; i++) if (!wait_vblank()) return;
    u32 hz = (u32)((u64)(ticks() - a) * vi_clock() / ((u64)FIELDS * field_clocks()));
    if (hz > 20000000 && hz < 200000000) tick_hz = hz;
}
void wait_us(u32 us)
{
    u32 t0 = ticks(), n = (u32)((u64)us * tick_hz / 1000000);
    while (ticks() - t0 < n) {}
}

/* ------------------------------------------------------------------ set-up */
void sys_init(void)
{
    static const u32 vectors[4] = { 0x80000000, 0x80000080, 0x80000100, 0x80000180 };
    for (int i = 0; i < 4; i++) {
        memcpy((void *)vectors[i], exc_stub, exc_stub_end - exc_stub);
        dcache_wbinv((void *)vectors[i], 32);
        icache_inv((void *)vectors[i], 32);
    }
    PI_STATUS = 3;
    SI_STATUS = 0;
    MI_MODE = 0x800;
}

void chain_to(u32 cart, u32 bytes, u32 entry)
{
    extern u8 chain[], chain_end[];
    u8 *far = (u8 *)0x807F0000;
    cart_wait();
    watch_stop();
    MI_MASK = 0x555;                                    /* nothing interrupts it */
    memcpy(far, chain, chain_end - chain);
    IO(0xA4000000) = boot_memsize;                      /* where crt0.S looks for them */
    IO(0xA4000008) = boot_flags;
    dcache_flush_all();
    icache_inv(far, 0x200);
    ((void (*)(u32, u32, u32))far)(cart, bytes, entry);
    __builtin_unreachable();
}

/* ------------------------------------------------------------------ cartridge */
void cart_wait(void)
{
    if (!(PI_STATUS & 3)) return;
    u32 t0 = ticks();
    while (PI_STATUS & 3)
        if (ticks() - t0 > tick_hz) {                   /* 32 KB, the most at a time, take 7 ms */
            u32 s = PI_STATUS;
            PI_STATUS = 3;
            fatal("THE CARTRIDGE DOES NOT ANSWER", "Please photograph this.\n\nstatus %08x\nfrom   %08x\nto     %08x\nlength %08x %08x\ntimes  %x %x %x %x", s,
                  PI_CART_ADDR, PI_DRAM_ADDR, PI_RD_LEN, PI_WR_LEN, PI_DOM1(0), PI_DOM1(1), PI_DOM1(2), PI_DOM1(3));
        }
}

void cart_start(void *dst, u32 cart, u32 len)
{
    dcache_wbinv(dst, len);
    cart_wait();
    PI_DRAM_ADDR = PHYS(dst);
    PI_CART_ADDR = cart;
    PI_WR_LEN = len - 1;
}
void cart_read(void *dst, u32 cart, u32 len)
{
    cart_start(dst, cart, len);
    cart_wait();
    PI_STATUS = 2;
}
int cart_busy(void) { return PI_STATUS & 3; }
void cart_write(const void *src, u32 cart, u32 len)
{
    dcache_wb(src, len);
    cart_wait();
    PI_DRAM_ADDR = PHYS(src);
    PI_CART_ADDR = cart;
    PI_RD_LEN = len - 1;
    cart_wait();
    PI_STATUS = 2;
}
u32 cart_word(u32 cart) { cart_wait(); return IO(cart | 0xA0000000); }
void cart_word_write(u32 cart, u32 v) { cart_wait(); IO(cart | 0xA0000000) = v; cart_wait(); }

/* ------------------------------------------------------------------ PIF: controllers and the cart's clock */
static u8 pif_buf[64] ALIGNED(16);
static int pif_stage;                   /* 0 idle, 1 sending, 2 receiving */

static int si_wait(void)
{
    u32 t0 = ticks();
    while (SI_STATUS & 3) if (ticks() - t0 > 9000000) return 0;
    SI_STATUS = 0;
    return 1;
}
void pif_start(const u8 in[64])
{
    if (!si_wait()) return;
    memcpy(pif_buf, in, 64);
    dcache_wbinv(pif_buf, 64);
    SI_DRAM_ADDR = PHYS(pif_buf);
    SI_PIF_WR = 0x1FC007C0;
    pif_stage = 1;
}
int pif_result(u8 out[64])
{
    if (!pif_stage) return -1;
    if (SI_STATUS & 3) return 0;
    if (pif_stage == 1) {
        SI_STATUS = 0;
        dcache_inv(pif_buf, 64);
        SI_DRAM_ADDR = PHYS(pif_buf);
        SI_PIF_RD = 0x1FC007C0;
        pif_stage = 2;
        return 0;
    }
    SI_STATUS = 0;
    dcache_inv(pif_buf, 64);
    memcpy(out, pif_buf, 64);
    pif_stage = 0;
    return 1;
}
int pif_exec(const u8 in[64], u8 out[64])
{
    int r;
    u32 t0 = ticks();
    while (pif_stage && pif_result(out) == 0) if (ticks() - t0 > 9000000) return 0;
    pif_start(in);
    while ((r = pif_result(out)) == 0) if (ticks() - t0 > 9000000) return 0;
    return r == 1;
}

/* ------------------------------------------------------------------ picture
 * The GBA picture stays 240 x 160 in memory; the N64's video chip does the scaling. */
#define FRAME_BYTES (SCREEN_W * (SCREEN_H + 1) * 2)     /* the renderer uses one spare line */
#define FRAME_SIZE ((FRAME_BYTES + 63) & ~63)
u8 video_frames[4][FRAME_SIZE] ALIGNED(64);             /* the RDP needs 64 */
#define frames video_frames
static u8 *back = frames[0];                            /* the last one given out */
/* The picture changes in the video chip's interrupt (exc_other in fastmem.S), at the start of a field, like in all N64
 * games. Until 4.2 it happened as soon as the beam had left the picture. On the Analogue 3D the end of the picture on
 * the screen then sometimes stayed black: it seems to work a few dozen lines behind the beam. */
volatile video_state video_irq ALIGNED(32);
static int interrupts;

/* Next to the one on the screen and one that waits, the last one given out may still be with the RDP. */
u16 *video_back(void)
{
    u32 next = video_irq.next, on = video_irq.origin;   /* in this order: the interrupt makes the first the second */
    int i = 0;
    while (PHYS(frames[i]) == next || PHYS(frames[i]) == on || frames[i] == back) i++;
    back = frames[i];
    return (u16 *)back;
}

/* To be shown from this field on, instead of one that is still waiting, if there is one */
void video_show(u16 *frame, u32 field)
{
    video_irq.next = 0;
    video_irq.at = field;
    if (interrupts) { video_irq.next = PHYS(frame); return; }
    for (u32 t0 = ticks(); VI_CURRENT > 24 && ticks() - t0 < tick_hz / 20; ) {}
    VI_ORIGIN = video_irq.origin = PHYS(frame);
}

/* From here on video_irq.fields counts. The CPU's timer, see watch(), is the other interrupt. */
void video_start(void)
{
    u32 s;
    VI_CURRENT = 0;
    MI_MASK = 0x9A5;                                    /* the video chip's, the sound chip's and the RDP's: see fastmem.S */
    interrupts = 1;
    watch();
    __asm__ volatile("mfc0 %0, $12\n\tnop\n\tori %0, %0, 0x8401\n\tmtc0 %0, $12\n\tnop\n\tnop" : "=r"(s));
}

static int view_half_lines, view_lines = SCREEN_H;      /* on the TV; in memory */
void video_view(int view)
{
    int pal = TV_TYPE == 0;
    int h0 = pal ? 128 : 108, v0 = pal ? 0x5F : 0x25;           /* the visible 640 x 237 lines */
    int w, h;                                                   /* size on the TV, in 640ths and half lines */
    if (view == VIEW_SHARP) { w = 480; h = 320; }               /* one GBA pixel = one line, two 640ths */
    else { w = 640; h = 426; }                                  /* full width, 3:2 */
    h0 += (640 - w) / 2;
    v0 += (474 - h) / 2;
    VI_REG(9) = h0 << 16 | (h0 + w);
    VI_REG(10) = v0 << 16 | (v0 + h);
    VI_REG(12) = SCREEN_W * 1024 / w;
    VI_REG(13) = view_lines * 2048 / h;
    view_half_lines = h;
}
int video_view_lines(void) { return view_half_lines / 2; }
void video_height(int lines)
{
    view_lines = lines;
    VI_REG(13) = lines * 2048 / view_half_lines;
}

void video_init(void)
{
    static const u32 preset[3][7] = {                           /* burst, v sync, h sync, leap, h, v, v burst */
        { 0x0404233a, 0x00000271, 0x00150c69, 0x0c6f0c6e, 0x00800300, 0x005f0239, 0x0009026b },
        { 0x03e52239, 0x0000020d, 0x00000c15, 0x0c150c15, 0x006c02ec, 0x002501ff, 0x000e0204 },
        { 0x04651e39, 0x0000020d, 0x00040c11, 0x0c190c1a, 0x006c02ec, 0x002501ff, 0x000e0204 },
    };
    int tv = TV_TYPE > 2 ? 1 : TV_TYPE;
    memset(frames, 0, sizeof frames);
    dcache_wbinv(frames, sizeof frames);
    VI_ORIGIN = video_irq.origin = PHYS(frames[3]);
    VI_REG(2) = SCREEN_W;
    VI_REG(3) = 2;
    for (int i = 0; i < 7; i++) VI_REG(5 + i) = preset[tv][i];
    video_view(VIEW_FIT);
    VI_REG(0) = 0x3202;
    VI_CURRENT = 0;
}

void video_text(u16 *frame, int x, int y, u16 colour, const char *s)
{
    for (; *s; s++, x += 8) {
        if (x < 0 || x > SCREEN_W - 8 || y < 0 || y > view_lines - 8) continue;
        u16 *p = frame + y * SCREEN_W + x;
        for (int j = 0; j < 8; j++, p += SCREEN_W) {
            u8 bits = __font_data[(u8)*s * 8 + j];
            for (int i = 0; i < 8; i++) p[i] = bits & (0x80 >> i) ? colour : 1;
        }
    }
}

/* ------------------------------------------------------------------ when things go wrong */
static void stop_screen(const char *title, const char *body)
{
    watch_stop();
    static u16 fb[SCREEN_W * SCREEN_H] ALIGNED(16);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fb[i] = 1;
    video_text(fb, 8, 12, RGB(255, 112, 96), title);
    int x = 8, y = 32;
    char c[2] = { 0, 0 };
    for (; *body; body++) {
        if (*body == '\n') { x = 8; y += 10; continue; }
        if (x == 8 || body[-1] == ' ') {                /* a word: on this line if it fits */
            int n = 0;
            while (body[n] > ' ') n++;
            if (x > 8 && x + n * 8 > SCREEN_W - 8) { x = 8; y += 10; }
        }
        if (x > SCREEN_W - 16) { x = 8; y += 10; if (*body == ' ') continue; }
        c[0] = *body;
        video_text(fb, x, y, RGB(232, 236, 244), c);
        x += 8;
    }
    dcache_flush_all();
    VI_REG(2) = SCREEN_W;                               /* menu/ has other pictures */
    view_lines = SCREEN_H;
    video_view(VIEW_FIT);
    VI_ORIGIN = PHYS(fb);
    for (;;) {}
}
void fatal(const char *title, const char *fmt, ...)
{
    static char buf[512];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    __builtin_va_end(ap);
    printf("FATAL %s: %s\n", title, buf);
    stop_screen(title, buf);
    __builtin_unreachable();
}
void __attribute__((weak)) crash_details(char *out, size_t size) { if (size) *out = 0; }
void exc_screen(void);
void crash(u32 epc, u32 cause, u32 address, u32 ra, u32 sp)
{
    exc_regs[0] = epc; exc_regs[1] = cause; exc_regs[2] = address; exc_regs[4] = ra; exc_regs[5] = sp;
    exc_screen();
    for (;;) {}
}
void exc_screen(void)
{
    static const char *const names[] = { "interrupt", "TLB change", "TLB load", "TLB store", "address load",
        "address store", "bus (code)", "bus (data)", "syscall", "break", "bad instruction", "no coprocessor",
        "overflow", "trap", "-", "FPU" };
    static char more[256];
    u32 code = (exc_regs[1] >> 2) & 31;
    crash_details(more, sizeof more);
    fatal("THE PLAYER CRASHED", "Please photograph this.\n\n%s (%d)\nat   %08x\naddr %08x\nra   %08x  sp %08x\ncause %08x status %08x\n%s",
          code < 16 ? names[code] : "?", code, exc_regs[0], exc_regs[2], exc_regs[4], exc_regs[5], exc_regs[1], exc_regs[3], more);
}
