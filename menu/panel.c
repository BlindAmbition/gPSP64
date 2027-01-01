/* The settings. In the list of games they are a part of menu.c's program. While a game stands still they are a program of their own, which the
 * player loads from the cartridge to where its drawing lists are otherwise (menu/panel.ld): then it can use the player's
 * functions, but not the other way round. panel_start() is where that one begins. */
#include "menu.h"
#include "panel.h"
#include "states.h"
#include "../core/platform.h"
#include "libcart/cart.h"
#include <string.h>

/* ------------------------------------------------------------------ on the card: /gPSP64/settings.txt, one sector, so that it can be written
 * without knowing anything about the file system */
static const struct { char name[16]; u8 shift, bits; } words[] = { { "turbo-speed", 0, 2 }, { "turbo-quiet", 3, 1 }, { "sharp", 4, 1 }, { "figures", 5, 2 }, { "soft", 7, 1 },
    { "colours", 8, 2 }, { "screen", 10, 2 } };
#define WORDS ((int)(sizeof words / sizeof *words))
void settings_text(u8 *sector, u32 settings)
{
    int n = snprintf((char *)sector, 512, "gPSP64 settings\n");
    for (int i = 0; i < WORDS; i++) n += snprintf((char *)sector + n, 512 - n, "%s=%d\n", words[i].name, settings >> words[i].shift & ((1 << words[i].bits) - 1));
    memset(sector + n, ' ', 512 - n);
    sector[511] = '\n';
}
u32 settings_read(const u8 *t, u32 bytes)
{
    u32 s = 0;
    for (u32 at = 0; at < bytes; at++) {
        if (at && t[at - 1] != '\n') continue;
        for (int i = 0; i < WORDS; i++) {
            u32 n = strlen(words[i].name);
            if (at + n + 1 < bytes && !memcmp(t + at, words[i].name, n) && t[at + n] == '=')
                s |= (u32)(t[at + n + 1] - '0' & ((1 << words[i].bits) - 1)) << words[i].shift;
        }
    }
    return s;
}

/* ------------------------------------------------------------------ the menu */
enum { GO_ON, SAVE, LOAD, TURBO, SPEED, SOUND, FILTER, PICTURE, COLOURS, SCREEN, FIGURES, RESTART, LIST, ROWS };
static const char *const labels[ROWS] = { "Continue", "Save state", "Load state", "Turbo  (C-up)", "Turbo speed", "Turbo sound", "Sound", "Picture", "Colours", "Screen", "Debug row", "Restart game", "Back to the game list" };
static const char *const speeds[4] = { "Unlimited", "150%", "200%", "300%" }, *const rows[3] = { "Off", "On", "Detailed" },
    *const colours[3] = { "Natural", "GBA screen", "Bright" }, *const screens[3] = { "Clean", "Scanlines", "CRT" };

