#include "menu.h"
#include "font.h"
#include <string.h>

/* The list of games has its pictures far up in memory, where the player's program does not go: the last one stays on the screen while the
 * player is loaded over this program. Three, taking turns: a television may be a few lines behind, so the one that has just gone
 * from the screen is left alone for a while. The settings (panel.c), over a game that stands still, bring their own. */
u16 *ui_ground;
static u16 *pictures[3];
static int count, now;
static u16 *fb;
static const font *const fonts[] = { &text_font, &small_font, &title_font };
static const u8 inks[INK_COUNT][3] = { { 255, 255, 255 }, { 214, 219, 236 }, { 134, 142, 172 }, { 143, 163, 255 }, { 255, 176, 112 } };

void ui_pictures(u16 *ground, u16 *a, u16 *b, u16 *c)
{
    ui_ground = ground;
    pictures[0] = a; pictures[1] = b; pictures[2] = c;
    count = c ? 3 : 2;
    now = 0;
}
/* The change happens between two pictures of the television. Until 5.0 it could be anywhere, and the list flickered: wait_vblank() returns at once
 * when a field has begun since the last time, and that was mostly so after drawing. */
#ifdef PANEL
void ui_field(void)
{
    for (u32 f = video_irq.fields; video_irq.fields == f; ) {}
    watch();
}
void ui_show(u16 *p) { ui_field(); video_irq.origin = VI_ORIGIN = PHYS(p); }
#else
void ui_field(void) { VI_CURRENT = 0; wait_vblank(); }
void ui_show(u16 *p) { ui_field(); VI_ORIGIN = PHYS(p); }
#endif
void ui_screen(void)                                    /* from now on the picture has 320 x 240 dots */
{
    int pal = TV_TYPE == 0, h0 = pal ? 128 : 108, v0 = pal ? 0x5F : 0x25;
    VI_REG(2) = W;
    VI_REG(9) = h0 << 16 | (h0 + 640);
    VI_REG(10) = v0 << 16 | (v0 + 474);
    VI_REG(12) = W * 1024 / 640;
    VI_REG(13) = 1024;
}

#ifndef PANEL
#define PICTURE(n) ((u16 *)(0x80700000u + (n) * 0x40000))
void ui_init(void)
{
    static const u8 bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    ui_pictures(PICTURE(2), PICTURE(0), PICTURE(1), PICTURE(3));
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {                   /* dark blue, a little lighter at the top; mixed dots, or it would have bands */
            int d = bayer[y & 3][x & 3], t = H - y;
            int r = (13 * 16 + t * 16 / 20 + d * 8) / 16, g = (15 * 16 + t * 16 / 18 + d * 8) / 16, b = (28 * 16 + t * 16 / 8 + d * 8) / 16;
            ui_ground[y * W + x] = RGB(r, g, b);
        }
    dcache_wb(ui_ground, W * H * 2);
    ui_show(ui_ground);
    ui_screen();
}
#endif
void ui_begin(void)
{
    now = (now + 1) % count;
    fb = pictures[now];
    memcpy(fb, ui_ground, W * H * 2);
}
void ui_end(void)
{
    dcache_wb(fb, W * H * 2);
    ui_show(fb);
}

