/* Bare-metal N64 layer: no OS, no interrupts but the start of a field, everything else polled or left to DMA. */
#ifndef SYS_H
#define SYS_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;

#define IO(a)       (*(volatile u32 *)(a))
#define PHYS(p)     ((u32)(p) & 0x1FFFFFFFu)
#define UNCACHED(p) ((void *)((u32)(p) | 0x20000000u))
#define ALIGNED(n)  __attribute__((aligned(n)))

#define MI_MODE      IO(0xA4300000)
#define MI_INTR      IO(0xA4300008)
#define MI_MASK      IO(0xA430000C)
#define INTR_SI      0x02
#define INTR_AI      0x04
#define INTR_VI      0x08
#define INTR_PI      0x10
#define INTR_DP      0x20

#define VI_REG(n)    IO(0xA4400000 + (n) * 4)
#define VI_ORIGIN    IO(0xA4400004)
#define VI_CURRENT   IO(0xA4400010)

#define AI_DRAM_ADDR IO(0xA4500000)
#define AI_LEN       IO(0xA4500004)
#define AI_CONTROL   IO(0xA4500008)
#define AI_STATUS    IO(0xA450000C)
#define AI_DACRATE   IO(0xA4500010)
#define AI_BITRATE   IO(0xA4500014)
#define AI_FULL      0x80000000u
#define AI_BUSY      0x40000000u

#define PI_DRAM_ADDR IO(0xA4600000)
#define PI_CART_ADDR IO(0xA4600004)
#define PI_RD_LEN    IO(0xA4600008)
#define PI_WR_LEN    IO(0xA460000C)
#define PI_STATUS    IO(0xA4600010)
#define PI_DOM1(n)   IO(0xA4600014 + (n) * 4)
#define PI_DOM2(n)   IO(0xA4600024 + (n) * 4)

#define SI_DRAM_ADDR IO(0xA4800000)
#define SI_PIF_RD    IO(0xA4800004)
#define SI_PIF_WR    IO(0xA4800010)
#define SI_STATUS    IO(0xA4800018)

#define DPC_START    IO(0xA4100000)
#define DPC_END      IO(0xA4100004)
#define DPC_STATUS   IO(0xA410000C)

#define CART_ROM     0x10000000u

extern u32 boot_memsize, boot_flags;
#define TV_TYPE ((boot_flags >> 16) & 0xFF)     /* 0 PAL, 1 NTSC, 2 MPAL */
extern u8 _end[];

/* crt0.S */
void dcache_wb(const void *p, u32 len);
void dcache_wbinv(const void *p, u32 len);
void dcache_inv(const void *p, u32 len);
void icache_inv(const void *p, u32 len);
void dcache_flush_all(void);

/* time */
static inline u32 ticks(void)
{
    u32 c;
    __asm__ volatile("mfc0 %0, $9\n\tnop" : "=r"(c));
    return c;
}
extern u32 tick_hz;
void time_calibrate(void);
u32  vi_clock(void);
u32  field_clocks(void);                        /* so many of them in a field, a 50th or 60th of a second */
void wait_us(u32 us);
int  wait_vblank(void);

/* The CPU's timer goes off when nobody has called watch() for eight seconds: something in here waits for ever. Then
 * platform_stuck() in player.c says where. */
static inline void watch(void) { __asm__ volatile("mtc0 %0, $11" :: "r"(ticks() + tick_hz * 8)); }
static inline void watch_stop(void)            /* no interrupts any more */
{
    u32 s;
    __asm__ volatile("mfc0 %0, $12\n\tnop\n\tori %0, %0, 1\n\txori %0, %0, 1\n\tmtc0 %0, $12\n\tnop\n\tnop\n\tnop" : "=r"(s));
}

void sys_init(void);
void chain_to(u32 cart, u32 bytes, u32 entry) __attribute__((noreturn));      /* another program instead of this one */
void fatal(const char *title, const char *fmt, ...) __attribute__((noreturn));

/* cartridge */
void cart_read(void *dst, u32 cart_addr, u32 len);
void cart_start(void *dst, u32 cart_addr, u32 len);     /* does not wait; everything else here does */
int  cart_busy(void);
void cart_write(const void *src, u32 cart_addr, u32 len);
void cart_wait(void);
u32  cart_word(u32 cart_addr);
void cart_word_write(u32 cart_addr, u32 v);

/* PIF */
void pif_start(const u8 in[64]);                /* send now, answer later */
int  pif_result(u8 out[64]);                    /* 0 = not ready, 1 = here, -1 = nothing asked */
int  pif_exec(const u8 in[64], u8 out[64]);     /* wait for the answer; 0 = PIF stuck */

/* picture */
void colours_set(int which);                    /* colour.c, SET_COLOURS() */
#define SCREEN_W 240
#define SCREEN_H 160
enum { VIEW_FIT, VIEW_SHARP, VIEW_COUNT };
void video_init(void);
void video_view(int view);
void video_height(int lines);                   /* of the pictures from now on, SCREEN_H unless the screen setting makes others */
int  video_view_lines(void);                    /* how many lines the picture has on the TV: 213 or 160 */
u16 *video_back(void);                          /* a buffer that is not in use, cached */
void video_show(u16 *frame, u32 field);         /* this one is finished and written back; to be shown from this field on */
void video_start(void);                         /* begin to count fields */
typedef struct { u32 fields, ticks, next, at, origin, drawn; } video_state;    /* fastmem.S knows this order */
extern volatile video_state video_irq;          /* fields so far; the time of the last one; next: a picture that waits, or 0; drawn: when the RDP was done */
extern int video_busy;                          /* player.c: a picture is being drawn or waiting. Call this often until */
void video_poll(void);                          /* it is not */
void video_text(u16 *frame, int x, int y, u16 colour, const char *s);
#define RGB(r, g, b) ((u16)(((r) >> 3) << 11 | ((g) >> 3) << 6 | ((b) >> 3) << 1 | 1))

int  snprintf(char *out, size_t size, const char *fmt, ...);
int  vsnprintf(char *out, size_t size, const char *fmt, __builtin_va_list ap);
int  printf(const char *fmt, ...);
#endif