#ifdef PANEL
static int slot;                                        /* the save state that is chosen, 0 to 2 */
#endif
static const char *value(const panel_call *c, int row)
{
    switch (row) {
#ifdef PANEL
    case SAVE: case LOAD: return states_text(slot);
#endif
    case TURBO:   return c->turbo ? "On" : "Off";
    case SPEED:   return speeds[SET_SPEED(c->settings)];
    case SOUND:   return c->settings & SET_QUIET ? "Off" : "On";
    case FILTER:  return c->settings & SET_SOFT ? "Soft" : "Clear";
    case PICTURE: return c->settings & SET_SHARP ? "Sharp" : "Full width";
    case COLOURS: return colours[SET_COLOURS(c->settings) % 3];
    case SCREEN:  return screens[SET_SCREEN(c->settings) % 3];
    case FIGURES: return rows[SET_FIGURES(c->settings) % 3];
    }
    return NULL;
}
static void change(panel_call *c, int row, int by)
{
    u32 s = c->settings;
    switch (row) {
    case TURBO:   c->turbo = !c->turbo; break;
    case SPEED:   s = (s & ~3u) | ((s + by) & 3); break;
    case SOUND:   s ^= SET_QUIET; break;
    case FILTER:  s ^= SET_SOFT; break;
    case PICTURE: s ^= SET_SHARP; break;
    case COLOURS: s = (s & ~0x300u) | (SET_COLOURS(s) + 3 + by) % 3 << 8; break;
    case SCREEN:  s = (s & ~0xC00u) | (SET_SCREEN(s) + 3 + by) % 3 << 10; break;
    case FIGURES: s = (s & ~0x60u) | (SET_FIGURES(s) + 3 + by) % 3 << 5; break;
    }
    c->settings = s;
}
#ifdef PANEL
/* A was pressed on one of these rows. 1: back to the game; -1: that has to start again */
static int state_row(int row)
{
    static char text[120];
    if (!states_look()) return 0;
    if (states_there(slot)) {
        snprintf(text, sizeof text, row == SAVE ? "%s\n\nIt is replaced by where you are now." : "%s\n\nYou go back to there. What you have done since then is lost.", states_text(slot));
        if (!ui_ask(row == SAVE ? "Save over this one?" : "Load this state?", text, row == SAVE ? "save" : "load", "back")) return 0;
    }
    return row == SAVE ? states_save(slot) : states_load(slot);
}
#endif
int settings_menu(panel_call *c, int in_game)
{
    u8 row[ROWS];
    int n = 0, at = 0, draw = 1;
    for (int i = 0; i < ROWS; i++)
        if (in_game ? (i != LIST && i != SAVE && i != LOAD) || c->list : i >= SPEED && i <= FIGURES) row[n++] = i;
    int many = n > 11, step = many ? 14 : n > 9 ? 15 : n > 7 ? 17 : 18, head = many ? 24 : 34, height = n * step + head + (many ? 20 : 24), top = 120 - height / 2;
    ui_keys();
    for (;;) {
        if (draw) {
            ui_begin();
            ui_box(38, top, 244, height, RGB(24, 28, 58));
            if (many) ui_text(SMALL, ACCENT, 54, top + 6, "Paused", -1, 0, W);
            else ui_text(TITLE, BRIGHT, 52, top + 8, in_game ? "Paused" : "Settings", -1, 0, W);
            for (int k = 0; k < n; k++) {
                int y = top + head + k * step, chosen = k == at;
                const char *v = value(c, row[k]);
                if (chosen) { ui_box(44, y - 1, 232, step + (many ? 2 : 0), RGB(52, 62, 124)); ui_box(44, y + 2, 3, step < 15 ? 11 : 12, RGB(143, 163, 255)); }
                ui_text(TEXT, chosen ? BRIGHT : NORMAL, 54, y - 1, labels[row[k]], -1, 0, W);
                if (!v) continue;
                int w = ui_width(TEXT, v, -1);
                if (chosen) { ui_text(TEXT, ACCENT, 262, y - 1, ">", -1, 0, W); ui_text(TEXT, ACCENT, 246 - w, y - 1, "<", -1, 0, W); }
                ui_text(TEXT, chosen ? BRIGHT : DIM, 258 - w, y - 1, v, -1, 0, W);
            }
            int y = top + height - (many ? 16 : 19), x = 54;
            x = ui_text(SMALL, ACCENT, x, y, "A", -1, 0, W) + 4; x = ui_text(SMALL, DIM, x, y, "choose", -1, 0, W) + 12;
            x = ui_text(SMALL, ACCENT, x, y, "B", -1, 0, W) + 4; ui_text(SMALL, DIM, x, y, in_game ? "continue" : "back", -1, 0, W);
            ui_end();
            draw = 0;
        } else ui_field();
        u32 k = ui_keys();
        if (!k) continue;
        draw = 1;
        if (k & (KEY_B | KEY_CR)) return PANEL_GO_ON;
        if (k & KEY_DOWN) at = at + 1 < n ? at + 1 : 0;
        if (k & KEY_UP) at = at ? at - 1 : n - 1;
        if (k & KEY_CU && in_game) c->turbo = !c->turbo;
#ifdef PANEL
        if (row[at] == SAVE || row[at] == LOAD) {
            static int looked;
            if (!looked) { looked = 1; if (states_look()) slot = states_newest(); ui_keys(); }          /* only now: that takes the card a moment */
            if (k & (KEY_LEFT | KEY_RIGHT)) slot = (slot + SLOTS + (k & KEY_LEFT ? -1 : 1)) % SLOTS;
            if (k & (KEY_A | KEY_START)) {
                int done = state_row(row[at]);
                if (done) return done < 0 ? PANEL_RESTART : PANEL_GO_ON;
                ui_keys();
            }
            continue;
        }
#endif
        if (k & (KEY_LEFT | KEY_RIGHT | KEY_A | KEY_START)) {
            if (value(c, row[at])) { change(c, row[at], k & KEY_LEFT ? -1 : 1); continue; }
            if (!(k & (KEY_A | KEY_START))) continue;
            if (row[at] == GO_ON) return PANEL_GO_ON;
            if (row[at] == RESTART) {
                if (ui_ask("Restart the game?", "What you have not saved in the game is lost.", "restart", "back")) return PANEL_RESTART;
            } else if (ui_ask("Back to the list?", "What you have not saved in the game is lost.", "leave", "back")) return PANEL_LIST;
            ui_keys();
        }
    }
}

