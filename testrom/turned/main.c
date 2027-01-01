/* A GBA program that fills the picture with sprites turned and scaled at random, many of them far beyond the edges: plain, see-through, with an
 * object window, and few but huge. For tests/compare.py --check. Contains no game data. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef short s16; typedef int s32;
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
static u32 seed;
static u32 rnd(void) { seed = seed * 1103515245 + 24691; return seed >> 16; }
/* r0 / r1: quotient in r0, remainder in r1 */
__attribute__((naked)) void __aeabi_uidivmod(void) { __asm__("swi 6\n bx lr"); }
static const s16 sine[64] = { 0,25,50,74,98,121,142,162,181,198,213,226,237,245,251,255,256,255,251,245,237,226,213,198,181,162,142,121,98,74,50,25,
    0,-25,-50,-74,-98,-121,-142,-162,-181,-198,-213,-226,-237,-245,-251,-255,-256,-255,-251,-245,-237,-226,-213,-198,-181,-162,-142,-121,-98,-74,-50,-25 };
int main(void)
{
    seed = 12345; R16(0x04000000) = 0x0080;
    for (int i = 0; i < 256; i++) { R16(0x05000000 + i * 2) = i * 37 * 3 & 0x7FFF; R16(0x05000200 + i * 2) = (i * 0x1D31 ^ i << 9) & 0x7FFF; }
    R16(0x05000000) = 0x2108;
    for (u32 i = 0; i < 0x2000; i++) {                          /* sprites: each tile a frame and a pattern, some see-through dots */
        u32 v = rnd() | rnd() << 16;
        if (i % 8 == 0 || i % 8 == 7) v = 0x11111111;
        if (i % 24 == 3) v &= 0xFFF00FFF;
        R32(0x06010000 + i * 4) = v;
    }
    for (u32 i = 0; i < 0x400; i++) R32(0x06000000 + i * 4) = (rnd() | rnd() << 16) & 0x33333333;
    for (u32 i = 0; i < 0x400; i++) R16(0x06004000 + i * 2) = (rnd() & 0x3F) | (rnd() & 0xF) << 12;
    R16(0x04000008) = 0x0800 | 3;                               /* BG0: tiles at 0, map at 0x4000 */
    for (u32 frame = 0; ; frame++) {
        while (R16(0x04000006) >= 160) {}
        while (R16(0x04000006) < 160) {}
        u32 kind = frame / 64 % 4;                              /* plain, see-through, with an object window, few and huge */
        for (int k = 0; k < 32; k++) {
            u32 a = rnd() & 63; s32 zx, zy;
            u32 z = rnd() & 7;
            zx = z < 2 ? 8 + (rnd() & 63) : z < 5 ? 100 + (rnd() & 255) : 256 + (rnd() & 1023); zy = rnd() & 1 ? zx : z < 2 ? 8 + (rnd() & 63) : 100 + (rnd() & 511);
            R16(0x07000006 + k * 32) = sine[a + 16 & 63] * zx >> 8; R16(0x0700000E + k * 32) = sine[a] * zx >> 8;
            R16(0x07000016 + k * 32) = -sine[a] * zy >> 8; R16(0x0700001E + k * 32) = sine[a + 16 & 63] * zy >> 8;
        }
        u32 n = kind == 3 ? 6 : 24;
        for (u32 i = 0; i < 128; i++) {
            u32 shape = rnd() % 3, size = rnd() & 3, big = rnd() & 1, mode = kind == 1 && rnd() & 1 ? 1 : kind == 2 && i % 6 == 0 ? 2 : 0;
            if (size == 3 && big) size = 2;                     /* those go to the other renderer */
            if (i >= n) { R16(0x07000000 + i * 8) = 0x0200; continue; }
            R16(0x07000000 + i * 8) = ((rnd() % 290) - 70 & 0xFF) | (rnd() & 1 ? 0x300 : 0x100) | mode << 10 | big << 13 | shape << 14;
            R16(0x07000002 + i * 8) = ((rnd() % 380) - 130 & 0x1FF) | (rnd() & 31) << 9 | size << 14;
            R16(0x07000004 + i * 8) = (rnd() & 0x3FE) | (rnd() & 3) << 10 | (rnd() & 15) << 12;
        }
        R16(0x04000050) = kind == 1 ? 0x3F40 & ~0x10 | 0x0100 : 0;
        R16(0x04000052) = 0x0808;
        R16(0x04000048) = 0; R16(0x0400004A) = kind == 2 ? 0x1F11 : 0x3F3F;
        R16(0x04000000) = 0x1140 | (kind == 2 ? 0x8000 : 0);
    }
}
