/* Shared by the N64 player (test builds) and the PC reference: the same numbers from both, or something is wrong. */
#ifndef TESTLOG_H
#define TESTLOG_H

static u32 test_buttons(const gba_script_step *s, u32 frame)
{
    u32 b = 0;
    for (int i = 0; i < GBA_SCRIPT_MAX && s[i].to; i++)
        if (frame >= s[i].from && frame < s[i].to && (!s[i].every || (frame - s[i].from) % s[i].every < 4)) b |= s[i].buttons;
    return b;
}

static u32 hash_words(u32 h, const u32 *p, u32 bytes)           /* GBA memory reads as the same words on both */
{
    for (u32 i = 0; i < bytes / 4; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static u32 test_picture(const u16 *picture)
{
    u32 h = 2166136261u;
    for (int i = 0; i < 240 * 160; i++) h = (h ^ (picture[i] & 0xFFFE)) * 16777619u;
    return h;
}
static void test_line(gba_test_line *l, const s16 *samples, u32 frames, int quick)      /* all but the picture */
{
    u32 h = 2166136261u;
    for (u32 i = 0; i < frames * 2; i++) h = (h ^ (u16)samples[i]) * 16777619u;
    l->sound = h;
    l->memory = l->check = l->soft = 0;
    if (quick) return;
    h = hash_words(2166136261u, (const u32 *)ewram, 0x40000);
    h = hash_words(h, (const u32 *)(iwram + 0x8000), 0x8000);
    h = hash_words(h, (const u32 *)vram, 0x18000);
    h = hash_words(h, (const u32 *)oam_ram, 0x400);
    h = hash_words(h, (const u32 *)palette_ram, 0x400);
    for (int i = 0; i < 17; i++) h = (h ^ reg[i]) * 16777619u;
    l->memory = h;
}
#endif