#ifdef PANEL
/* ------------------------------------------------------------------ over a game that stands still */
extern u8 video_frames[];                               /* sys.c: the player's four pictures, together just room for two of ours */
extern u16 gfx_behind[];                                /* gfx.c: only used while a picture is drawn */
extern u32 gfx_list[];
#define GAME_BYTES (SCREEN_W * SCREEN_H * 2)
#define GROUND ((u16 *)((u8 *)gfx_list + PANEL_ROOM))

static int settings_save(u32 sector, u32 settings)
{
    static u8 text[512] ALIGNED(16);
    int done = 0;
    settings_text(text, settings);
    if (cart_init() < 0) return 0;
    for (int i = 0; i < 3 && !done; i++) {
        watch();
        done = !cart_card_init() && !cart_card_wr_dram(text, sector, 1);
        if (!done) { cart_card_stop(); wait_us(20000); }
    }
    cart_exit();
    return done;
}

int panel_start(panel_call *c)
{
    const u16 *game = c->picture ? c->picture : (const u16 *)(0x80000000u | video_irq.origin);
    u32 before = c->settings;
    int what;
    dcache_wbinv(game, GAME_BYTES);                     /* the RDP has drawn it */
    memcpy(gfx_behind, game, GAME_BYTES);
    for (int y = 0; y < H; y++) {                       /* the game's picture, dark, behind the menu */
        const u16 *from = gfx_behind + y * SCREEN_H / H * SCREEN_W;
        u16 *to = GROUND + y * W;
        for (int x = 0; x < W; x += 4, from += 3, to += 4)
            for (int i = 0; i < 4; i++) {
                u32 p = from[i * 3 >> 2];
                to[i] = (u16)((p >> 2 & 0x39CE) + 0x0885);
            }
    }
    dcache_wb(GROUND, W * H * 2);
    ui_show(GROUND);
    ui_screen();
    ui_pictures(GROUND, (u16 *)video_frames, (u16 *)(video_frames + W * H * 2), NULL);
    states_begin(c->game);
    what = settings_menu(c, 1);
    states_end();
    /* The game's picture as it was */
    ui_show(GROUND);
    ui_field();
    const u32 size = (SCREEN_W * (SCREEN_H + 1) * 2 + 63) & ~63;
    u8 *last = video_frames + 3 * size;
    for (int i = 0; i < 4; i++) {                       /* the video chip looks at the line below as well: black */
        memset(video_frames + i * size + GAME_BYTES, 0, size - GAME_BYTES);
        dcache_wb(video_frames + i * size + GAME_BYTES, size - GAME_BYTES);
    }
    memcpy(last, gfx_behind, GAME_BYTES);
    dcache_wb(last, GAME_BYTES);
    ui_show((u16 *)last);
    VI_REG(2) = SCREEN_W;
    video_height(SCREEN_H);
    video_view(c->settings & SET_SHARP ? VIEW_SHARP : VIEW_FIT);
    if (c->settings != before && c->settings_at) settings_save(c->settings_at, c->settings);
    static const u8 ask[64] = { 1, 4, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, [63] = 1 };
    u8 o[64];
    for (int i = 0; i < 120 && pif_exec(ask, o) && !(o[1] & 0xC0) && o[3] | o[4]; i++) ui_field();         /* until nothing is pressed */
    return what;
}
#endif