static const char *next_char(const char *s, u32 *code)
{
    const u8 *p = (const u8 *)s;
    if (*p < 0x80) { *code = *p; return s + 1; }
    int n = *p >= 0xF0 ? 3 : *p >= 0xE0 ? 2 : *p >= 0xC0 ? 1 : 0;
    u32 c = n == 3 ? *p & 7 : n == 2 ? *p & 15 : *p & 31;
    for (p++; n > 0; n--, p++) { if ((*p & 0xC0) != 0x80) break; c = c << 6 | (*p & 0x3F); }
    *code = c;
    return (const char *)p;
}
static const glyph *find(const font *f, u32 c)
{
    if (c >= 32 && c < 127) return &f->g[c - 32];
    for (int i = 95; i < f->count; i++) if (f->g[i].code == c) return &f->g[i];
    return &f->g['?' - 32];
}
int ui_width(int font_no, const char *s, int bytes)
{
    const char *end = bytes < 0 ? s + strlen(s) : s + bytes;
    int w = 0;
    u32 c;
    while (s < end) { s = next_char(s, &c); w += find(fonts[font_no], c)->step; }
    return w;
}
int ui_text(int font_no, int ink, int x, int y, const char *s, int bytes, int left, int right)
{
    const font *f = fonts[font_no];
    const char *end = bytes < 0 ? s + strlen(s) : s + bytes;
    const u8 *in = inks[ink];
    u32 c;
    while (s < end) {
        s = next_char(s, &c);
        const glyph *g = find(f, c);
        const u8 *d = f->dots + g->at;
        for (int j = 0; j < g->h; j++, d += (g->w + 1) / 2) {
            int py = y + g->y + j;
            if (py < 0 || py >= H) continue;
            u16 *row = fb + py * W;
            for (int i = 0; i < g->w; i++) {
                int a = i & 1 ? d[i / 2] & 15 : d[i / 2] >> 4, px = x + g->x + i;
                if (!a || px < left || px >= right) continue;
                u16 o = row[px];
                int r = o >> 8 & 0xF8, gg = o >> 3 & 0xF8, b = o << 2 & 0xF8;
                r += (in[0] - r) * a / 15; gg += (in[1] - gg) * a / 15; b += (in[2] - b) * a / 15;
                row[px] = RGB(r, gg, b);
            }
        }
        x += g->step;
    }
    return x;
}
int ui_fit(int font_no, int ink, int x, int y, const char *s, int room)
{
    if (ui_width(font_no, s, -1) <= room) return ui_text(font_no, ink, x, y, s, -1, 0, W);
    const char *p = s, *n;
    u32 c;
    room -= ui_width(font_no, "…", -1);
    while (n = next_char(p, &c), ui_width(font_no, s, n - s) <= room) p = n;
    x = ui_text(font_no, ink, x, y, s, p - s, 0, W);
    return ui_text(font_no, ink, x, y, "…", -1, 0, W);
}
int ui_wrap(int font_no, int ink, int x, int y, const char *s, int room)
{
    while (*s) {
        const char *cut = NULL, *p = s, *n;
        u32 c;
        while (*p && *p != '\n') {
            n = next_char(p, &c);
            if (ui_width(font_no, s, n - s) > room) break;
            if (*p == ' ') cut = p;
            p = n;
        }
        if (!*p || *p == '\n' || !cut) cut = p;
        int w = ui_width(font_no, s, cut - s);
        ui_text(font_no, ink, x + (room - w) / 2, y, s, cut - s, 0, W);
        y += fonts[font_no]->height;
        s = cut;
        if (*s == ' ' || *s == '\n') s++;
    }
    return y;
}
void ui_box(int x, int y, int w, int h, u16 colour)
{
    int round = w > 8 && h > 8 ? 3 : 0;
    static const u8 in[3] = { 3, 1, 1 };
    for (int j = 0; j < h; j++) {
        int k = j < h - 1 - j ? j : h - 1 - j, cut = k < round ? in[k] : 0;
        u16 *p = fb + (y + j) * W + x + cut;
        for (int i = cut; i < w - cut; i++) *p++ = colour;
    }
}

/* ------------------------------------------------------------------ buttons */
u32 ui_keys(void)
{
    static const u8 ask[64] = { 1, 4, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, [63] = 1 };
    static u32 before = 0xFFFF, held = 0xFFFF;              /* what is down at the start, from leaving a game, does not count */
    static int beat;
    u8 o[64];
    u32 now = 0;
    if (pif_exec(ask, o) && !(o[1] & 0xC0)) {
        int x = (s8)o[5], y = (s8)o[6];
        now = o[3] << 8 | o[4];
        if (y > 40) now |= KEY_UP;
        if (y < -40) now |= KEY_DOWN;
        if (x > 48) now |= KEY_RIGHT;
        if (x < -48) now |= KEY_LEFT;
    }
    u32 fresh = now & ~before, arrows = now & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_Z | KEY_L | KEY_R);
    before = now;
    if (held == 0xFFFF) { if (!now) held = 0; return 0; }
    if (arrows != held) { held = arrows; beat = 0; }
    else if (arrows && ++beat > 18 && beat % (beat > 90 ? 2 : 4) == 0) fresh |= arrows;
    return fresh;
}
int ui_ask(const char *title, const char *text, const char *a, const char *b)
{
    ui_keys();
    for (;;) {
        ui_begin();
        ui_wrap(TITLE, BRIGHT, 24, 44, title, W - 48);
        ui_wrap(TEXT, NORMAL, 28, 82, text, W - 56);
        int x = 24;
        if (a) { x = ui_text(TEXT, ACCENT, x, 210, "A", -1, 0, W) + 6; x = ui_text(TEXT, NORMAL, x, 210, a, -1, 0, W) + 24; }
        if (b) { x = ui_text(TEXT, ACCENT, x, 210, "B", -1, 0, W) + 6; ui_text(TEXT, NORMAL, x, 210, b, -1, 0, W); }
        ui_end();
        for (;;) {
            u32 k = ui_keys();
            if (a && k & (KEY_A | KEY_START)) return 1;
            if (b && k & KEY_B) return 0;
            ui_field();
        }
    }
}
