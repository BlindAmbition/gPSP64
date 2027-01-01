/* A GBA program for tests/channels.py: one sound setting after another, 40 frames each (8 of them silent), written to
 * the registers the way Nintendo's sound library does it. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#define R8(a) (*(volatile u8 *)(0x04000000 + (a)))
#define R16(a) (*(volatile u16 *)(0x04000000 + (a)))
#define R32(a) (*(volatile u32 *)(0x04000000 + (a)))

static const u32 waves[4][4] = {
    { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 },         /* triangle-like */
    { 0xFFFFFFFF, 0xFFFFFFFF, 0x00000000, 0x00000000 },         /* square */
    { 0x33221100, 0x77665544, 0xBBAA9988, 0xFFEEDDCC },         /* saw */
    { 0xC8EFFEC8, 0x37100137, 0xC8EFFEC8, 0x37100137 },         /* sine, two rounds */
};
extern void irq_main(void);
void irq_handler(void) { u32 f = R16(0x202); R16(0x202) = f; *(volatile u16 *)0x03007FF8 |= f; }
static u32 frame;
static void one_frame(void)
{
    __asm__ volatile("swi 5" ::: "r0", "r1", "r2", "r3", "memory");
    R16(0) = 0;
    *(volatile u16 *)0x05000000 = ++frame;
}
static u32 due;
static void wait(u32 n) { while (n--) one_frame(); }
static void until(u32 more) { due += more; while (frame < due) one_frame(); }
static void quiet(void)
{
    R8(0x63) = 8; R8(0x65) = 0x80; R8(0x69) = 8; R8(0x6D) = 0x80; R8(0x70) = 0; R8(0x79) = 8; R8(0x7D) = 0x80;
    R16(0x82) = 0x0A0E;                                         /* full volume; both FIFOs off */
    R8(0x80) = 0x77; R8(0x81) = 0xFF;
}
static void set_wave(u32 w)                                     /* bank 1 selected, the wave written, bank 0 selected */
{
    R8(0x70) = 0x40;
    R32(0x90) = waves[w][0]; R32(0x94) = waves[w][1]; R32(0x98) = waves[w][2]; R32(0x9C) = waves[w][3];
    R8(0x70) = 0;
}
static void wave_note(u32 volume, u32 rate) { R8(0x72) = 0; R8(0x73) = volume; R8(0x70) = 0x80; R8(0x74) = rate; R8(0x75) = 0x80 | rate >> 8; }
static void square(u32 at, u32 duty, u32 volume, u32 rate)      /* at: 0x62 or 0x68; volume: with envelope */
{
    if (at == 0x62) R8(0x60) = 8;
    R8(at) = duty << 6; R8(at + 1) = volume; R8(at == 0x62 ? 0x64 : 0x6C) = rate; R8(at == 0x62 ? 0x65 : 0x6D) = 0x80 | rate >> 8;
}

int main(void)
{
    u32 i;
    *(volatile u32 *)0x03007FFC = (u32)irq_main;
    R16(4) = 8;
    R16(0x200) = 1;
    R16(0x208) = 1;
    R16(0x84) = 0x80;
    R16(0x88) = 0x4200;
    quiet();
    until(40);
#define CASE(x) do { x; until(32); quiet(); until(8); } while (0)
    for (i = 0; i < 4; i++) CASE(square(0x62, i, 0xF0, 1500));                          /* 0: the four shapes */
    for (i = 0; i < 4; i++) CASE(square(0x68, i, 0xA0, 1750 + 60 * i));                 /* 4 */
    CASE(square(0x62, 2, 0xF1, 1600)); CASE(square(0x68, 2, 0x0B, 1600)); CASE(square(0x68, 2, 0x82, 1800));   /* 8: envelopes */
    CASE((square(0x62, 2, 0xF0, 1300), R8(0x60) = 0x17, R8(0x65) = 0x85));              /* 11: sweeps */
    CASE((square(0x62, 2, 0xF0, 1900), R8(0x60) = 0x2C, R8(0x65) = 0x87));
    CASE((R8(0x60) = 8, R8(0x62) = 0x80 | 20, R8(0x63) = 0xF0, R8(0x64) = 0, R8(0x65) = 0xC6));                /* 13: length */
    for (i = 0; i < 4; i++) CASE((set_wave(i), wave_note(0x20, 1400 + 100 * i)));       /* 14: waves */
    for (i = 0; i < 4; i++) CASE((set_wave(0), wave_note((u8[]){ 0x80, 0x40, 0x60, 0 }[i], 1700)));            /* 18: wave volumes */
    CASE((set_wave(1), wave_note(0x20, 1600), wait(10), wave_note(0x20, 1700)));        /* 22: same wave, new note */
    CASE((set_wave(0), R8(0x70) = 0x40, wave_note(0x20, 1600), wait(1), R8(0x70) = 0xC0, R8(0x75) = 0x86));    /* 23: the other bank */
    CASE((set_wave(1), R8(0x70) = 0x20, wave_note(0x20, 1700), R8(0x70) = 0xA0, R8(0x75) = 0x86));             /* 24: both banks */
    for (i = 0; i < 6; i++) CASE((R8(0x78) = 0, R8(0x79) = 0xF0, R8(0x7C) = (u8[]){ 0x22, 0x47, 0x61, 0x2A, 0x4B, 0x00 }[i], R8(0x7D) = 0x80));   /* 25: noise */
    for (i = 0; i < 4; i++) CASE((R8(0x81) = (u8[]){ 0x1F, 0xF1, 0x88, 0x40 }[i], square(0x62, 2, 0xF0, 1500), set_wave(0), wave_note(0x20, 1750), /* 31: sides */
                                  R8(0x78) = 0, R8(0x79) = 0xA0, R8(0x7C) = 0x33, R8(0x7D) = 0x80));
    for (i = 0; i < 3; i++) CASE((R8(0x82) = 0x0C | i, square(0x68, 2, 0xF0, 1500)));   /* 35: the PSG's own volume */
    CASE((R8(0x80) = 0x25, square(0x68, 2, 0xF0, 1500)));                               /* 38: left and right volume */
    while (1) wait(1);
}
