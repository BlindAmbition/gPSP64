/* A GBA program for tests/copies.py: thousands of random CpuSet and CpuFastSet calls between all kinds of memory, with an
 * interrupt handler that makes some of its own. After each, everything that could have been written is summed up. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
#define RESULTS ((volatile u32 *)0x02030000)            /* how many, then a sum for each */

static u32 seed = 12345;
static u32 rnd(void) { seed = seed * 1664525 + 1013904223; return seed >> 8; }
static __attribute__((noinline)) void cpuset(u32 s, u32 d, u32 n)
{
    register u32 r0 __asm__("r0") = s, r1 __asm__("r1") = d, r2 __asm__("r2") = n;
    __asm__ volatile("swi 0xB" : "+r"(r0), "+r"(r1), "+r"(r2) :: "r3", "memory");
}
static __attribute__((noinline)) void cpufastset(u32 s, u32 d, u32 n)
{
    register u32 r0 __asm__("r0") = s, r1 __asm__("r1") = d, r2 __asm__("r2") = n;
    __asm__ volatile("swi 0xC" : "+r"(r0), "+r"(r1), "+r"(r2) :: "r3", "memory");
}
static const struct { u32 at, bytes; } arena[] = {
    { 0x02000000, 0x2000 }, { 0x03000000, 0x1000 }, { 0x06000000, 0x1000 }, { 0x06013000, 0x1000 }, { 0x05000000, 0x400 }, { 0x07000000, 0x400 },
};
static const u32 in_rom[256] = { 1, 2, 3, [100] = 0x12345678, [200] = 0xDEADBEEF, [255] = 7 };

static u32 vblanks, interrupt_from[64], interrupt_to[64];
extern void irq_main(void);
void irq_handler(void)
{
    u32 f = R16(0x04000202);
    R16(0x04000202) = f;
    R16(0x03007FF8) |= f;
    vblanks++;
    interrupt_from[vblanks & 63] = vblanks;
    cpuset((u32)interrupt_from, (u32)interrupt_to, 64 | 1u << 26);
    cpufastset((u32)&vblanks, (u32)interrupt_to, 32 | 1u << 24);
}

int main(void)
{
    u32 a, i, n = 0;
    for (a = 0; a < 6; a++) for (i = 0; i < arena[a].bytes; i += 2) R16(arena[a].at + i) = rnd();
    RESULTS[0] = 0;
    R32(0x03007FFC) = (u32)irq_main;
    R16(0x04000004) = 0x28 | 80 << 8;                   /* V-blank and line 80 */
    R16(0x04000200) = 5;
    R16(0x04000208) = 1;
    R16(0x04000000) = 0x403;
    for (;;) {
        u32 from = rnd() % 7, to = rnd() % 6, fast = rnd() & 1, mode = rnd() & 0x05000000, wide = fast || mode >> 26 & 1;
        u32 count = rnd() % (rnd() & 3 ? 80 : 700), unit = wide ? 4 : 2, bytes, s, d;
        if (fast) count = (count + 7) & ~7;
        while ((bytes = count * unit) > (from == 6 ? 1024 : arena[from].bytes) || bytes > arena[to].bytes) count = fast ? (count >> 1) & ~7 : count >> 1;
        s = from == 6 ? (u32)in_rom + (rnd() % (1024 - bytes + 1)) : arena[from].at + (rnd() % (arena[from].bytes - bytes + 1));
        d = arena[to].at + (rnd() % (arena[to].bytes - bytes + 1));
        if (from == to && rnd() & 1) d = s + (rnd() % 33) - 16;         /* one on top of the other */
        if (d < arena[to].at || d + bytes > arena[to].at + arena[to].bytes) d = arena[to].at;
        s &= ~1; d &= ~1;
        if (wide && rnd() & 7) { s &= ~3; d &= ~3; }
        if (fast) cpufastset(s, d, count | mode); else cpuset(s, d, count | mode);
        u32 h = n;
        for (a = 0; a < 6; a++) {
            const u32 *p = (const u32 *)arena[a].at, *e = p + arena[a].bytes / 4;
            for (; p < e; p += 4) h = (h ^ p[0]) * 16777619 + (p[1] ^ p[2] << 3) + (p[3] >> 5 ^ p[3]);
        }
        if (n < 0x3F00) RESULTS[1 + n] = h;
        RESULTS[0] = ++n;
        if (!(n & 15)) R16(arena[rnd() % 6].at + (rnd() & 0x3FE)) = rnd();
    }
}
