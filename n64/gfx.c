/* GBA pictures drawn by the N64's graphics chip (RDP).
 *
 * The core keeps GBA memory as native 32-bit words. That makes a row of a 4-bit tile, read the way the RDP
 * reads textures, exactly mirrored - and the RDP can mirror. So tiles go from GBA video memory to texture
 * memory as they are, and the GBA's 16 palettes of 16 colours are the RDP's own CI4 palettes.
 *
 * While the GBA shows a frame, each line's video registers are recorded; runs of lines with the same
 * settings become one segment. gfx_flush() turns segments into a display list, back to front:
 *   windows      -> clip rectangles; the window that sprites make -> the Z buffer
 *   fades        -> a second palette with the fade already applied (exact)
 *   transparency -> the RDP's blender, with a palette scaled so that any pair of weights works, or its colour
 *                   combiner where the sum is more than white or sprites are in front of each other
 *   rotated or scaled sprites -> two textured triangles
 * Painting goes back to front. Colours of see-through things can be one step off. If only some of the layers behind them are
 * allowed to shine through, they all do.
 * Rotated layers: as long as the matrix stays the same from line to line, the RDP turns them, see draw_spun_layer(). Otherwise (roads that
 * go to the horizon) the CPU works out which colour each dot has, one byte each. From then on it is like the others: see draw_turned_layer().
 * Lines with something else on them (bitmaps, sprites with mosaic) are drawn by gpSP's software renderer into the same picture.
 *
 * On a console the RSP and the RDP need half of a frame's time and more for a picture. So the CPU does not wait for them:
 *  - after the last line everything goes off in one go, and the game continues. player.c shows the picture when it is ready;
 *  - only the next picture's first commands wait for the last one to be finished, usually a whole frame later;
 *  - the RSP first takes a copy of what has changed in video memory (vram_copy). The game's next write to video memory only
 *    waits for that, see gfx_release();
 *  - whatever else they read (palettes, tables of scroll registers) is not used again too early.
 */
#include "../core/common.h"
#include "sys.h"
#include "gfx.h"

int gfx_enabled = 1, gfx_rsp = 1;
u16 *gfx_check;
u32 gfx_soft_lines, gfx_rdp_lines, gfx_list_bytes, gfx_why;

/* ------------------------------------------------------------------ recorded lines */
#define VREG_WORDS 22                                   /* 0x04000000-0x04000057 */
typedef struct { s32 x, y; s16 pa, pb, pc, pd; u32 y0; } spin;          /* a rotated layer: where its line y0 begins, and its matrix */
typedef struct {
    u32 regs[VREG_WORDS];
    spin spins[2];                                      /* layers 2 and 3, if the RDP turns them: */
    u8 spun;                                            /* bit 0, 1 */
    u8 y0, y1;                                          /* lines, y1 not included */
    u8 pal;                                             /* which palette snapshot */
    u8 moving;                                          /* bit n: layer n scrolls from line to line, see line_scroll */
    u8 edges;                                           /* the ends of the windows change from line to line, see line_edges */
    u8 fades;                                           /* and how much brighter or darker they are, see line_fade */
} segment;
#define MAX_SEGMENTS 162
static segment segs[MAX_SEGMENTS];
static u32 scroll_tables[2][4][162] ALIGNED(16);        /* the scroll registers of the lines of such layers. The RSP may still */
static u32 (*line_scroll)[162] = scroll_tables[0];      /* read those of the last picture */
static u32 line_edges[162];                             /* WIN0H and WIN1H of such lines */
static u32 line_fade[162];                              /* BLDY */
#define EDGES (REG_WIN0H / 2)                           /* where they are in regs */
#define FADE (REG_BLDY / 2)
static int seg_count;                                   /* recorded, not drawn yet */
#define TILE_RANGES 6                                   /* segments, for gfx_unseen() */
static struct { u8 y0, y1; u16 lo, hi; } tile_ranges[TILE_RANGES][4];       /* the first and the last tile in these lines of a layer. What they show cannot change as long as they wait */
#define TURNED_PAGES 5
static u8 (*turned)[2][160][240];                       /* rotated layers: which colour each dot has, of this picture and the last one, layers 2 and 3 */
static u32 turned_now, turned_asked;                    /* 0, 1; asked: 1 somebody wants it, 2 it was tried */
typedef struct { s32 x, y; s16 pa, pc; u16 cnt, line; } turned_job;     /* one line for the RSP: n64/ground.S. line: which of the 320 in turned[] */
static turned_job *turned_sent[2], *turned_end[2];      /* they are behind turned[]. Up to here the RSP has got them, up to here there are some. Layers 2 and 3 */
static int cur_soft;                                    /* the settings of the last line need the software renderer */
static u32 cur_regs[VREG_WORDS] ALIGNED(16);
static int cur_valid;
static u16 *fb;                                         /* the picture the RDP draws */
static u16 *lines_fb;                                   /* the one that the lines being recorded belong to: often the next one */
static int new_picture;                                 /* nothing of it has been sent yet */
static u8 vram_copy[0x18000] ALIGNED(64);               /* video memory as it was when the picture was sent */
static u8 strips[128 * 1024] ALIGNED(64);               /* rows of tiles, put together by the RSP: see rsp.S */

#define R16(s, r) (((const u16 *)(s)->regs)[(r) ^ 1])

/* ------------------------------------------------------------------ palettes: snapshots the RDP can load */
enum { PAL_BG, PAL_OBJ, PAL_FX = 2, PAL_MIX = 4, PAL_BIG = 8, PAL_KINDS = 16 };     /* add: faded; scaled for blending;
                                                           256-colour (only entry 0 clear) */
#define PAL_SNAPSHOTS 12
typedef struct {
    u16 raw[512];                                       /* converted colours, as they are after `pos` of the changes below */
    u32 serial[2];                                      /* of the colours for backgrounds, and for sprites: another one whenever they have changed */
    u32 base[2], differ;                                /* an earlier serial, and since then only these palettes of 16 have changed (bit 16: the first one for sprites) */
    u16 first, last, pos;                               /* which ones of hues[] belong to it */
    u8 at[PAL_KINDS];                                   /* where in tluts[] it was last */
    u8 fx_mode, fx_y;                                   /* the fade for the FX kinds */
    u8 mix_a, mix_b;                                    /* the weights for the MIX kinds */
    u8 top[32];                                         /* the brightest part of any colour in a palette, 255 = not looked at */
} ALIGNED(16) snapshot;
static snapshot snaps[PAL_SNAPSHOTS] ALIGNED(16);
static int snap_now;                                    /* the ring position. The ones from the first recorded segment's on are needed */
/* A few colours that change from one line to the next do not make a new snapshot: a sky from light to dark, drawn with one colour. From this line on
 * colour `at` is another one. */
typedef struct { u16 line, at, colour, was; u32 owner, drawn; u16 param, bank; u16 *cell; } hue;    /* from owner on: see tlut_follow() */
#define MAX_HUES 320
static hue hues[MAX_HUES];
static int hue_count;
/* What the RDP loads: 256 colours each, in a ring. Nothing is overwritten as long as the RDP may still need it */
#define TLUTS 192
static u16 tluts[TLUTS][256] ALIGNED(16);
static struct {
    u32 owner, drawn;                                   /* serial << 4 | kind; gfx_drawn_no when it was last used */
    u16 param, pos;                                     /* the fade or weights; hues */
    u32 base, no;                                       /* base << 4 | kind, 0: has changes that count from there; a number of its own */
    u32 under_no; u16 under, differ;                    /* only these 16s of it are there. The others are in that one, as long as it has that number */
} tlut_of[TLUTS];
static u8 tlut_hash[256], tlut_whole[256];
static u32 tlut_made;
static int tlut_next, cells_in = -1, cells_used;        /* cells_in: this one is for pieces of 16 colours */
static u32 gfx_drawn_no = 1, snap_serial;               /* how many times the RDP has finished everything there was */
static struct { u32 owner; u16 param, pos; } rdp_has;   /* the colours in texture memory, owner 0: unknown */

/* ------------------------------------------------------------------ sprites, in drawing order */
typedef struct { s16 x, y; u8 w, h; u16 tile; u8 pal, flags, bw, bh, matrix; } sprite;      /* w, h: size, bw, bh: room on
                                                           the screen, in tiles */
#define SPR_HFLIP 1
#define SPR_VFLIP 2
#define SPR_BIG   4                                     /* 256 colours */
#define SPR_BLEND 8
#define SPR_TURN  16                                    /* rotated or scaled, by matrix 0-31 */
static s16 matrices[32][4];
static sprite sprites[4][128];
static u8 sprite_count[4];
static u8 obj_soft[160], obj_lines[4][160];             /* per line: needs software; anything there */
static u8 obj_any_soft;
static int obj_1d;
static u32 sprites_key = ~0u;
static sprite win_sprites[128];                         /* these do not show, their shape is a window */
static int win_count, win_x0, win_x1;                   /* how many, and from where to where they reach */
static int win_drawn;                                   /* their shape is in the Z buffer */
static int software_sorted;                             /* gpSP's own sprite lists are up to date */

static const u8 obj_dim[3][4][2] = {
    { { 1, 1 }, { 2, 2 }, { 4, 4 }, { 8, 8 } },
    { { 2, 1 }, { 4, 1 }, { 4, 2 }, { 8, 4 } },
    { { 1, 2 }, { 1, 4 }, { 2, 4 }, { 4, 8 } },
};

/* ------------------------------------------------------------------ display list
 * Normally a list of jobs for the RSP (see rsp.S), which writes the RDP's commands behind it. Plain RDP commands
 * are jobs too. Without the RSP the CPU does everything and the list holds RDP commands only.
 * All lines are moved down by OY, so that nothing ever starts above the picture. */
#ifndef JOB_BYTES                                       /* tests make them small, so that they are full all the time */
#define JOB_BYTES  (64 * 1024)
#define LIST_BYTES (256 * 1024)
#endif
#define OY 64
u32 gfx_list[LIST_BYTES / 4] ALIGNED(64);               /* and for the settings, while the game stands still: menu/panel.c */
#define list gfx_list
static u32 list_bytes = LIST_BYTES;                     /* the part of it that the CPU writes */
static u32 *lp;                                         /* write position */
static u32 *list_sent;                                  /* up to here the RDP knows about */
static u32 *list_synced;                                /* up to here it has finished */
static int rdp_started, use_rsp;
static u32 *open_job;                                   /* the header of the commands being written */

static inline void line_ready(u32 *p)                   /* a new cache line: no need to read it from memory first */
{
    __asm__ volatile(".set push\n.set mips3\ncache 0x0D, 0(%0)\n.set pop" :: "r"(p));
}
#define EMIT2(a, b) do { if (!((u32)lp & 15)) line_ready(lp); lp[0] = (a); lp[1] = (b); lp += 2; } while (0)

#define C_TRIANGLE      0xCA000000u                     /* textured. The top bit tells the RSP that more words follow */
#define C_TEXRECT       0xE4000000u
#define C_SYNC_LOAD     0x26000000u
#define C_SYNC_PIPE     0x27000000u
#define C_SYNC_TILE     0x28000000u
#define C_SYNC_FULL     0x29000000u
#define C_SCISSOR       0x2D000000u
#define C_OTHER_MODES   0x2F000000u
#define C_LOAD_TLUT     0x30000000u
#define C_TILE_SIZE     0x32000000u
#define C_LOAD_TILE     0x34000000u
#define C_SET_TILE      0x35000000u
#define C_FILL_RECT     0x36000000u
#define C_FILL_COLOR    0x37000000u
#define C_BLEND_COLOR   0x39000000u
#define C_PRIM_DEPTH    0x2E000000u
#define C_PRIM_COLOR    0x3A000000u
#define C_ENV_COLOR     0x3B000000u
#define C_COMBINE       0x3C000000u
#define C_TEX_IMAGE     0x3D000000u
#define C_Z_IMAGE       0x3E000000u
#define C_COLOR_IMAGE   0x3F000000u

#define FMT_RGBA 0u
#define FMT_CI   2u

/* what the RDP is set to while a list is being built */
enum { MODE_NONE, MODE_FILL, MODE_TEX, MODE_BLEND, MODE_RECT, MODE_SHAPE, MODE_VEIL, MODE_IMAGE, MODE_IMAGE_BLEND };     /* IMAGE: no palette */
static int rdp_mode, rdp_alpha, rdp_zone;

/* The window that sprites make (OBJ window): its shape is drawn into the Z buffer, as 0 on a ground of "infinitely far
 * away". What belongs only inside is drawn at depth 0 like a decal, which needs something at the same depth. What
 * belongs only outside is drawn at depth 0 like glass, which needs to be in front of what is there. */
enum { ZONE_ALL, ZONE_OUTSIDE, ZONE_INSIDE };
static int zone;                                        /* of what is drawn next */
static const u16 zone_bits[3] = { 0, 2 << 10 | 1 << 4 | 1 << 2, 3 << 10 | 1 << 4 | 1 << 2 };
static u32 rdp_scissor[2];

void gfx_kick(void);
static void commands_open(void)
{
    if (!use_rsp) return;
    open_job = lp;
    EMIT2(0, 0);
}
static void commands_close(void)
{
    if (!use_rsp) return;
    u32 n = (lp - open_job) / 2 - 1;
    if (n) open_job[0] = 3u << 24 | n;
    else lp = open_job;
}
static void job_begin(void) { commands_close(); }       /* 32 bytes follow */
static void job_end(void)   { commands_open(); }
static void job_forget(void) { if (use_rsp) { commands_close(); EMIT2(4u << 24, 0); commands_open(); } }

#define LIST_SPARE 1024                                 /* for modes, palettes and the end, which do not ask for room. The RDP's list begins right
                                                           behind the jobs: what goes too far is overwritten, and if that is the full sync, the RDP
                                                           never says that it has finished (Crystal Advance Redux's title, 26 Dec 2026, 48 bytes too many) */
static void list_room(u32 bytes)
{
    if ((u32)(lp - list) * 4 + bytes + LIST_SPARE <= list_bytes) return;
    /* a very busy frame: let the RDP finish what is there, then start over */
    gfx_kick();
    gfx_wait();
    lp = list_sent = list_synced = list;
    rdp_started = 0;
    commands_open();
}

static void set_mode(int mode, int alpha)
{
    int blends = mode == MODE_BLEND || mode == MODE_IMAGE_BLEND;           /* not MODE_VEIL: its colour is different each time */
    if (mode == MODE_FILL) zone = ZONE_ALL;             /* the RDP cannot compare while it fills */
    if (mode == rdp_mode && zone == rdp_zone && (!blends || alpha == rdp_alpha)) return;
    EMIT2(C_SYNC_PIPE, 0);
    if (mode != rdp_mode || zone != rdp_zone) {
        /* high word: cycle type, palette on, point sampling, no dither. low word: blender, alpha compare */
        const u32 one_cycle = C_OTHER_MODES | 0xCF0, tlut = mode >= MODE_IMAGE ? 0 : 1u << 15;
        switch (mode) {
        case MODE_FILL:
            EMIT2(C_OTHER_MODES | 3u << 20, 0);
            break;
        case MODE_TEX: case MODE_IMAGE:
            EMIT2(one_cycle | tlut, 0x00000201 | zone_bits[zone]);      /* what is drawn gets a 1 as its alpha, everywhere */
            EMIT2(C_COMBINE | (8u << 20 | 31u << 15 | 7u << 12 | 7u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 1u << 15 | 7u << 12 | 1u << 9 | 1u << 6 | 7u << 3 | 1u);
            break;
        case MODE_BLEND: case MODE_IMAGE_BLEND:         /* colour * alpha + picture * (1 - alpha) */
            EMIT2(one_cycle | tlut, 0x00504041 | zone_bits[zone]);
            EMIT2(C_COMBINE | (8u << 20 | 31u << 15 | 1u << 12 | 3u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 1u << 21 | 3u << 18 | 1u << 15 | 7u << 12 | 7u << 9 | 1u << 6 | 7u << 3 | 7u);
            break;
        case MODE_RECT:                                 /* plain rectangle in the primitive colour */
            EMIT2(one_cycle, zone_bits[zone]);
            EMIT2(C_COMBINE | (8u << 20 | 31u << 15 | 7u << 12 | 7u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 3u << 15 | 7u << 12 | 6u << 9 | 3u << 6 | 7u << 3 | 6u);
            break;
        case MODE_VEIL:                                 /* the same, as much of it as its alpha says */
            EMIT2(one_cycle, 0x00504041 | zone_bits[zone]);
            EMIT2(C_COMBINE | (8u << 20 | 31u << 15 | 7u << 12 | 7u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 3u << 15 | 7u << 12 | 3u << 9 | 3u << 6 | 7u << 3 | 3u);
            break;
        case MODE_SHAPE:                                /* the primitive colour in the shape of a sprite */
            EMIT2(one_cycle | tlut, 0x00000201);
            EMIT2(C_COMBINE | (8u << 20 | 31u << 15 | 7u << 12 | 7u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 3u << 15 | 7u << 12 | 1u << 9 | 3u << 6 | 7u << 3 | 1u);
            break;
        }
        rdp_mode = mode;
        rdp_zone = zone;
    }
    if (blends) {
        EMIT2(C_PRIM_COLOR, alpha);
        rdp_alpha = alpha;
    }
}

static void set_scissor(int x0, int y0, int x1, int y1)
{
    u32 a = C_SCISSOR | x0 << 14 | (y0 + OY) << 2, b = x1 << 14 | (y1 + OY) << 2;
    if (a == rdp_scissor[0] && b == rdp_scissor[1]) return;
    rdp_scissor[0] = a;
    rdp_scissor[1] = b;
    EMIT2(a, b);
}

/* ------------------------------------------------------------------ texture memory
 * Lower half: 32 slots of 64 bytes, one 8x8 tile each. Upper half: the palette.
 * Descriptors 0-3 draw (each with its own palette number), 4-7 load. */
#define SLOTS 32
static u16 slot_tile[SLOTS];                            /* video memory address / 32 + 1, 0 = empty */
static u8 slot_blank[SLOTS];
static u8 slot_of[3072 + 1];                            /* video memory address / 32 -> slot, check with slot_tile */
static int slot_next, load_desc;
static u32 image_base;
static int draw_pal[4], draw_next;
static u32 loads_big;                                   /* the slots hold 256-colour tiles */

static void tmem_forget(void)
{
    image_base = ~0u;
    if (use_rsp) return;
    memset(slot_tile, 0, sizeof slot_tile);
    slot_next = 0;
}
static void draw_forget(void) { for (int i = 0; i < 4; i++) draw_pal[i] = -1; draw_next = 0; }

/* The descriptor that draws tiles in this palette (0-15), or in 256 colours (16). */
static inline u32 draw_desc(int pal)
{
    for (int i = 0; i < 4; i++) if (draw_pal[i] == pal) return i;
    int d = draw_next;
    draw_next = (d + 1) & 3;
    if (draw_pal[d] >= 0) EMIT2(C_SYNC_TILE, 0);
    draw_pal[d] = pal;
    /* 8 texels wide, mirrored, 256 lines. 256-colour tiles start one line early: see tile_load() */
    if (pal < 16) EMIT2(C_SET_TILE | FMT_CI << 21 | 0u << 19 | 1u << 9 | 0, d << 24 | pal << 20 | 8u << 14 | 1u << 8 | 3u << 4);
    else EMIT2(C_SET_TILE | FMT_CI << 21 | 1u << 19 | 1u << 9 | 0, d << 24 | 8u << 14 | 1u << 8 | 3u << 4);
    return d;
}

static u32 synced_for_load;

/* Bring a tile into texture memory; returns its slot. used: slots that must stay. */
static inline int tile_load(u32 t, u32 *used)
{
    int s = slot_of[t];
    if (slot_tile[s] == t + 1) { *used |= 1u << s; return s; }
    s = slot_next;
    while (*used >> s & 1 || s >= SLOTS - (int)loads_big) s = (s + 1) & (SLOTS - 1);    /* the last one would touch the palette */
    slot_next = (s + 1) & (SLOTS - 1);
    slot_tile[s] = t + 1;
    slot_of[t] = s;
    *used |= 1u << s;

    const u32 *p = (const u32 *)(vram + t * 32);
    u32 any = p[0] | p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7];
    if (loads_big) any |= p[8] | p[9] | p[10] | p[11] | p[12] | p[13] | p[14] | p[15];
    slot_blank[s] = !any;
    if (!any) return s;

    if (!synced_for_load) { EMIT2(C_SYNC_LOAD, 0); synced_for_load = 1; load_desc = 4; EMIT2(C_SYNC_TILE, 0); }
    else if (load_desc == 8) { EMIT2(C_SYNC_TILE, 0); load_desc = 4; }
    u32 base = (PHYS(vram) + t * 32) & ~0xFFFu, row = ((PHYS(vram) + t * 32) & 0xFFF) >> (loads_big ? 3 : 2);
    if (base != image_base) {
        image_base = base;
        EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | (loads_big ? 3 : 1), base);
    }
    /* A 16-colour row is 4 bytes and a 256-colour row 8, both loaded as 16-bit texels into one 8-byte line per
     * row. The RDP swaps the two halves of odd lines when loading and swaps them back when drawing. For
     * 256-colour tiles the drawing side is moved by one line, which leaves the halves of every line swapped:
     * that turns the word order into a fully mirrored row, like the 16-colour case. */
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | 1u << 9 | (s * 8 + loads_big), load_desc << 24);
    EMIT2(C_LOAD_TILE | 0 << 12 | row << 2, load_desc << 24 | (loads_big ? 3u : 1u) << 14 | (row + 7) << 2);
    load_desc++;
    return s;
}

/* A place in tluts[] that the RDP does not need any more */
static int tlut_take(void)
{
    for (int n = 0; n < TLUTS; n++) {
        if (++tlut_next == TLUTS) tlut_next = 0;
        if (tlut_of[tlut_next].drawn != gfx_drawn_no) return tlut_next;
    }
    u32 was = gfx_drawn_no;
    gfx_kick();
    gfx_wait();
    if (gfx_drawn_no == was) gfx_drawn_no++;
    return tlut_next;
}
/* n colours as this kind has them. Red, green and blue each go through the same table */
static void tlut_colours(const snapshot *p, int kind, u16 *d, const u16 *src, int n)
{
    static u16 table[3][32];
    static u32 made;
    u32 is = kind & PAL_MIX ? 1u << 16 | p->mix_a << 5 | p->mix_b : kind & PAL_FX ? 2u << 16 | p->fx_mode << 5 | p->fx_y : 0;
    if (!is) { memcpy(d, src, n * 2); return; }
    if (is != made) {
        u32 a = p->mix_a, rest = 16 - MIN(p->mix_b, 15), y = p->fx_y, add = p->fx_mode == 2 ? (31 * y) >> 4 : 0;
        for (u32 i = 0; i < 32; i++) {
            /* the blender does colour * (1 - b) + picture * b; so the colour has to be scaled by a / (1 - b). Or the same arithmetic as gpSP's merge_brightness */
            u32 v = is >> 16 == 1 ? MIN(31, (i * a * 2 + rest) / (rest * 2)) : ((i * (16 - y)) >> 4) + add;
            table[0][i] = v << 11;
            table[1][i] = v << 6;
            table[2][i] = v << 1 | 1;
        }
        made = is;
    }
    for (const u16 *end = src + n; src < end; src++, d++) {
        u32 c = *src;
        *d = *(const u16 *)((const u8 *)table[0] + (c >> 10 & 62)) | *(const u16 *)((const u8 *)table[1] + (c >> 5 & 62)) | *(const u16 *)((const u8 *)table[2] + (c & 62));
    }
}
static void tlut_load(const u16 *from, u32 at, u32 n)   /* to the upper half of the texture memory */
{
    EMIT2(C_SYNC_LOAD, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | (0x100 + at), 4u << 24);
    EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19, PHYS(from));
    EMIT2(C_LOAD_TLUT, 4u << 24 | (n - 1) << 14);
    image_base = ~0u;
}
/* The RDP has the right colours, except for the last few changes: only the pieces of 16 that are concerned */
static void tlut_follow(snapshot *p, int kind)
{
    u32 banks = 0, half = kind & PAL_OBJ ? 256 : 0;
    for (int i = rdp_has.pos; i < p->pos; i++) if (hues[i].at && (hues[i].at & 256) == half) banks |= 1u << (hues[i].at >> 4 & 15);
    rdp_has.pos = p->pos;
    for (int bank = 0; banks; bank++, banks >>= 1) {
        if (!(banks & 1)) continue;
        hue *h = &hues[p->pos - 1];                     /* the next layer may want the same */
        if (h->owner != rdp_has.owner || h->param != rdp_has.param || h->bank != bank || h->drawn != gfx_drawn_no) {
            if (cells_in < 0 || tlut_of[cells_in].drawn != gfx_drawn_no || cells_used == 16) {
                cells_in = tlut_take();
                cells_used = 0;
                tlut_of[cells_in].owner = tlut_of[cells_in].base = 0;
                tlut_of[cells_in].no = ++tlut_made;
                tlut_of[cells_in].drawn = gfx_drawn_no;
            }
            h->cell = tluts[cells_in] + cells_used++ * 16;
            h->owner = rdp_has.owner; h->param = rdp_has.param; h->bank = bank; h->drawn = gfx_drawn_no;
            tlut_colours(p, kind, h->cell, p->raw + half + bank * 16, 16);
            if (!(kind & PAL_BIG) || !bank) h->cell[0] &= ~1;
            dcache_wb(h->cell, 32);
        }
        tlut_load(h->cell, bank * 16, 16);
    }
}
static void use_tlut(int snap, int kind)
{
    snapshot *p = &snaps[snap];
    u32 owner = p->serial[kind & PAL_OBJ ? 1 : 0] << 4 | kind, param = kind & PAL_MIX ? p->mix_a << 5 | p->mix_b : kind & PAL_FX ? p->fx_mode << 5 | p->fx_y : 0;
    if (rdp_has.owner == owner && rdp_has.param == param && rdp_has.pos <= p->pos && p->pos - rdp_has.pos < 24) {
        if (rdp_has.pos != p->pos) tlut_follow(p, kind);
        return;
    }
    int at = p->at[kind], key = (param << 4 ^ param >> 4 ^ kind) & 255;
#define FITS(n) (tlut_of[n].owner == owner && tlut_of[n].param == param && tlut_of[n].pos <= p->pos && p->pos - tlut_of[n].pos < 24 \
                 && (!tlut_of[n].differ || tlut_of[tlut_of[n].under].no == tlut_of[n].under_no))
    if (!FITS(at)) at = tlut_hash[key];
    if (!FITS(at)) {
        int half = kind & PAL_OBJ ? 1 : 0, whole = tlut_whole[key];
        u32 base = p->first == p->last && p->base[half] ? p->base[half] << 4 | kind : 0, differ = p->differ >> half * 16 & 0xFFFF;
        const u16 *raw = p->raw + half * 256;
        if (!base || !differ || tlut_of[whole].base != base || tlut_of[whole].param != param) whole = -1;
        else tlut_of[whole].drawn = gfx_drawn_no;
        at = tlut_take();
        tlut_hash[key] = at;
        u16 *d = tluts[at];
        if (whole >= 0 && whole != at) {                /* from an earlier picture: only what has changed since then */
            tlut_of[at].under = whole;
            tlut_of[at].under_no = tlut_of[whole].no;
            tlut_of[at].base = 0;
        } else {
            tlut_whole[key] = at;
            tlut_of[at].base = base;
            differ = 0;
        }
        tlut_of[at].differ = differ;
        if (!differ) tlut_colours(p, kind, d, raw, 256);
        for (int i = 0; i < 16; i++) {
            if (differ && !(differ >> i & 1)) continue;
            if (differ) tlut_colours(p, kind, d + i * 16, raw + i * 16, 16);
            if (!(kind & PAL_BIG) || !i) d[i * 16] &= ~1;
            dcache_wb(d + i * 16, 32);
        }
        tlut_of[at].no = ++tlut_made;
        tlut_of[at].owner = owner;
        tlut_of[at].param = param;
        tlut_of[at].pos = p->pos;
    }
    p->at[kind] = at;
    tlut_of[at].drawn = gfx_drawn_no;
    u32 differ = tlut_of[at].differ;
    if (differ) {
        int whole = tlut_of[at].under;
        tlut_of[whole].drawn = gfx_drawn_no;
        tlut_load(tluts[whole], 0, 256);
        for (int i = 0, n; i < 16; i += n) {
            for (n = 1; (differ >> i & 1) && i + n < 16 && (differ >> (i + n) & 1); ) n++;
            if (differ >> i & 1) tlut_load(tluts[at] + i * 16, i * 16, n * 16);
        }
    } else tlut_load(tluts[at], 0, 256);
    rdp_has.owner = owner;
    rdp_has.param = param;
    rdp_has.pos = tlut_of[at].pos;
    if (rdp_has.pos != p->pos) tlut_follow(p, kind);
}

/* The colours as they are after this many changes, or before some of them again */
static void hues_to(snapshot *p, int pos)
{
    while (p->pos < pos) { hue *h = &hues[p->pos++]; h->was = p->raw[h->at]; p->raw[h->at] = h->colour; p->top[h->at >> 4] = 255; }
    while (p->pos > pos) { hue *h = &hues[--p->pos]; p->raw[h->at] = h->was; p->top[h->at >> 4] = 255; }
}
/* All of the recorded lines are drawn, or nobody wants them */
static void hues_end(void)
{
    if (!hue_count) return;
    for (int i = 0; i < PAL_SNAPSHOTS; i++) {
        snapshot *p = &snaps[i];
        if (p->last) { hues_to(p, p->last); p->base[0] = p->serial[0] = ++snap_serial; p->base[1] = p->serial[1] = ++snap_serial; p->differ = 0; }     /* tlut_of[].pos counts from 0 again */
        p->first = p->last = p->pos = 0;
    }
    hue_count = 0;
}

/* ------------------------------------------------------------------ drawing */
typedef struct { s16 x0, x1, y0, y1; } rect;

/* Part of a tile: screen lines y to bottom, starting with the tile's line `line`. */
static inline void tile_rect(int x, int y, int bottom, u32 d, u32 t, u32 line, u32 hflip, u32 vflip)
{
    u32 dt = vflip ? 0xFC00 : 0x0400, left = x < 0 ? -x : 0;
    if (left >= 8) return;
    t += vflip ? 7 - line : line;
    EMIT2(C_TEXRECT | (x + 8) << 14 | bottom << 2, d << 24 | (x + left) << 14 | y << 2);
    EMIT2((hflip ? left : 8 + left) << 21 | t << 5, 1u << 26 | dt);
}

/* One text layer inside a rectangle. hofs, vofs: its scroll registers. lines: instead, a pair for each line of the
 * screen */
static void draw_text_layer(int bg, u32 cnt, u32 hofs, u32 vofs, const rect *r);
static void draw_moving_layer(int bg, u32 cnt, const u32 *lines, const rect *r)
{
    rect part = *r;
    if (use_rsp) {
        set_scissor(r->x0, r->y0, r->x1, r->y1);
        list_room(64);
        dcache_wb(lines + r->y0, (r->y1 - r->y0) * 4);
        job_begin();
        EMIT2(1u << 24 | bg << 16 | 8 | (cnt >> 14) << 1 | (cnt >> 7 & 1), PHYS(vram_copy) + (cnt >> 8 & 31) * 2048);
        EMIT2(0, (cnt >> 2 & 3) * 512);
        EMIT2((u32)r->x0 << 16 | r->x1, (r->y0 + OY) << 16 | (r->y1 + OY));
        EMIT2(PHYS(lines + r->y0), 0);
        job_end();
        return;
    }
    for (int y = r->y0; y < r->y1; y = part.y1) {
        part.y0 = y;
        for (part.y1 = y + 1; part.y1 < r->y1 && lines[part.y1] == lines[y]; part.y1++) {}
        draw_text_layer(bg, cnt, lines[y] & 0xFFFF, lines[y] >> 16, &part);
    }
}

static void draw_text_layer(int bg, u32 cnt, u32 hofs, u32 vofs, const rect *r)
{
    static const u16 map_cols[4] = { 256, 512, 256, 512 }, map_rows[4] = { 256, 256, 512, 512 };
    u32 size = cnt >> 14, big = cnt >> 7 & 1;
    u32 map = (cnt >> 8 & 31) * 2048, chars = (cnt >> 2 & 3) * 512;     /* chars in units of 32 bytes */

    set_scissor(r->x0, r->y0, r->x1, r->y1);
    hofs = (hofs + r->x0) & (map_cols[size] - 1);
    vofs = (vofs - OY) & 511;                           /* for line 0 of the moved picture */
    if (use_rsp) {
        list_room(64);
        job_begin();
        EMIT2(1u << 24 | bg << 16 | size << 1 | big, PHYS(vram_copy) + map);
        EMIT2(hofs << 16 | vofs, chars);
        EMIT2(r->x0 << 16 | r->x1, (r->y0 + OY) << 16 | (r->y1 + OY));
        EMIT2(0, 0);
        job_end();
        return;
    }
    int first_x = r->x0 - (int)(hofs & 7), cols = (r->x1 - first_x + 7) >> 3, y1 = r->y1 + OY;
    if (loads_big != big) { loads_big = big; tmem_forget(); }
    for (int y = r->y0 + OY, bottom; y < y1; y = bottom) {
        u32 my = (vofs + y) & (map_rows[size] - 1), line = my & 7;
        const u8 *row = vram + map + ((my >> 3) & 31) * 64;
        if (my & 256) row += size == 3 ? 4096 : 2048;
        u32 used = 0;
        u8 slot[32];
        u16 cell[32];
        bottom = MIN(y + 8 - (int)line, y1);
        synced_for_load = 0;
        list_room(32 * (24 + 16 + 16) + 256);
        for (int c = 0; c < cols; c++) {
            u32 mx = (hofs >> 3) + c, off = (mx & 31) * 2;
            if (mx & 32 && size & 1) off += 2048;
            u32 e = *(const u16 *)((u32)(row + off) ^ 2), t = chars + ((e & 0x3FF) << big);
            cell[c] = e;
            if (t >= 2048 + 1024) { slot[c] = 255; continue; }
            int s = tile_load(t, &used);
            slot[c] = slot_blank[s] ? 255 : s;
        }
        for (int c = 0; c < cols; c++) {
            int s = slot[c], x = first_x + c * 8;
            if (s == 255) continue;
            u32 e = cell[c], d = draw_desc(big ? 16 : e >> 12);
            tile_rect(x, y, bottom, d, s * 8 + big, line, e & 0x400, e & 0x800);
        }
    }
}

static void draw_sprite(const sprite *o, const rect *r)
{
    int big = (o->flags & SPR_BIG) != 0, hflip = o->flags & SPR_HFLIP, vflip = o->flags & SPR_VFLIP;
    int pitch = obj_1d ? o->w << big : 32, left = o->x, top = o->y + OY;
    set_scissor(r->x0, r->y0, r->x1, r->y1);
    if (use_rsp) {
        list_room(64);
        job_begin();
        EMIT2(2u << 24 | big, (u32)left << 16 | (top & 0xFFFF));
        EMIT2((u32)o->w << 16 | o->h, (o->tile & 1023u) << 16 | pitch);
        EMIT2(o->pal << 12 | (hflip ? 0x400 : 0) | (vflip ? 0x800 : 0), (r->y0 + OY) << 16 | (r->y1 + OY));
        EMIT2(0, 0);
        job_end();
        return;
    }
    if ((int)loads_big != big) { loads_big = big; tmem_forget(); }
    for (int ty = 0; ty < o->h; ty++) {
        int y = MAX(top + ty * 8, r->y0 + OY), bottom = MIN(top + ty * 8 + 8, r->y1 + OY), line = y - (top + ty * 8);
        if (y >= bottom) continue;
        int src = vflip ? o->h - 1 - ty : ty;
        u32 used = 0;
        u8 slot[8];
        synced_for_load = 0;
        list_room(8 * (24 + 16 + 16) + 256);
        for (int tx = 0; tx < o->w; tx++) {
            int sc = hflip ? o->w - 1 - tx : tx;
            int s = tile_load(2048 + ((o->tile + src * pitch + (sc << big)) & 1023), &used);
            slot[tx] = slot_blank[s] ? 255 : s;
        }
        for (int tx = 0; tx < o->w; tx++)
            if (slot[tx] != 255) tile_rect(left + tx * 8, y, bottom, draw_desc(big ? 16 : o->pal), slot[tx] * 8 + big, line, hflip, vflip);
    }
}

/* Rotated and scaled sprites. The tiles are first put together as one picture, mirrored left to right (that is how
 * their rows read), then drawn as two triangles that cover just the part of the screen where the picture is. */
#define PICTURE_BYTES (48 * 1024)
static u32 pictures[PICTURE_BYTES / 4] ALIGNED(64);
static u32 pictures_used;                               /* always a multiple of 64: the RDP cannot draw to other addresses */

/* pixels a line, 16.16. Nearly flat edges are not long enough to need more than 4096 */
static s32 slope(s32 x, s32 y)
{
    if (y <= 0) return 0;
    x = (x << 16) / y;
    return MAX(-(1 << 28), MIN(1 << 28, x));
}
static __attribute__((noinline)) void triangle(int x0, int y0, int x1, int y1, int x2, int y2, s32 s0, s32 t0, s32 dsdx, s32 dtdx, s32 dsdy, s32 dtdy)
{
    /* corners in 1/256 pixels, less than 128 pixels from each other; s, t at the first corner given, in texels << 21 (the RDP's
     * s10.5 with 16 more bits) */
    s32 ox = x0, oy = y0;
#define SWAP(a, b) do { int t_ = x##a; x##a = x##b; x##b = t_; t_ = y##a; y##a = y##b; y##b = t_; } while (0)
    if (y1 < y0) SWAP(0, 1);
    if (y2 < y1) SWAP(1, 2);
    if (y1 < y0) SWAP(0, 1);
#undef SWAP
    int yh = (y0 + 63) >> 6, ym = (y1 + 63) >> 6, yl = (y2 + 63) >> 6;  /* quarter lines, as the RDP counts */
    if (yh == yl) return;                               /* between two of them */
    s32 h = x2 - x0, slope_h = slope(h, y2 - y0), slope_m = slope(x1 - x0, y1 - y0), slope_l = slope(x2 - x1, y2 - y1);
    int left_major = (s64)(x1 - x0) * (y2 - y0) > (s64)h * (y1 - y0);   /* the middle corner is to the right */
    /* the RDP starts the first two edges at the top of the line that yh is in, the third one at ym */
    s32 top = (yh & ~3) * 64;
    s32 xh = (x0 << 8) + (s32)(((s64)slope_h * (top - y0)) >> 8), xm = (x0 << 8) + (s32)(((s64)slope_m * (top - y0)) >> 8);
    s32 xl = (x1 << 8) + (s32)(((s64)slope_l * (ym * 64 - y1)) >> 8);
    /* texture position where edge h crosses that line */
    s64 along = (s64)xh - ((s64)ox << 8);                               /* 16.16 pixels */
    s32 s = s0 + (s32)((along * dsdx) >> 16) + (s32)(((s64)(top - oy) * dsdy) >> 8);
    s32 t = t0 + (s32)((along * dtdx) >> 16) + (s32)(((s64)(top - oy) * dtdy) >> 8);
    s32 dsde = dsdy + (s32)(((s64)slope_h * dsdx) >> 16), dtde = dtdy + (s32)(((s64)slope_h * dtdx) >> 16);
    /* At the start of a line the RDP only looks at 1/256 of a dot of where the edge is: half of what gets lost, on average */
    if ((xh | slope_h) & 255) { s -= dsdx >> 9; t -= dtdx >> 9; }

    EMIT2(C_TRIANGLE | left_major << 23 | (yl & 0x3FFF), (ym & 0x3FFF) << 16 | (yh & 0x3FFF));
    EMIT2(xl, slope_l);
    EMIT2(xh, slope_h);
    EMIT2(xm, slope_m);
#define HI(a, b) (((u32)(a) & 0xFFFF0000u) | ((u32)(b) >> 16))
#define LO(a, b) ((u32)(a) << 16 | ((u32)(b) & 0xFFFF))
    EMIT2(HI(s, t), 0x7FFF0000);
    EMIT2(HI(dsdx, dtdx), 0);
    EMIT2(LO(s, t), 0);
    EMIT2(LO(dsdx, dtdx), 0);
    EMIT2(HI(dsde, dtde), 0);
    EMIT2(HI(dsdy, dtdy), 0);
    EMIT2(LO(dsde, dtde), 0);
    EMIT2(LO(dsdy, dtdy), 0);
#undef HI
#undef LO
}

/* Keeps the part of a polygon where p[axis] is at least `at` (sign 1) or at most `at` (sign -1). At most 8 corners in the end. */
static int cut(s32 (*p)[2], int n, int axis, s32 at, int sign)
{
    s32 to[8][2];
    int m = 0;
    for (int i = 0; i < n; i++) {
        const s32 *a = p[i], *b = p[i + 1 < n ? i + 1 : 0];
        s32 da = (a[axis] - at) * sign, db = (b[axis] - at) * sign;
        if (da >= 0) { to[m][0] = a[0]; to[m++][1] = a[1]; }
        if (da < 0 ? db > 0 : da > 0 && db < 0) {       /* it crosses the line between these two */
            to[m][axis] = at;
            to[m++][!axis] = a[!axis] + (s32)((s64)(b[!axis] - a[!axis]) * da / (da - db));
        }
    }
    memcpy(p, to, m * sizeof *to);
    return m;
}

static void draw_turned_sprite(const sprite *o, const rect *r)
{
    int big = (o->flags & SPR_BIG) != 0, pitch = obj_1d ? o->w << big : 32, w = o->w * 8, h = o->h * 8;
    int pa = matrices[o->matrix][0], pb = matrices[o->matrix][1], pc = matrices[o->matrix][2], pd = matrices[o->matrix][3];
    s32 det = pa * pd - pb * pc;
    u32 words = o->w << big, bytes = words * 4 * h;     /* per row, in all */
    if (!det) return;

    /* the picture: rows of words, the last tile first */
    u32 line = MAX(8, words * 4), need = line * h;
    if (pictures_used + need > PICTURE_BYTES) { gfx_kick(); gfx_wait(); pictures_used = 0; }
    u32 *pic = pictures + pictures_used / 4;
    pictures_used += (need + 63) & ~63;
    u32 any = 0;
    for (int ty = 0; ty < o->h; ty++)
        for (int tx = 0; tx < o->w; tx++) {
            const u32 *from = (const u32 *)(vram + (2048 + ((o->tile + ty * pitch + (tx << big)) & 1023)) * 32);
            u32 *to = pic + ty * 8 * (line / 4) + (o->w - 1 - tx) * (1 << big);
            if (big) for (int y = 0; y < 8; y++, to += line / 4) { to[0] = from[y * 2 + 1]; to[1] = from[y * 2]; any |= to[0] | to[1]; }
            else for (int y = 0; y < 8; y++, to += line / 4) any |= to[0] = from[y];
        }
    if (!any) return;
    dcache_wb(pic, need);

    int x0 = MAX(r->x0, o->x), y0 = MAX(r->y0, o->y), x1 = MIN(r->x1, o->x + o->bw * 8), y1 = MIN(r->y1, o->y + o->bh * 8);
    if (x0 >= x1 || y0 >= y1) return;
    int cx = (o->x + o->bw * 4) * 256, cy = (o->y + OY + o->bh * 4) * 256, part_h = bytes > 2048 ? h / 2 : h;
    /* 64x64 in 256 colours is too much for the texture memory: then it is two halves, side by side */
    for (int v0 = 0; v0 < h; v0 += part_h) {
    /* corners of the picture on the screen, in 1/256 pixels: the inverse of the matrix */
    int px[4], py[4];
    for (int i = 0; i < 4; i++) {
        s32 u = (i & 1 ? w : -w) * 128, v = ((i & 2 ? v0 + part_h : v0) * 2 - h) * 128;     /* from the centre, 1/256 texels */
        s64 a = ((s64)pd * u - (s64)pb * v) * 256 / det, b = ((s64)pa * v - (s64)pc * u) * 256 / det;
        px[i] = cx + (s32)MAX(-256000, MIN(256000, a));                 /* far off the screen: any big number will do */
        py[i] = cy + (s32)MAX(-256000, MIN(256000, b));
    }

    list_room(6 * 96 + 128);
    tmem_forget();
    draw_forget();
    job_forget();
    set_scissor(0, 0, 240, 160);
    EMIT2(C_SYNC_LOAD, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | (line / 2 - 1), PHYS(pic) + v0 * line);
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | (line / 8) << 9, 4u << 24);
    EMIT2(C_LOAD_TILE, 4u << 24 | (line / 2 - 1) << 14 | (part_h - 1) << 2);
    /* clamped, so that a pixel just outside shows the edge */
    EMIT2(C_SET_TILE | FMT_CI << 21 | (u32)big << 19 | (line / 8) << 9, (u32)(big ? 0 : o->pal) << 20 | 1u << 19 | 1u << 9);
    EMIT2(C_TILE_SIZE, (u32)(w - 1) << 14 | (part_h - 1) << 2);

    /* s = w - 1/256 - u and t = v, with u, v as the GBA works them out for the top left of each pixel */
    s32 dsdx = -pa * 8192, dsdy = -pb * 8192, dtdx = pc * 8192, dtdy = pd * 8192;
    s32 sc = (w * 128) * 8192 - 4096, tc = ((h - 2 * v0) * 128) * 8192 + 4096;      /* at the centre */
    s32 c[8][2] = { { px[1], py[1] }, { px[0], py[0] }, { px[2], py[2] }, { px[3], py[3] } };       /* in a circle */
    /* What lies outside is cut off here and not by the scissor. The RDP of the Analogue 3D stopped for good at a see-through sprite that
     * was leaving the picture on the left, twice in the same picture. The first triangle there lay wholly left of x = -4, and it was the
     * first one drawn with a scissor of less than 4 dots, 0 to 3. One of the two must be what it does not take; now there is neither.
     * On the right and at the bottom a little less: an edge that is rounded up must not reach the next dot. */
    int n = 4, bx0 = x0 * 256, bx1 = x1 * 256 - 1, by0 = (y0 + OY) * 256, by1 = (y1 + OY) * 256 - 1, out = 0;
    for (int i = 0; i < 4; i++) out |= (px[i] < bx0) | (px[i] > bx1) << 1 | (py[i] < by0) << 2 | (py[i] > by1) << 3;
    if (out & 1) n = cut(c, n, 0, bx0, 1);
    if (out & 2) n = cut(c, n, 0, bx1, -1);
    if (out & 4) n = cut(c, n, 1, by0, 1);
    if (out & 8) n = cut(c, n, 1, by1, -1);
    for (int k = 2; k < n; k++) {                       /* corners 0, 1, 2, then 0, 2, 3 and so on */
        const s32 *p = c[k == 2 ? 1 : k], *q = c[k == 2 ? 2 : k - 1];
        s32 s = sc + (s32)(((s64)dsdx * (p[0] - cx) + (s64)dsdy * (p[1] - cy)) >> 8);
        s32 t = tc + (s32)(((s64)dtdx * (p[0] - cx) + (s64)dtdy * (p[1] - cy)) >> 8);
        triangle(p[0], p[1], c[0][0], c[0][1], q[0], q[1], s, t, dsdx, dtdx, dsdy, dtdy);
    }
    }
    /* put back what the tiles use */
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TILE_SIZE, 15u << 14 | 1023u);
}

/* ------------------------------------------------------------------ one segment */
#define FX_NONE   0
#define FX_BLEND  1
#define FX_BRIGHT 2
#define FX_DARK   3

typedef struct { s16 x0, x1; u8 mask, zone; } span;     /* mask: BG0-3, OBJ, effects. Where the sprites' window is, there are two
                                                           in the same place: outside, then inside */
#define MAX_SPANS 24

static int in_window_y(u32 line, u32 top, u32 bottom)   /* as core/video.cc */
{
    if (top > 227) return 0;
    if (bottom > 227) return 1;
    if (top > bottom) return line > top || line <= bottom;
    return line >= top && line < bottom;
}

static int edges_drawn;                                 /* the shape of the windows is in the Z buffer: see draw_edges() */
static int split_window(const segment *g, int line, int win, int x0, int x1, span *out)
{
    u32 on = R16(g, REG_DISPCNT) >> 13;
    if (edges_drawn) {
        out[0] = (span){ 0, 240, R16(g, REG_WINOUT) & 0x3F, ZONE_OUTSIDE };
        out[1] = (span){ 0, 240, R16(g, REG_WINOUT) >> 8 & 0x3F, ZONE_INSIDE };
        return 2;
    }
    if (x0 >= x1) return 0;
    while (win < 2 && !(on >> win & 1)) win++;
    if (win == 2) {
        u32 rest = on ? R16(g, REG_WINOUT) & 0x3F : 0x3F, inside = R16(g, REG_WINOUT) >> 8 & 0x3F;
        int a = MAX(x0, win_x0), b = MIN(x1, win_x1), n = 0;
        if (!(on & 4) || !(R16(g, REG_DISPCNT) & 0x1000) || inside == rest || a >= b) {
            *out = (span){ x0, x1, rest, ZONE_ALL };
            return 1;
        }
        if (x0 < a) out[n++] = (span){ x0, a, rest, ZONE_ALL };
        out[n++] = (span){ a, b, rest, ZONE_OUTSIDE };
        out[n++] = (span){ a, b, inside, ZONE_INSIDE };
        if (b < x1) out[n++] = (span){ b, x1, rest, ZONE_ALL };
        return n;
    }
    u32 v = R16(g, REG_WINxV(win)), h = R16(g, REG_WINxH(win));
    int l = h >> 8, r = h & 0xFF, n = 0;
    if (!in_window_y(line, v >> 8, v & 0xFF) || l == r) return split_window(g, line, win + 1, x0, x1, out);
    u32 mask = R16(g, REG_WININ) >> (8 * win) & 0x3F;
    int cl = MAX(x0, MIN(x1, l)), cr = MAX(x0, MIN(x1, r));
    if (l < r) {
        n += split_window(g, line, win + 1, x0, cl, out + n);
        if (cl < cr) out[n++] = (span){ cl, cr, mask, ZONE_ALL };
        n += split_window(g, line, win + 1, cr, x1, out + n);
    } else {
        if (x0 < cr) out[n++] = (span){ x0, cr, mask, ZONE_ALL };
        n += split_window(g, line, win + 1, cr, cl, out + n);
        if (cl < x1) out[n++] = (span){ cl, x1, mask, ZONE_ALL };
    }
    return n;
}

/* The parts of a line in which a layer shows. Neighbours where it looks the same are put together, and so are the
 * outside and the inside of the sprites' window. */
typedef struct { rect r; u8 fx, zone, first, last; } part;     /* first, last: spans */
static int layer_parts(const span *sp, int spans, u32 bit, int y0, int y1, part *out)
{
    int n = 0;
    for (int i = 0; i < spans; i++) {
        span s = sp[i];
        int first = i;
        if (s.zone == ZONE_OUTSIDE && s.mask & sp[i + 1].mask & bit && !((s.mask ^ sp[i + 1].mask) & 32)) {
            s.zone = ZONE_ALL;
            i++;
        }
        if (!(s.mask & bit)) continue;
        part *was = &out[n - 1];
        if (n && !s.zone && !was->zone && was->r.x1 == s.x0 && was->fx == (s.mask & 32)) {
            was->r.x1 = s.x1;
            was->last = i;
        } else out[n++] = (part){ { s.x0, s.x1, y0, y1 }, s.mask & 32, s.zone, first, i };
    }
    return n;
}

static const u8 mode_layers[8] = { 0x1F, 0x17, 0x1C, 0x14, 0x14, 0x14, 0, 0 };

/* What has to happen to a layer (bit) with these layers (bits, 32 = backdrop) below it. */
static int layer_effect(const segment *g, u32 bit, u32 beneath, int effects_on, int always_blend)
{
    u32 bld = R16(g, REG_BLDCNT), fx = effects_on ? bld >> 6 & 3 : FX_NONE;
    u32 first = bld & bit, second = bld >> 8 & 0x3F;
    if (always_blend || (first && fx == FX_BLEND)) {
        u32 a = MIN(16, R16(g, REG_BLDALPHA) & 31), b = MIN(16, R16(g, REG_BLDALPHA) >> 8 & 31);
        if (!(beneath & second)) return always_blend && first && fx >= FX_BRIGHT ? fx : FX_NONE;
        return a == 16 && b == 0 ? FX_NONE : FX_BLEND;
    }
    if (first && fx >= FX_BRIGHT && (R16(g, REG_BLDY) & 31)) return fx;
    return FX_NONE;
}

/* Load the palette for a layer with this effect. Returns the weight for the blender, or 0 if it is not needed. */
static int layer_palette(const segment *g, int ef, int kind)
{
    if (ef == FX_BLEND) {
        u32 a = MIN(16, R16(g, REG_BLDALPHA) & 31), b = MIN(16, R16(g, REG_BLDALPHA) >> 8 & 31);
        if (a + b != 16 && b != 16) kind |= PAL_MIX;
        use_tlut(g->pal, kind);
        /* b = 16, all of the picture and something on top: the blender would overflow, so meet in the middle */
        return b == 0 ? 0 : b == 16 ? MAX(1, a * 8) : (16 - b) * 16;
    }
    use_tlut(g->pal, ef >= FX_BRIGHT ? kind | PAL_FX : kind);
    return 0;
}
static void layer_mode(const segment *g, int ef, int kind)
{
    int weight = layer_palette(g, ef, kind);
    set_mode(weight ? MODE_BLEND : MODE_TEX, weight);
}

/* ------------------------------------------------------------------ mosaic
 * The layer is drawn as usual, but beside the picture. Then the RDP takes one dot of every block to a small picture,
 * and that one, enlarged, goes to the real place. */
static u16 beside[240 * 160] ALIGNED(64);
static void fill_lines(int y0, int y1, u16 colour);

static int has_mosaic(const u32 *regs, int bg)          /* regs as in a segment */
{
    const segment *g = (const segment *)regs;
    return R16(g, REG_MOSAIC) & 0xFF && R16(g, REG_BGxCNT(bg)) & 0x40;
}

static void draw_on(u32 address, int width)             /* which picture the RDP draws on */
{
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_COLOR_IMAGE | FMT_RGBA << 21 | 2u << 19 | (width - 1), address);
}

static void draw_mosaic_layer(const segment *g, int bg, int ef, int kind, const rect *r)
{
    int h = (R16(g, REG_MOSAIC) & 15) + 1, v = (R16(g, REG_MOSAIC) >> 4 & 15) + 1;
    int xs = r->x0 - r->x0 % h, ys = r->y0 - r->y0 % v; /* the blocks start at the top left of the screen */
    int cols = (r->x1 - xs + h - 1) / h, rows = (r->y1 - ys + v - 1) / v, pitch = MAX(16, (cols + 3) & ~3), weight, k;     /* see wide_enough() */
    rect all = { xs, r->x1, ys, r->y1 };
    u32 *small;

    if (r->x0 >= r->x1 || r->y0 >= r->y1) return;
    if (pictures_used + pitch * rows * 2 > PICTURE_BYTES) { gfx_kick(); gfx_wait(); pictures_used = 0; }
    small = pictures + pictures_used / 4;
    pictures_used += (pitch * rows * 2 + 63) & ~63;

    int here = zone;
    zone = ZONE_ALL;
    list_room(160 * 48 + 1024);
    draw_on(PHYS(beside) - (OY * 240) * 2, 240);
    fill_lines(ys, r->y1, 0);
    weight = layer_palette(g, ef, kind);
    set_mode(MODE_TEX, 0);
    draw_text_layer(bg, R16(g, REG_BGxCNT(bg)), R16(g, REG_BGxHOFS(bg)), R16(g, REG_BGxVOFS(bg)), &all);

    list_room(160 * 48 + 1024);
    tmem_forget();
    draw_forget();
    job_forget();
    draw_on(PHYS(small), pitch);
    set_mode(MODE_FILL, 0);
    set_scissor(0, -OY, pitch, rows - OY);
    EMIT2(C_FILL_COLOR, 0);
    EMIT2(C_FILL_RECT | (u32)(pitch - 1) << 14 | (rows - 1) << 2, 0);
    set_mode(MODE_IMAGE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | 239, PHYS(beside));
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | 60u << 9, 4u << 24);
    for (k = 0; k < rows; k++) {                        /* line by line: every h-th dot */
        u32 y = ys + k * v;
        EMIT2(C_SYNC_LOAD, 0);
        EMIT2(C_SYNC_TILE, 0);
        EMIT2(C_LOAD_TILE | y << 2, 4u << 24 | 239u << 14 | y << 2);
        EMIT2(C_TEXRECT | (u32)cols << 14 | (k + 1) << 2, 4u << 24 | k << 2);
        EMIT2((u32)xs << 21 | y << 5, (u32)h << 26 | 1u << 10);
    }

    draw_on(PHYS(fb) - (OY * 240) * 2, 240);
    set_scissor(r->x0, r->y0, r->x1, r->y1);
    zone = here;
    set_mode(weight ? MODE_IMAGE_BLEND : MODE_IMAGE, weight);
    EMIT2(C_SYNC_LOAD, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | (pitch - 1), PHYS(small));
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | (u32)(pitch / 4) << 9, 4u << 24);
    /* half the texture memory at a time; the pieces are short enough for the rounded steps to hit the right dots */
    int lines = MAX(1, MIN(1024 / pitch, 64 / v)), wide = 64 / h * h, dx = (1024 + h - 1) / h, dy = (1024 + v - 1) / v;
    for (k = 0; k < rows; k += lines) {
        int last = MIN(rows, k + lines), y = MAX(ys + k * v, r->y0), y1 = MIN(ys + last * v, r->y1);
        EMIT2(C_SYNC_LOAD, 0);
        EMIT2(C_SYNC_TILE, 0);
        EMIT2(C_LOAD_TILE | k << 2, 4u << 24 | (u32)(pitch - 1) << 14 | (last - 1) << 2);
        for (int yb; y < y1; y = yb) {
            yb = (y - ys) % v ? MIN(y1, ys + ((y - ys) / v + 1) * v) : y1;     /* the first block may be cut */
            for (int x = r->x0, xb; x < r->x1; x = xb) {
                xb = MIN(r->x1, (x - xs) % h ? xs + ((x - xs) / h + 1) * h : x + wide);
                u32 s = ((x - xs) * 32 + h - 1) / h, t = ((y - ys) * 32 + v - 1) / v;
                EMIT2(C_TEXRECT | (u32)xb << 14 | (yb + OY) << 2, 4u << 24 | (u32)x << 14 | (y + OY) << 2);
                EMIT2(s << 16 | t, (u32)dx << 16 | dy);
            }
        }
    }
    /* put back what the tiles use */
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TILE_SIZE, 4u << 24 | 15u << 14 | 1023u);
    tmem_forget();
    draw_forget();
    job_forget();
}

/* ------------------------------------------------------------------ see-through, as a GBA does it
 * Only the top sprite of each dot counts there. If that one is see-through, it is added to the background behind it,
 * never to other sprites. And with the weights most games use, 12/16 of the sprite and 8/16 of what is behind, the sum
 * can be more than white and is cut off. The blender can do neither. So where it makes a difference, the layer or the
 * sprites are drawn beside the picture first, and then the colour combiner adds the two up. */
u16 gfx_behind[240 * 160] ALIGNED(64);                  /* the backgrounds without any sprites */
#define behind gfx_behind

/* The brightest part (0-31) of the colours in these palettes: 0-15 for backgrounds, 16-31 for sprites */
static u32 brightest(snapshot *p, u32 first, u32 n)
{
    u32 most = 0;
    for (; n--; first++) {
        if (p->top[first] == 255) {
            u32 top = 0;
            for (int i = 1; i < 16; i++) {
                u32 c = p->raw[first * 16 + i], r = c >> 11, gr = c >> 6 & 31, b = c >> 1 & 31;
                top = MAX(top, MAX(r, MAX(gr, b)));
            }
            p->top[first] = top;
        }
        most = MAX(most, p->top[first]);
    }
    return most;
}

static inline void weights(const segment *g, u32 *a, u32 *b)
{
    *a = MIN(16, R16(g, REG_BLDALPHA) & 31);
    *b = MIN(16, R16(g, REG_BLDALPHA) >> 8 & 31);
}

/* The part of a picture that fill mode or two-cycle mode works on: r, but at least 16 dots wide, and from a multiple of 4 to
 * another. The RDP of the Analogue 3D stops for good at a two-cycle rectangle 3 or 4 dots wide (at x = 0, with 4 texels in a line
 * of its tiles); 12 dots and more have always worked, of any height. In one-cycle mode it draws any width. What there is more
 * than was asked for must do no harm: beside the picture it is empty. */
static rect wide_enough(const rect *r)
{
    rect w = { r->x0 & ~3, (r->x1 + 3) & ~3, r->y0, r->y1 };
    if (w.x1 - w.x0 < 16) {
        w.x0 = MIN(w.x0, 240 - 16);
        w.x1 = w.x0 + 16;
    }
    return w;
}

/* Inside r, wherever something has been drawn beside the picture: a/16 of that and b/16 of the picture at `under`.
 * The combiner has two steps, and what comes out of the second is cut off at white, as long as it is not more than 1.5
 * times that. Beyond, it is done in two rounds. The numbers 243 and 249 (not 256) make up for how the RDP widens 5 bits
 * to 8: with them the result is mostly the GBA's, else one step beside it. */
static void add_up(const rect *part, const u16 *under, u32 a, u32 b)
{
    const rect whole = wide_enough(part), *r = &whole;
    u32 x0 = r->x0, words = (r->x1 - x0) >> 2, lines = 256 / words;
    u32 corner = x0 << 14, end = (x0 + words * 4 - 1) << 14, left = b == 16 ? a : a + b, k = left ? MIN(255, (256 * a + left / 2) / left) : 0;
    do {
        list_room((r->y1 - r->y0 + lines) / lines * 72 + 256);
        draw_on(PHYS(fb) - (OY * 240) * 2, 240);
        set_scissor(r->x0, r->y0, r->x1, r->y1);
        /* two cycles, no palette. What is see-through beside the picture is left out by way of the coverage: the RDP's
         * comparison of alpha looks at the wrong dot in this mode, the next one */
        EMIT2(C_OTHER_MODES | 1u << 20 | 0xCF0, 3u << 26 | 2u << 18 | 3u << 12 | 2u << 8 | 1u << 3 | zone_bits[zone]);
        if (b == 16) {                                  /* beside * k + under, half of it at a time */
            u32 now = left > 8 ? left - left / 2 : left;
            left -= now;
            EMIT2(C_COMBINE | (1u << 20 | 3u << 15 | 7u << 12 | 7u << 9 | 8u << 5 | 31u),
                  8u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 2u << 15 | 7u << 12 | 1u << 9 | 0u << 6 | 7u << 3 | 0u);
            EMIT2(C_PRIM_COLOR, (243 * now + 8) / 16 * 0x01010100u);
        } else {                                        /* (beside - under) * k + under, and that made larger or smaller */
            u32 now = MIN(left, 24), gain = (249 * now + 8) / 16 + (now > 16);
            left = left > 24 ? (left * 16 + 12) / 24 : 0;
            EMIT2(C_COMBINE | (1u << 20 | 3u << 15 | 7u << 12 | 7u << 9 | 0u << 5 | 5u),
                  2u << 28 | 8u << 24 | 7u << 21 | 7u << 18 | 2u << 15 | 7u << 12 | 1u << 9 | (now > 16 ? 0u : 7u) << 6 | 7u << 3 | 0u);
            EMIT2(C_PRIM_COLOR, k * 0x01010100u);
            EMIT2(C_ENV_COLOR, (now > 16 ? gain - 256 : gain) * 0x01010100u);
            k = 0;                                      /* second round: only what is in the picture by then */
        }
        EMIT2(C_SYNC_TILE, 0);
        EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | words << 9, 4u << 24);
        EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | words << 9 | 256, 5u << 24);
        for (int y = r->y0; y < r->y1; y += lines) {
            int next = MIN(y + (int)lines, r->y1);
            EMIT2(C_SYNC_LOAD, 0);
            EMIT2(C_SYNC_TILE, 0);
            EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | 239, PHYS(beside));
            EMIT2(C_LOAD_TILE | corner | y << 2, 4u << 24 | end | (next - 1) << 2);
            EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | 239, PHYS(under));
            EMIT2(C_LOAD_TILE | corner | y << 2, 5u << 24 | end | (next - 1) << 2);
            EMIT2(C_TEXRECT | (u32)r->x1 << 14 | (next + OY) << 2, 4u << 24 | (u32)r->x0 << 14 | (y + OY) << 2);
            EMIT2((u32)r->x0 << 21 | y << 5, 1u << 26 | 1u << 10);
        }
        under = fb;
    } while (left);
    /* put back what the tiles use. The palette's place in the texture memory is gone, too */
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TILE_SIZE, 4u << 24 | 15u << 14 | 1023u);
    EMIT2(C_TILE_SIZE, 5u << 24 | 15u << 14 | 1023u);
    rdp_mode = MODE_NONE;
    rdp_has.owner = 0;
    tmem_forget();
    draw_forget();
    job_forget();
}

/* Clears a part of a picture that is only used for a while */
static void fill_part(const rect *part, u16 colour)
{
    const rect r = wide_enough(part);
    set_mode(MODE_FILL, 0);
    set_scissor(r.x0, r.y0, r.x1, r.y1);
    EMIT2(C_FILL_COLOR, (u32)colour << 16 | colour);
    EMIT2(C_FILL_RECT | (u32)(r.x1 - 1) << 14 | (r.y1 - 1 + OY) << 2, (u32)r.x0 << 14 | (r.y0 + OY) << 2);
}

/* ------------------------------------------------------------------ rotated and scaled layers
 * On these every dot of a line can be from another tile, and the settings can be others for each line: that is how the ground of a race
 * track is made. The RDP cannot do that with its 4 KB of texture memory. So the CPU looks up the number of the colour of each dot
 * when the lines are recorded, and the RDP draws that as a picture with 256 colours: with priority, windows, fades and all. */
static int is_turned(const segment *g, int bg)
{
    int mode = R16(g, REG_DISPCNT) & 7;
    return bg >= 0 && ((mode == 1 && bg == 2) || (mode == 2 && bg >= 2));
}
static inline int layer_kind(const segment *g, int bg) { return PAL_BG | (R16(g, REG_BGxCNT(bg)) & 0x80 || is_turned(g, bg) ? PAL_BIG : 0); }

typedef struct { u32 x, y, dx, dy; const u8 *map, *chars; u32 dots, tile, tiles, rows, up; } turned_dots;     /* turn.S knows the order */
void turned_near(u8 *to, const u8 *end, const turned_dots *t), turned_far(u8 *to, const u8 *end, const turned_dots *t);
static inline __attribute__((always_inline)) void turned_line(u32 cnt, u32 x, u32 y, s32 pa, s32 pc, u8 *to)
{
    u32 size = cnt >> 14, tiles = (16 << size) - 1, dots = (128 << size << 8) - 1;
    s32 first = 0, last = 240, from = 0;
    if (!(cnt & 0x2000)) {                              /* nothing beside the map. From where to where is the line on it? */
        s32 limit = dots + 1;
        for (int k = 0; k < 2; k++) {
            s32 p = k ? (s32)y : (s32)x, d = k ? pc : pa, a = 0, b = 240;
            if (!d) { if ((u32)p >= (u32)limit) b = 0; }
            else if (d > 0) {
                if (p < 0) a = (-p + d - 1) / d;
                b = p >= limit ? 0 : (limit - p + d - 1) / d;
            } else {
                if (p >= limit) a = (p - limit) / -d + 1;
                b = p < 0 ? 0 : p / -d + 1;
            }
            first = MAX(first, a);
            last = MIN(last, b);
        }
        if (first >= last) { memset(to, 0, 240); return; }
        from = first & ~3;
    }
    turned_dots t = { x + pa * from, (y + pc * from) & dots, pa, pc & dots, vram + (cnt >> 8 & 31) * 2048, vram + (cnt >> 2 & 3) * 0x4000,
                      dots & ~0xFFu, dots & ~0x7FFu, tiles, tiles << (size + 4), 7 - size };
    ((pa < 0 ? -pa : pa) + (pc < 0 ? -pc : pc) < 200 ? turned_near : turned_far)(to + from, to + ((last + 3) & ~3), &t);
    if (first) memset(to, 0, first);
    if (last < 240) memset(to + last, 0, 240 - last);
}

/* The same line, by the RSP if that is there. Its copy of video memory is made when these lines go off, and nothing changes there before that.
 * It has a few limits: how far two dots may be from each other, and where the line begins if there is nothing beside the map. */
#define GROUND_COVERS  0x8000                           /* n64/ground.S: this line notes which eights of its dots all have something in them, */
#define GROUND_COVERED 0x4000                           /* and that one of the lower layer leaves those out */
static u32 ground_cover[160][2] ALIGNED(16);            /* between the two. Only the RSP looks at it */
static inline __attribute__((always_inline)) int ground_can(u32 cnt, s32 x, s32 y, s32 pa, s32 pc)
{
    return use_rsp && (u32)(pa + 2048) <= 4096 && (u32)(pc + 877) <= 2 * 877 && (cnt & 0x2000 || !(((x + (1 << 22)) | (y + (1 << 22))) & ~0x7FFFFF));
}
static inline __attribute__((always_inline)) void turned_record(u32 cnt, s32 x, s32 y, s32 pa, s32 pc, int bg, u32 line, u32 flags)
{
    if (!ground_can(cnt, x, y, pa, pc)) {
        turned_line(cnt, x, y, pa, pc, turned[turned_now][bg - 2][line]);
        return;
    }
    turned_job *j = turned_end[bg - 2]++;
    line_ready((u32 *)j);
    j->x = x;
    j->y = y;
    j->pa = pa;
    j->pc = pc;
    j->cnt = cnt;
    j->line = ((bg - 2) * 160 + line) | flags;
}

/* ------------------------------------------------------------------ rotated layers that the RDP turns
 * Same matrix on all lines: then the layer is one flat picture, drawn at an angle. It is put together in memory when its tiles or its map have
 * changed, mirrored like all pictures here: s = size - x. Texture memory has room for 56 x 36 of it, so the RDP gets it in pieces of
 * 47 x 34 or so, two triangles or a few more each. Next to each there is a dot of its neighbours, and the pieces overlap a little: no gaps. */
#define SPIN_PAGES 2                                    /* 256 x 256 */
#define SPIN_W 56
#define SPIN_H 36
typedef struct {
    u8 *dots;
    u32 key, stale, used, full[32];                     /* made from this; pieces of video memory that are newer; the RDP may read it; a bit for each tile with something in it */
} spin_map;
static spin_map spin_maps[2];
static u32 spin_asked;                                  /* as turned_asked, a bit for each layer: wanted; 4 and 8: tried */

static int spin_possible(u32 cnt, const spin *q)
{
    s64 det = (s64)q->pa * q->pd - (s64)q->pb * q->pc;
    if (det < 0) det = -det;
    return !(cnt & 0x8040) && det >= 1024 && det <= 65536 * 5;     /* not bigger than 256 x 256, no mosaic; from 8 times as big to half as big */
}
static const spin_map *spin_ready(int n, u32 cnt)       /* the layer as a picture */
{
    spin_map *m = &spin_maps[n];
    u32 tiles = 16 << (cnt >> 14), map = (cnt >> 8 & 31) * 2048, chars = (cnt >> 2 & 3), key = cnt & 0xDF0C;
    if (m->key == key && !(m->stale & (1u << chars | 1u << (map >> 14))) && use_rsp) return m;
    if (m->used) { gfx_kick(); gfx_wait(); }            /* another part of the same picture */
    m->key = key;
    m->stale = 0;
    for (u32 ty = 0; ty < tiles; ty++) {
        const u32 *from[32];
        u32 any[32], *to = (u32 *)(m->dots + ty * tiles * 64), full = 0;
        for (u32 tx = 0; tx < tiles; tx++) {            /* the last tile first */
            from[tx] = (const u32 *)(vram + chars * 0x4000 + vram[(map + ty * tiles + tiles - 1 - tx) ^ 3] * 64);
            any[tx] = 0;
        }
        for (u32 y = 0; y < 16; y += 2)
            for (u32 tx = 0; tx < tiles; tx += 2, to += 4) {
                const u32 *a = from[tx] + y, *b = from[tx + 1] + y;
                line_ready(to);
                any[tx] |= to[0] = a[1]; any[tx] |= to[1] = a[0];
                any[tx + 1] |= to[2] = b[1]; any[tx + 1] |= to[3] = b[0];
            }
        for (u32 tx = 0; tx < tiles; tx++) full |= (u32)(any[tx] != 0) << tx;
        m->full[ty] = full;
    }
    dcache_flush_all();
    return m;
}
/* A piece: its corners on the screen in 1/256 dots, in a circle. What is outside of r is cut off: see draw_turned_sprite() */
static void spin_piece(const s32 (*corner)[2], const rect *r, s64 s0, s64 t0, const spin *q)
{
    s32 c[8][2], dsdx = -q->pa * 8192, dsdy = -q->pb * 8192, dtdx = q->pc * 8192, dtdy = q->pd * 8192;
    int n = 4, bx0 = r->x0 * 256, bx1 = r->x1 * 256 - 1, by0 = (r->y0 + OY) * 256, by1 = (r->y1 + OY) * 256 - 1, out = 0;
    memcpy(c, corner, 4 * sizeof *c);
    for (int i = 0; i < 4; i++) out |= (c[i][0] < bx0) | (c[i][0] > bx1) << 1 | (c[i][1] < by0) << 2 | (c[i][1] > by1) << 3;
    if (out & 1) n = cut(c, n, 0, bx0, 1);
    if (out & 2) n = cut(c, n, 0, bx1, -1);
    if (out & 4) n = cut(c, n, 1, by0, 1);
    if (out & 8) n = cut(c, n, 1, by1, -1);
    for (int k = 2; k < n; k++) {
        const s32 *p = c[k == 2 ? 1 : k], *b = c[k == 2 ? 2 : k - 1];
        s32 s = (s32)(s0 - (((s64)q->pa * p[0] + (s64)q->pb * p[1]) << 5)), t = (s32)(t0 + (((s64)q->pc * p[0] + (s64)q->pd * p[1]) << 5));
        triangle(p[0], p[1], c[0][0], c[0][1], b[0], b[1], s, t, dsdx, dtdx, dsdy, dtdy);
    }
}
static int spin_overlaps = 1;                               /* pieces may overlap: not if the layer is see-through */
static __attribute__((minsize)) void draw_spun_layer(const segment *g, int bg, const rect *r)            /* the palette is loaded, the mode set */
{
    const spin *q = &g->spins[bg - 2];
    u32 cnt = R16(g, REG_BGxCNT(bg)), wrap = cnt & 0x2000;
    int size = 128 << (cnt >> 14);
    const spin_map *m = spin_ready(bg - 2, cnt);
    /* s and t of the screen's top left corner, and which ones can be seen, in 1/256 */
    s32 line = (s32)q->y0 + OY, s0 = (size << 8) - 1 - q->x + q->pb * line, t0 = q->y - q->pd * line;
    s32 x0 = r->x0, x1 = r->x1 - 1, y0 = r->y0 + OY, y1 = r->y1 + OY - 1, whole = size << 8;
    s32 sl = s0 - MAX(q->pa * x0, q->pa * x1) - MAX(q->pb * y0, q->pb * y1), sh = s0 - MIN(q->pa * x0, q->pa * x1) - MIN(q->pb * y0, q->pb * y1);
    s32 tl = t0 + MIN(q->pc * x0, q->pc * x1) + MIN(q->pd * y0, q->pd * y1), th = t0 + MAX(q->pc * x0, q->pc * x1) + MAX(q->pd * y0, q->pd * y1);
    if (x0 > x1 || y0 > y1) return;
    if (wrap) {
        s32 far = sl & -whole;
        s0 -= far; sl -= far; sh -= far;
        far = tl & -whole;
        t0 -= far; tl -= far; th -= far;
    } else {
        sl = MAX(sl, 0); sh = MIN(sh, whole - 1);
        tl = MAX(tl, 0); th = MIN(th, whole - 1);
        if (sl > sh || tl > th) return;
    }
    /* the other way round: where is s, t on the screen? In 1/65536 dots, and how far apart two dots of the layer are */
    s64 det = (s64)q->pa * q->pd - (s64)q->pb * q->pc;
    s64 ox = ((s64)q->pd * (s0 * 2 + 1) + (s64)q->pb * (t0 * 2 + 1)) * 32768 / det, oy = -((s64)q->pc * (s0 * 2 + 1) + (s64)q->pa * (t0 * 2 + 1)) * 32768 / det;
    s32 xs = (s32)(-((s64)q->pd << 24) / det), ys = (s32)(((s64)q->pc << 24) / det), xt = (s32)(-((s64)q->pb << 24) / det), yt = (s32)(((s64)q->pa << 24) / det);

    spin_maps[bg - 2].used = 1;
    list_room(1024);
    tmem_forget();
    draw_forget();
    job_forget();
    set_scissor(0, 0, 240, 160);
    EMIT2(C_SYNC_LOAD, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TEX_IMAGE | FMT_CI << 21 | 1u << 19 | (size - 1), PHYS(m->dots));
    EMIT2(C_SET_TILE | FMT_CI << 21 | 1u << 19 | (u32)(SPIN_W / 8) << 9, 1u << 19 | 1u << 9);          /* clamped */
    for (int t = tl >> 8, te; t <= th >> 8; t = te) {
        int whole_t = t & -size, in_t = t - whole_t, top = in_t ? in_t - 1 : 0, bottom = MIN(size, top + SPIN_H), end_t = bottom == size ? size : bottom - 1;
        te = whole_t + end_t;
        u32 row = 0;
        for (int k = in_t >> 3; k <= (end_t - 1) >> 3; k++) row |= m->full[k];
        if (!row) continue;
        for (int s = sl >> 8, se; s <= sh >> 8; s = se) {
            int whole_s = s & -size, in_s = s - whole_s, left = in_s ? (in_s - 1) & ~7 : 0, right = MIN(size, left + SPIN_W), end_s = right == size ? size : right - 1;
            se = whole_s + end_s;
            if (!(row >> (in_s >> 3) & ((2u << (((end_s - 1) >> 3) - (in_s >> 3))) - 1))) continue;
            /* the corners, an eighth of a dot further out */
            s32 a0 = s * 8, a1 = se * 8, b0 = t * 8, b1 = te * 8, c[4][2];
            if (spin_overlaps) {
                if (wrap || in_s) a0--;
                if (wrap || end_s < size) a1++;
                if (wrap || in_t) b0--;
                if (wrap || end_t < size) b1++;
            }
            s32 lx = 1 << 30, hx = -lx, ly = lx, hy = hx;
            for (int i = 0; i < 4; i++) {
                s32 a = (i + 1) & 2 ? a1 : a0, b = i & 2 ? b1 : b0;
                c[i][0] = (s32)((ox + (((s64)a * xs + (s64)b * xt) >> 3)) >> 8);
                c[i][1] = (s32)((oy + (((s64)a * ys + (s64)b * yt) >> 3)) >> 8);
                lx = MIN(lx, c[i][0]); hx = MAX(hx, c[i][0]);
                ly = MIN(ly, c[i][1]); hy = MAX(hy, c[i][1]);
            }
            lx = MAX(lx >> 8, r->x0); hx = MIN((hx >> 8) + 1, r->x1);
            ly = MAX((ly >> 8) - OY, r->y0); hy = MIN((hy >> 8) + 1 - OY, r->y1);
            if (lx >= hx || ly >= hy) continue;
            list_room(6 * 4 * 96 + 64);
            EMIT2(C_SYNC_LOAD, 0);
            EMIT2(C_SYNC_TILE, 0);
            EMIT2(C_LOAD_TILE | (u32)left << 14 | top << 2, (u32)(right - 1) << 14 | (bottom - 1) << 2);
            s64 sv = ((s64)s0 << 13) + 4096 - ((s64)whole_s << 21), tv = ((s64)t0 << 13) + 4096 - ((s64)whole_t << 21);
            /* triangle() wants corners less than 128 dots from each other */
            for (int y = ly, ye; y < hy; y = ye) {
                ye = hy - ly < 120 ? hy : MIN(hy, y + 100);
                for (int x = lx, xe; x < hx; x = xe) {
                    xe = hx - lx < 120 ? hx : MIN(hx, x + 120);
                    rect part = { x, xe, y, ye };
                    spin_piece(c, &part, sv, tv, q);
                }
            }
        }
    }
    /* put back what the tiles use */
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TILE_SIZE, 15u << 14 | 1023u);
}

static u32 turned_parts;
static void ground_ahead(u32 y);
/* The map and the tiles of a turned layer, 16 KB each. The map may begin anywhere */
static inline __attribute__((always_inline)) u32 turned_shows(u32 cnt)
{
    u32 map = (cnt >> 8 & 31) * 2048;
    return 1u << (cnt >> 2 & 3) | 1u << (map >> 14) | 1u << ((map + (256u << (cnt >> 14) * 2) - 1) >> 14);
}
/* Not worth it, or not one flat picture after all: the CPU does these n lines. Video memory is still as it was when they were recorded. */
static __attribute__((noinline, minsize)) void spin_undo(segment *g, int bg, s32 n)
{
    const spin *q = &g->spins[bg - 2];
    g->spun &= ~(1u << (bg - 2));
    turned_parts |= turned_shows(R16(g, REG_BGxCNT(bg)));
    for (s32 i = 0; i < n; i++) turned_record(R16(g, REG_BGxCNT(bg)), q->x + i * q->pb, q->y + i * q->pd, q->pa, q->pc, bg, q->y0 + i, 0);
}
/* A new piece of the picture begins with line y0, or one goes on that has layers for the RDP to turn: is it still one flat picture? */
static __attribute__((noinline, minsize)) void spin_look(segment *g, u32 y0, u32 disp)
{
    for (int bg = disp & 1 ? 2 : 3; bg >= 2; bg--) {
        if (!(disp >> (8 + bg) & 1)) continue;
        u32 bit = 1u << (bg - 2), cnt = read_ioreg(REG_BGxCNT(bg));
        spin now = { affine_reference_x[bg - 2], affine_reference_y[bg - 2], (s16)read_ioreg(REG_BGxPA(bg)), (s16)read_ioreg(REG_BGxPB(bg)),
                     (s16)read_ioreg(REG_BGxPC(bg)), (s16)read_ioreg(REG_BGxPD(bg)), y0 }, *q = &g->spins[bg - 2];
        if (g->y0 == y0) {
            if (!spin_possible(cnt, &now)) continue;
            spin_asked |= bit;
            if (spin_maps[bg - 2].dots) { *q = now; g->spun |= bit; }
        } else if (g->spun & bit) {
            s32 n = (s32)(y0 - q->y0);
            if (now.pa == q->pa && now.pb == q->pb && now.pc == q->pc && now.pd == q->pd && now.x == q->x + n * q->pb && now.y == q->y + n * q->pd) continue;
            spin_undo(g, bg, n);                        /* not one after all */
        }
    }
}
/* Both layers, and nothing but the upper one is seen where that has something: layer 2 in front, no mixture of the two, and in no window layer 3 without it? */
static inline __attribute__((always_inline)) int turned_hides(u32 disp, u32 cnt)
{
    const u32 *io = (const u32 *)io_registers;
    if ((io[REG_BLDCNT / 2] & 0xC4) == 0x44 || (cnt & 3) > (cnt >> 16 & 3) || (cnt | cnt >> 16) & 0x40) return 0;
    if (!(disp & 0xE000)) return 1;
    u32 in = io[REG_WININ / 2] & 0xFFFF, out = io[REG_WININ / 2] >> 16;
#define ONLY_3(mask) (((mask) & 12) == 8)
    return !ONLY_3(out) && !(disp & 0x2000 && ONLY_3(in)) && !(disp & 0x4000 && ONLY_3(in >> 8)) && !(disp & 0x8000 && ONLY_3(out >> 8));
}
/* These lines, the last ones recorded, with the settings as they are now */
static void turned_lines(u32 y0, u32 y1)
{
    const u32 *io = (const u32 *)io_registers;          /* two registers in a word, the first one in its lower half */
    u32 disp = io[REG_DISPCNT / 2], here = disp >> 10 & (disp & 1 ? 1 : 3), cnt = io[REG_BG2CNT / 2];            /* mode 1: only layer 2 */
    segment *g = &segs[seg_count - 1];
    if (g->y0 == y0 || g->spun) { spin_look(g, y0, disp); here &= ~g->spun; }
    int hides = here == 3 && turned_hides(disp, cnt);
    turned_parts |= (here & 1 ? turned_shows(cnt & 0xFFFF) : 0) | (here & 2 ? turned_shows(cnt >> 16) : 0);
    for (u32 l = y0; l < y1; l++) {
        int both = hides && ground_can(cnt & 0xFFFF, affine_reference_x[0], affine_reference_y[0], (s16)io[REG_BG2PA / 2], (s16)io[REG_BG2PC / 2]);
        for (int i = 1; i >= 0; i--)
            if (here >> i & 1)
                turned_record(i ? cnt >> 16 : cnt & 0xFFFF, affine_reference_x[i], affine_reference_y[i], (s16)io[REG_BG2PA / 2 + i * 4], (s16)io[REG_BG2PC / 2 + i * 4], i + 2, l,
                              both ? i ? GROUND_COVERED : GROUND_COVERS : 0);
        if ((cnt | cnt >> 16) & 0x40) {
            write_ioreg(REG_VCOUNT, l);
            advance_affine();                           /* with mosaic it depends on the line */
        } else for (int i = 0; i < 2; i++) {
            affine_reference_x[i] += (s32)io[REG_BG2PA / 2 + i * 4] >> 16;
            affine_reference_y[i] += (s32)io[REG_BG2PC / 2 + i * 4] >> 16;
        }
    }
    if (use_rsp) ground_ahead(y1);
}
static void draw_turned_layer(int bg, const rect *r)    /* the palette is loaded, the mode set */
{
    u32 base = PHYS(turned[turned_now][bg - 2]);
    list_room(20 * 48 + 256);
    set_scissor(r->x0, r->y0, r->x1, r->y1);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TEX_IMAGE | FMT_CI << 21 | 1u << 19 | 239, base);
    EMIT2(C_SET_TILE | FMT_CI << 21 | 1u << 19 | 30u << 9, 4u << 24);
    for (int y = r->y0, e; y < r->y1; y = e) {          /* eight lines fill half of the texture memory, the other one is the palette */
        e = MIN(y + 8, r->y1);
        EMIT2(C_SYNC_LOAD, 0);
        EMIT2(C_LOAD_TILE | y << 2, 4u << 24 | 239u << 14 | (e - 1) << 2);
        EMIT2(C_TEXRECT | (u32)r->x1 << 14 | (e + OY) << 2, 4u << 24 | (u32)r->x0 << 14 | (y + OY) << 2);
        EMIT2((u32)r->x0 << 21 | y << 5, 1u << 26 | 1u << 10);
    }
    /* put back what the tiles use */
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_TILE_SIZE, 4u << 24 | 15u << 14 | 1023u);
    tmem_forget();
    draw_forget();
    job_forget();
}

static void draw_background(const segment *g, int bg, const rect *r)
{
    if (is_turned(g, bg) && g->spun >> (bg - 2) & 1) draw_spun_layer(g, bg, r);
    else if (is_turned(g, bg)) draw_turned_layer(bg, r);
    else if (g->moving >> bg & 1) draw_moving_layer(bg, R16(g, REG_BGxCNT(bg)), line_scroll[bg], r);
    else draw_text_layer(bg, R16(g, REG_BGxCNT(bg)), R16(g, REG_BGxHOFS(bg)), R16(g, REG_BGxVOFS(bg)), r);
}

/* A see-through background, if the blender cannot do it (else returns 0) */
static int add_background(const segment *g, int bg, int kind, const rect *r)
{
    u32 a, b;
    weights(g, &a, &b);
    if (a + b <= 16 || brightest(&snaps[g->pal], 0, 16) * a <= 31 * (16 - b)) return 0;
    int here = zone;
    list_room(256);
    draw_on(PHYS(beside) - (OY * 240) * 2, 240);
    zone = ZONE_ALL;
    fill_part(r, 0);
    layer_mode(g, FX_NONE, kind);
    draw_background(g, bg, r);
    zone = here;
    add_up(r, fb, a, b);
    return 1;
}

static inline rect sprite_box(const sprite *o, const rect *r)
{
    return (rect){ MAX(o->x, r->x0), MIN(o->x + o->bw * 8, r->x1), MAX(o->y, r->y0), MIN(o->y + o->bh * 8, r->y1) };
}
static inline int apart(const rect *a, const rect *b)
{
    return a->x0 >= b->x1 || b->x0 >= a->x1 || a->y0 >= b->y1 || b->y0 >= a->y1;
}
static void draw_one_sprite(const sprite *o, const rect *r)
{
    if (o->flags & SPR_TURN) draw_turned_sprite(o, r);
    else draw_sprite(o, r);
}

/* See-through sprites from number n on, as many as follow each other. Returns the number after the last one if the
 * blender would get them wrong and they have been drawn here, else 0. sp: the spans that make up r. */
static int add_sprites(const segment *g, int prio, int n, const rect *r, u32 below, int fx_on, const span *sp, int spans, u32 layers)
{
    snapshot *pal = &snaps[g->pal];
    u32 a, b, limit;
    rect boxes[64], all = { 240, 0, 160, 0 };
    u8 which[64];
    int count = 0, needed = 0, redraw = 0, next;        /* redraw: the picture is not what is behind them */
    weights(g, &a, &b);
    limit = a + b <= 16 ? 31 : 31 * (16 - b) / a;       /* brighter than this, and the blender cuts off too early */

    for (next = n; next < sprite_count[prio] && count < 64; next++) {
        const sprite *o = &sprites[prio][next];
        rect box = sprite_box(o, r);
        if (box.x0 >= box.x1 || box.y0 >= box.y1) continue;
        if (layer_effect(g, 16, below, fx_on, o->flags & SPR_BLEND) != FX_BLEND) break;
        for (int i = 0; i < count && !needed; i++) needed = !apart(&box, &boxes[i]);
        if (!needed && limit < 31) needed = (o->flags & SPR_BIG ? brightest(pal, 16, 16) : brightest(pal, 16 + o->pal, 1)) > limit;
        which[count] = next;
        boxes[count++] = box;
        all.x0 = MIN(all.x0, box.x0); all.x1 = MAX(all.x1, box.x1);
        all.y0 = MIN(all.y0, box.y0); all.y1 = MAX(all.y1, box.y1);
    }
    for (int p = 3; p >= prio && !redraw; p--)          /* any sprite behind these? */
        for (int m = 0, end = p == prio ? n : sprite_count[p]; m < end && !redraw; m++) {
            rect box = sprite_box(&sprites[p][m], &all);
            if (box.x0 >= box.x1 || box.y0 >= box.y1) continue;
            for (int i = 0; i < count && !redraw; i++) redraw = !apart(&box, &boxes[i]);
        }
    /* The backgrounds behind them may have been blended or faded, but it is their own colours that count */
    if (fx_on && !redraw) redraw = layer_effect(g, 32, 0, fx_on, 0) != FX_NONE;
    for (int bg = 0, mosaic = 0; bg < 4; bg++)
        if (layers >> bg & 1 && (R16(g, REG_BGxCNT(bg)) & 3) >= (u32)prio) {
            if (layer_effect(g, 1u << bg, 63, fx_on, 0) != FX_NONE) redraw = 1;
            mosaic |= has_mosaic(g->regs, bg);
            if (mosaic) redraw = 0;                   /* that needs the room beside the picture itself */
        }
    if (!count || (!needed && !redraw)) return 0;

    int here = zone;
    zone = ZONE_ALL;
    if (redraw) {
        list_room(256);
        draw_on(PHYS(behind) - (OY * 240) * 2, 240);
        fill_part(&all, pal->raw[0]);
        for (int p = 3; p >= prio; p--)
            for (int bg = 3; bg >= 0; bg--) {
                u32 cnt = R16(g, REG_BGxCNT(bg));
                if (!(layers >> bg & 1) || (cnt & 3) != (u32)p) continue;
                for (int i = 0; i < spans; i++) {
                    rect part = { MAX(all.x0, sp[i].x0), MIN(all.x1, sp[i].x1), all.y0, all.y1 };
                    if (!(sp[i].mask >> bg & 1) || part.x0 >= part.x1) continue;
                    zone = sp[i].zone;
                    layer_mode(g, FX_NONE, layer_kind(g, bg));
                    draw_background(g, bg, &part);
                }
            }
        zone = ZONE_ALL;
    }
    list_room(256);
    draw_on(PHYS(beside) - (OY * 240) * 2, 240);
    fill_part(&all, 0);
    for (int i = 0; i < count; i++) {
        const sprite *o = &sprites[prio][which[i]];
        layer_mode(g, FX_NONE, PAL_OBJ | (o->flags & SPR_BIG ? PAL_BIG : 0));
        draw_one_sprite(o, &all);
    }
    zone = here;
    add_up(&all, redraw ? behind : fb, a, b);
    return next;
}

/* The shape of the sprites that make a window */
static u16 shape[240 * 160] ALIGNED(64);
static void draw_window(const segment *g)
{
    rect all = { win_x0, win_x1, 0, 160 };
    list_room(256);
    draw_on(PHYS(shape) - (OY * 240) * 2, 240);
    EMIT2(C_Z_IMAGE, PHYS(shape) - (OY * 240) * 2);
    EMIT2(C_PRIM_DEPTH, 0x0010);                        /* depth 0, and 16 is near enough */
    fill_part(&all, 0xFFFC);
    for (int i = 0; i < win_count; i++) {
        use_tlut(g->pal, PAL_OBJ | (win_sprites[i].flags & SPR_BIG ? PAL_BIG : 0));
        set_mode(MODE_SHAPE, 0);
        if (!i) EMIT2(C_PRIM_COLOR, 0);
        draw_one_sprite(&win_sprites[i], &all);
    }
    draw_on(PHYS(fb) - (OY * 240) * 2, 240);
    rdp_mode = MODE_NONE;                               /* (other modes use the primitive colour, too) */
    win_drawn = 1;
}

static u16 faded(const segment *g, u16 c, int fx)
{
    u32 y = MIN(16, R16(g, REG_BLDY) & 31), add = fx == FX_BRIGHT ? (31 * y) >> 4 : 0;
    u32 r = c >> 11, gr = c >> 6 & 31, b = c >> 1 & 31;
    r = ((r * (16 - y)) >> 4) + add; gr = ((gr * (16 - y)) >> 4) + add; b = ((b * (16 - y)) >> 4) + add;
    return r << 11 | gr << 6 | b << 1 | 1;
}

static void fill_lines(int y0, int y1, u16 colour)
{
    set_mode(MODE_FILL, 0);
    set_scissor(0, 0, 240, 160);
    EMIT2(C_FILL_COLOR, (u32)colour << 16 | colour);
    EMIT2(C_FILL_RECT | 239u << 14 | (y1 - 1 + OY) << 2, (y0 + OY) << 2);
}

/* Within a segment some colours can change from line to line, and how much brighter or darker it is. What does not depend on that is drawn in one go.
 * at_line(): colours and effects as they are in line y. same_until(): up to where they stay like that for what depends on these: */
enum { ON_BG = 1, ON_OBJ = 2, ON_BACK = 4, ON_FADE = 8 };
static void at_line(segment *g, int y)
{
    snapshot *p = &snaps[g->pal];
    int pos = p->pos;
    while (pos < p->last && hues[pos].line <= y) pos++;
    while (pos > p->first && hues[pos - 1].line > y) pos--;
    if (pos != p->pos) hues_to(p, pos);
    if (g->fades) g->regs[FADE] = line_fade[y];
    p->fx_mode = R16(g, REG_BLDCNT) >> 6 & 3;
    p->fx_y = MIN(16, R16(g, REG_BLDY) & 31);
    p->mix_a = MIN(16, R16(g, REG_BLDALPHA) & 31);
    p->mix_b = MIN(16, R16(g, REG_BLDALPHA) >> 8 & 31);
}
static int same_until(const segment *g, int on, int y, int y1)
{
    const snapshot *p = &snaps[g->pal];
    for (int i = p->pos; i < p->last && hues[i].line < y1; i++)
        if (hues[i].line > y && on & (hues[i].at >= 256 ? ON_OBJ : hues[i].at ? ON_BG : ON_BACK)) { y1 = hues[i].line; break; }
    if (on & ON_FADE && g->fades) for (int l = y + 1; l < y1; l++) if (line_fade[l] != line_fade[y]) return l;
    return y1;
}

/* Lines y0-y1 of a segment, over which the windows do not change. */
static void draw_block(const segment *seg, int y0, int y1)
{
    static segment copy;                                /* to put each line's fade in */
    segment *g = (segment *)seg;
    if (g->fades) { copy = *g; g = &copy; }
    u32 disp = R16(g, REG_DISPCNT), layers = disp >> 8 & mode_layers[disp & 7];
    snapshot *pal = &snaps[g->pal];
    span sp[MAX_SPANS];
    part parts[MAX_SPANS];
    int spans, prio, varies = pal->first != pal->last || g->fades;

    if (disp & 0x80) { fill_lines(y0, y1, 0xFFFF); return; }
    at_line(g, y0);
    spans = split_window(g, y0, 0, 0, 240, sp);
    u32 fx = R16(g, REG_BLDCNT) >> 6 & 3, fades = fx >= FX_BRIGHT ? R16(g, REG_BLDCNT) & 0x3F : 0;

    for (int i = 0; i < spans; i++) if (sp[i].zone && !win_drawn) draw_window(g);

    /* the backdrop */
    for (int y = y0, e; y < y1; y = e) {
        e = y1;
        if (varies) { at_line(g, y); e = same_until(g, ON_BACK | (fades & 32 ? ON_FADE : 0), y, y1); }
        if (y > y0) list_room(256);
        u16 back = pal->raw[0];
        int faded_spans = 0;
        for (int i = 0; i < spans; i++) faded_spans += layer_effect(g, 32, 0, sp[i].mask & 32, 0) >= FX_BRIGHT;
        fill_lines(y, e, faded_spans == spans ? faded(g, back, fx) : back);
        if (faded_spans && faded_spans != spans) {
            u16 c = faded(g, back, fx);
            set_mode(MODE_RECT, 0);
            EMIT2(C_SYNC_PIPE, 0);
            EMIT2(C_PRIM_COLOR, (c >> 11) * 0x21 / 4 << 24 | (c >> 6 & 31) * 0x21 / 4 << 16 | (c >> 1 & 31) * 0x21 / 4 << 8 | 0xFF);
            rdp_alpha = -1;
            for (int i = 0; i < spans; i++) if (layer_effect(g, 32, 0, sp[i].mask & 32, 0) >= FX_BRIGHT) {
                zone = sp[i].zone;
                set_mode(MODE_RECT, 0);
                EMIT2(C_FILL_RECT | sp[i].x1 << 14 | (e + OY) << 2, sp[i].x0 << 14 | (y + OY) << 2);
            }
            zone = ZONE_ALL;
        }
    }

    /* back to front */
    u32 drawn = 32;                                             /* what lies beneath: backdrop first */
    for (prio = 3; prio >= 0; prio--) {
        for (int bg = 3; bg >= -1; bg--) {
            u32 bit = bg >= 0 ? 1u << bg : 16;
            if (!(layers & bit)) continue;
            if (bg >= 0 && (R16(g, REG_BGxCNT(bg)) & 3) != (u32)prio) continue;
            if (bg < 0) {
                int any = 0;
                for (int l = y0; l < y1; l++) any |= obj_lines[prio][l];
                if (!any) continue;
            }
            int n_parts = layer_parts(sp, spans, bit, y0, y1, parts), on = (bg >= 0 ? ON_BG : ON_OBJ) | (fades & bit ? ON_FADE : 0);
            for (int i = 0; i < n_parts; i++) {
                const part *q = &parts[i];
                u32 below = 0;
                for (int k = q->first; k <= q->last; k++) below |= drawn & (sp[k].mask | 32);
                for (int y = y0, e; y < y1; y = e) {
                    rect run = q->r, *r = &run;
                    e = y1;
                    if (varies) { at_line(g, y); run.y0 = y; run.y1 = e = same_until(g, on, y, y1); }
                    zone = q->zone;
                    if (bg >= 0) {
                        u32 cnt = R16(g, REG_BGxCNT(bg));
                        int ef = layer_effect(g, bit, below, q->fx, 0), kind = layer_kind(g, bg);
                        if (has_mosaic(g->regs, bg)) draw_mosaic_layer(g, bg, ef, kind, r);
                        else if (ef != FX_BLEND || !add_background(g, bg, kind, r)) {
                            layer_mode(g, ef, kind);
                            spin_overlaps = ef != FX_BLEND;
                            draw_background(g, bg, r);
                            spin_overlaps = 1;
                        }
                    } else {
                        for (int n = 0, simple = 0; n < sprite_count[prio]; n++) {
                            const sprite *o = &sprites[prio][n];
                            if (o->y >= r->y1 || o->y + o->bh * 8 <= r->y0 || o->x >= r->x1 || o->x + o->bw * 8 <= r->x0) continue;
                            int ef = layer_effect(g, 16, below & ~16, q->fx, o->flags & SPR_BLEND);
                            if (ef != FX_BLEND) simple = 0;
                            else if (!simple) {
                                int next = add_sprites(g, prio, n, r, below & ~16, q->fx, sp + q->first, q->last - q->first + 1, layers);
                                if (next) { n = next - 1; continue; }
                                simple = 1;             /* good for all that follow until one that is not see-through */
                            }
                            layer_mode(g, ef, PAL_OBJ | (o->flags & SPR_BIG ? PAL_BIG : 0));
                            draw_one_sprite(o, r);
                        }
                    }
                }
            }
            zone = ZONE_ALL;
            drawn |= bit;
        }
    }
}

/* ------------------------------------------------------------------ windows whose ends move from line to line
 * Circles, waves and slanted edges: that is how most of Pokemon's battle transitions are made, with a DMA after every line. Line by
 * line, each of them would be a picture of its own, with all its layers. But mostly either the inside or the outside of the
 * windows is empty. Then the other one is drawn everywhere, and the empty part painted over it. If both have something in them, the
 * inside becomes a shape in the Z buffer, as for the window that sprites make. */

/* The parts of a line inside of the windows that count (which: bit 0, bit 1), from left to right */
static int inside_edges(u32 edges, int which, s16 (*to)[2])
{
    s16 r[4][2];
    int n = 0, m = 0;
    for (; which; which >>= 1, edges >>= 16) {
        int l = edges >> 8 & 0xFF, e = edges & 0xFF;
        if (!(which & 1) || l == e) continue;
        if (l > e) { r[n][0] = 0; r[n++][1] = e; e = 240; }
        if (l < 240) { r[n][0] = l; r[n++][1] = MIN(e, 240); }
    }
    for (int i = 1; i < n; i++)
        for (int k = i; k && r[k][0] < r[k - 1][0]; k--) {
            int a = r[k][0], b = r[k][1];
            r[k][0] = r[k - 1][0]; r[k][1] = r[k - 1][1];
            r[k - 1][0] = a; r[k - 1][1] = b;
        }
    for (int i = 0; i < n; i++) {
        if (r[i][0] >= r[i][1]) continue;
        if (m && r[i][0] <= to[m - 1][1]) to[m - 1][1] = MAX(to[m - 1][1], r[i][1]);
        else { to[m][0] = r[i][0]; to[m++][1] = r[i][1]; }
    }
    return m;
}
/* Rectangles in the primitive colour, inside or outside of these windows */
static void paint_edges(int y0, int y1, int which, int outside)
{
    list_room(160 * 5 * 8 + 256);
    for (int y = y0, e; y < y1; y = e) {
        s16 r[5][2];
        int n = inside_edges(line_edges[y], which, r);
        for (e = y + 1; e < y1 && line_edges[e] == line_edges[y]; e++) {}
        u32 top = (y + OY) << 2, bottom = (e + OY) << 2;
        if (outside) {
            int x = 0;
            for (int i = 0; i < n; i++) {
                if (r[i][0] > x) EMIT2(C_FILL_RECT | (u32)r[i][0] << 14 | bottom, (u32)x << 14 | top);
                x = r[i][1];
            }
            if (x < 240) EMIT2(C_FILL_RECT | 240u << 14 | bottom, (u32)x << 14 | top);
        } else for (int i = 0; i < n; i++) EMIT2(C_FILL_RECT | (u32)r[i][1] << 14 | bottom, (u32)r[i][0] << 14 | top);
    }
}
#define SET16(s, r, v) (((u16 *)(s)->regs)[(r) ^ 1] = (v))
static void draw_edges(const segment *g, int y0, int y1)
{
    u32 disp = R16(g, REG_DISPCNT), on = disp >> 13, layers = disp >> 8 & mode_layers[disp & 7];
    u32 in = R16(g, REG_WININ) & 0x3F, in1 = R16(g, REG_WININ) >> 8 & 0x3F, out = R16(g, REG_WINOUT) & 0x3F, by_sprites = R16(g, REG_WINOUT) >> 8 & 0x3F;
    int which = (on & 1 && in_window_y(y0, R16(g, REG_WIN0V) >> 8, R16(g, REG_WIN0V) & 0xFF)) |
                (on & 2 && in_window_y(y0, R16(g, REG_WIN1V) >> 8, R16(g, REG_WIN1V) & 0xFF)) << 1;
    segment one = *g;
    one.edges = 0;
    if (which == 2) in = in1;
    if (!which || disp & 0x80) { draw_block(&one, y0, y1); return; }
    if ((which == 3 && in != in1) || (on & 4 && disp & 0x1000 && win_x0 < win_x1 && by_sprites != out)) {
        for (int y = y0, e; y < y1; y = e) {            /* three kinds of places: line by line after all */
            for (e = y + 1; e < y1 && line_edges[e] == line_edges[y]; e++) {}
            one.regs[EDGES] = line_edges[y];
            draw_block(&one, y, e);
        }
        return;
    }
    /* one with a window that is never there, so that what counts is WINOUT */
    SET16(&one, REG_DISPCNT, (disp & ~0xE000) | 0x2000);
    SET16(&one, REG_WIN0V, 0xFFFF);
    if (in == out || !(in & layers) || !(out & layers)) {
        int empty = in == out ? 0 : in & layers ? out : in, outside = (in & layers) != 0;
        SET16(&one, REG_WINOUT, outside ? in : out);
        draw_block(&one, y0, y1);
        if (in == out) return;
        u32 fx = layer_effect(g, 32, 0, empty & 32, 0);
        u16 c = fx >= FX_BRIGHT ? faded(g, snaps[g->pal].raw[0], fx) : snaps[g->pal].raw[0];
        set_mode(MODE_RECT, 0);
        set_scissor(0, 0, 240, 160);
        EMIT2(C_SYNC_PIPE, 0);
        EMIT2(C_PRIM_COLOR, (c >> 11) * 0x21 / 4 << 24 | (c >> 6 & 31) * 0x21 / 4 << 16 | (c >> 1 & 31) * 0x21 / 4 << 8 | 0xFF);
        paint_edges(y0, y1, which, outside);
        rdp_alpha = -1;                                 /* the blender's weight is in the same register */
        return;
    }
    rect all = { 0, 240, y0, y1 };
    int drawn = win_drawn;
    list_room(256);
    draw_on(PHYS(shape) - (OY * 240) * 2, 240);
    EMIT2(C_Z_IMAGE, PHYS(shape) - (OY * 240) * 2);
    EMIT2(C_PRIM_DEPTH, 0x0010);
    fill_part(&all, 0xFFFC);
    set_mode(MODE_RECT, 0);
    EMIT2(C_PRIM_COLOR, 0);
    paint_edges(y0, y1, which, 0);
    draw_on(PHYS(fb) - (OY * 240) * 2, 240);
    rdp_mode = MODE_NONE;
    SET16(&one, REG_WINOUT, out | in << 8);
    win_drawn = edges_drawn = 1;
    draw_block(&one, y0, y1);
    edges_drawn = 0;
    win_drawn = drawn;
}

/* ------------------------------------------------------------------ can the RDP draw lines with these settings? */
/* Reasons that hold for every line. */
static int always_software(const segment *g)
{
    u32 disp = R16(g, REG_DISPCNT), layers = disp >> 8 & mode_layers[disp & 7], mode = disp & 7, why = 0;
    if (disp & 0x80) return 0;
    if (mode >= 3) why = 1;                                     /* bitmap */
    else if (mode >= 1 && layers & (mode == 1 ? 4 : 12)) {              /* rotated layers: not with mosaic */
        turned_asked |= 1;                                      /* memory for them, from the next picture on */
        if (!turned || (R16(g, REG_MOSAIC) & 0xFF && ((R16(g, REG_BG2CNT) | (mode == 2 ? R16(g, REG_BG3CNT) : 0)) & 0x40))) why = 2;
    }
    gfx_why |= why;
    return why != 0;
}

/* ------------------------------------------------------------------ sprites from OAM */
static u32 sprite_key(void)                             /* registers that change how OAM is read */
{
    return (read_ioreg(REG_DISPCNT) & 0x47) | (read_ioreg(REG_MOSAIC) & 0xFF00 ? 0x100 : 0);
}
static void read_sprites(u32 key)
{
    const u32 *oam = (const u32 *)oam_ram;
    int bitmap = (key & 7) >= 3;
    obj_1d = key >> 6 & 1;
    sprites_key = key;
    memset(sprite_count, 0, sizeof sprite_count);
    memset(obj_lines, 0, sizeof obj_lines);
    memset(obj_soft, 0, sizeof obj_soft);
    obj_any_soft = 0;
    win_count = win_drawn = win_x1 = 0;
    win_x0 = 240;
    for (int n = 127; n >= 0; n--) {
        u32 a01 = oam[n * 2], a0 = a01 & 0xFFFF, a1 = a01 >> 16;
        if ((a0 & 0x300) == 0x200) continue;
        u32 shape = a0 >> 14, mode = a0 >> 10 & 3;
        if (shape == 3 || mode == 3) continue;
        u32 a2 = oam[n * 2 + 1] & 0xFFFF;
        if (bitmap && !(a2 & 0x200)) continue;
        const u8 *dim = obj_dim[shape][a1 >> 14];
        int w = dim[0] * 8, h = dim[1] * 8, y = a0 & 0xFF, x = (s32)(a1 << 23) >> 23;
        if (y > 160) y -= 256;
        int dbl = a0 & 0x200 ? 2 : 1;
        if (y >= 160 || y + h * dbl <= 0 || x >= 240 || x + w * dbl <= 0) continue;
        int soft = a0 & 0x1000 && key & 0x100;
        int plain = !(a0 & 0x100), turned = 0;
        if (!plain) {
            const u32 *m = oam + (a1 >> 9 & 31) * 8;    /* the four numbers sit in the top half of every other word */
            if ((m[1] >> 16) == 0x100 && !(m[3] >> 16) && !(m[5] >> 16) && (m[7] >> 16) == 0x100) {
                if (dbl == 2) { x += w / 2; y += h / 2; dbl = 1; }
            } else {
                int k = a1 >> 9 & 31;
                turned = 1;
                for (int i = 0; i < 4; i++) matrices[k][i] = m[i * 2 + 1] >> 16;
            }
        }
        int y0 = MAX(y, 0), y1 = MIN(y + h * dbl, 160), prio = a2 >> 10 & 3;
        if (soft) { obj_any_soft = 1; for (int l = y0; l < y1; l++) obj_soft[l] = 1; if (mode == 2) continue; }
        if (mode != 2) for (int l = y0; l < y1; l++) obj_lines[prio][l] = 1;
        if (soft || y0 >= y1) continue;
        sprite *o = mode == 2 ? &win_sprites[win_count++] : &sprites[prio][sprite_count[prio]++];
        if (mode == 2) {
            win_x0 = MIN(win_x0, MAX(x, 0));
            win_x1 = MAX(win_x1, MIN(x + w * dbl, 240));
        }
        o->x = x; o->y = y; o->w = dim[0]; o->h = dim[1]; o->bw = o->w * dbl; o->bh = o->h * dbl; o->matrix = a1 >> 9 & 31;
        o->tile = a0 & 0x2000 && !obj_1d ? a2 & 0x3FE : a2 & 0x3FF;
        o->pal = a2 >> 12;
        o->flags = (a0 & 0x2000 ? SPR_BIG : 0) | (mode == 1 ? SPR_BLEND : 0) | (turned ? SPR_TURN : 0);
        if (plain) o->flags |= (a1 >> 12 & 1 ? SPR_HFLIP : 0) | (a1 >> 13 & 1 ? SPR_VFLIP : 0);
    }
}

/* ------------------------------------------------------------------ the RDP and the RSP */
#define DPC_CURRENT IO(0xA4100008)
#define DP_BUSY     0x160                               /* pipe, command buffer and DMA */
#define DPC_CLOCK   IO(0xA4100010)
#define DPC_PIPE    IO(0xA4100018)                      /* clocks from the first command to the full sync */
#define DPC_TMEM    IO(0xA410001C)

#define SP_DMEM(o)  IO(0xA4000000 + (o))
#define SP_IMEM(o)  IO(0xA4001000 + (o))
#define SP_STATUS_  IO(0xA4040010)
#define SP_DMA_BUSY IO(0xA4040018)
#define SP_PC_      IO(0xA4080000)
#define SP_MEM_     IO(0xA4040000)
#define SP_DRAM_    IO(0xA4040004)
#define SP_RD_LEN_  IO(0xA4040008)
extern const u32 rsp_code[], rsp_code_end[], ground_code[], ground_code_end[], ground_tables[];

static void rsp_init(void)
{
    /* halt; clear broke, interrupt, single step and all signals. Interrupt on break is on, but masked: some
     * emulators only report a program as finished with it */
    SP_STATUS_ = 0x00AAAB2E;
    while (!(SP_STATUS_ & 1) || SP_DMA_BUSY & 1) {}
    for (u32 i = 0; i < (u32)(rsp_code_end - rsp_code); i++) SP_IMEM(i * 4) = rsp_code[i];
    for (u32 i = 0; i < 0x1000; i += 4) SP_DMEM(i) = 0;
    dcache_wbinv(ground_cover, sizeof ground_cover);
}

/* If the RDP or the RSP stops, it does not come back before the console is switched off. From then on the CPU draws everything:
 * slowly, but well enough to save the game. The player shows gfx_trouble. */
char gfx_trouble[3][32];
static int stopped;
static int rdp_finishing;                               /* a full sync has been sent, its interrupt not seen yet */
static int copying;                                     /* the RSP may not have finished copying video memory yet */
static void list_reset(void)
{
    lp = list_sent = list_synced = list;
    rdp_started = rdp_finishing = copying = 0;
    commands_open();
}
static void chip_stopped(void)
{
    if (stopped) return;
    snprintf(gfx_trouble[0], sizeof gfx_trouble[0], "DP %08x %08x %08x", DPC_STATUS, DPC_CURRENT, DPC_END);
    snprintf(gfx_trouble[1], sizeof gfx_trouble[1], "SP %04x pc %03x MI %02x %05x", SP_STATUS_ & 0xFFFF, SP_PC_ & 0xFFF, MI_INTR & 0x3F, (u32)lp - (u32)list);
    snprintf(gfx_trouble[2], sizeof gfx_trouble[2], "frame %d list %08x", frame_counter, PHYS(list));
    printf("RULE: the graphics chip stopped: %s | %s | %s\n", gfx_trouble[0], gfx_trouble[1], gfx_trouble[2]);     /* (only in debug builds) */
    stopped = 1;
    gfx_enabled = 0;
    reg[OAM_UPDATED] = 1;
    list_reset();
}

static void rsp_wait(void)
{
    u32 t0 = ticks();
    while (!(SP_STATUS_ & 1))
        if (ticks() - t0 > tick_hz / 2) { chip_stopped(); return; }
}

struct gfx_times gfx_times;
static u32 rdp_since;
u32 rdp_clock_hz(void)                                  /* 62.5 MHz on a Nintendo 64, 93.75 on an Analogue 3D */
{
    static u32 hz;
    if (!hz) {
        u32 t0 = ticks(), c0 = DPC_CLOCK;
        while (ticks() - t0 < tick_hz / 500) {}
        hz = (DPC_CLOCK - c0 & 0xFFFFFF) * 500;
        if (hz < 10000000) hz = 62500000;
    }
    return hz;
}

/* The RSP takes a copy of these pieces of video memory first. */
static u32 copy_wanted;
static void copy_wait(void)
{
    if (!copying) return;
    u32 t0 = ticks();
    while (!(SP_STATUS_ & 0x81))                        /* signal 0, or halted */
        if (ticks() - t0 > tick_hz / 2) { rsp_wait(); break; }
    gfx_times.wait_early += ticks() - t0;
    copying = 0;
}

/* There are lines of rotated layers: the other program goes first, which loads rsp.S again when it has done them */
static void ground_first(u32 lines, u32 more)
{
#ifdef DEBUG_LOG
    if (lines > 160 || more > 160) printf("RULE: %d and %d lines\n", lines, more);
#endif
    dcache_wb(turned_sent[0], lines * 16);
    dcache_wb(turned_sent[1], more * 16);
    SP_DMEM(0xB0) = PHYS(turned_sent[0]);
    SP_DMEM(0xB4) = lines;
    SP_DMEM(0xB8) = PHYS(turned_sent[1]);
    SP_DMEM(0xBC) = more;
    SP_DMEM(0xC0) = PHYS(turned[turned_now]);
    SP_DMEM(0xC4) = PHYS(ground_tables);
    SP_DMEM(0xC8) = PHYS(rsp_code);
    SP_DMEM(0xD0) = PHYS(ground_cover);
    turned_sent[0] += lines;
    turned_sent[1] += more;
    SP_MEM_ = 0x1000;
    SP_DRAM_ = PHYS(ground_code);
    SP_RD_LEN_ = (u32)ground_code_end - (u32)ground_code - 1;
    while (SP_DMA_BUSY & 1) {}
}

/* The RSP has mostly nothing to do while the lines of a picture are recorded, as the RDP is still at the picture before. So it gets the lines of a race
 * track in the meantime, and the RDP can begin sooner when the picture is complete. Only as many as it can surely do until then (38 us for a line of one layer
 * on a Nintendo 64), and only if what they show is as it was when the last copy of video memory was made. y: so many lines are recorded. */
static u32 turned_parts;                                /* what the lines that wait show: a bit for each 16 KB of video memory */
static int rsp_knows;                                   /* where everything is */
static void ground_ahead(u32 y)
{
    static const u32 no_jobs[4] ALIGNED(16);
    u32 lines = turned_end[0] - turned_sent[0], more = turned_end[1] - turned_sent[1], most = y < 160 ? (160 - y) * 3 / 2 : 0;
    if (lines + more < 24 || most < 24 || !rsp_knows || stopped || !(SP_STATUS_ & 1) || (reg[VRAM_DIRTY] | copy_wanted) & turned_parts) return;
    if (lines + more > most) {
        if (lines && more && lines != more) return;     /* a line of both layers belongs together: see GROUND_COVERS */
        if (lines && more) lines = more = most / 2;
        else if (lines) lines = most;
        else more = most;
    } else turned_parts = 0;
    ground_first(lines, more);
    SP_DMEM(0) = PHYS(no_jobs);
    SP_DMEM(0x48) = 0;
    copying = 0;
    SP_PC_ = 0;
    SP_STATUS_ = 0x20D;
}

void gfx_kick(void)
{
    if (stopped) { list_reset(); return; }
    if (use_rsp) {
        commands_close();
        if (lp == list_sent) { commands_open(); return; }
        EMIT2(0, 0);                                    /* end of the jobs */
    } else if (lp == list_sent) return;
#ifdef DEBUG_LOG
    if ((u32)lp - (u32)list + LIST_SPARE / 2 > list_bytes) printf("RULE: the list is too long: %x of %x, frame %d\n", (u32)lp - (u32)list, list_bytes, frame_counter);
#endif
    dcache_wb(list_sent, (u32)lp - (u32)list_sent);
    if (use_rsp) rsp_wait();                            /* still at the jobs before these? */
    if (stopped) return;
    if (!rdp_started) {
        u32 t0 = ticks();
        while (DPC_STATUS & 0x600)                      /* a start or end still waiting to be taken */
            if (ticks() - t0 > tick_hz / 2) { chip_stopped(); return; }
        DPC_STATUS = 0x2D5;                             /* commands from memory, not frozen, no flush; counters to 0 */
        SP_DMEM(0x44) = 0;
        if (use_rsp) {
            SP_DMEM(0x04) = PHYS(vram_copy);
            SP_DMEM(0x4C) = PHYS(vram);
            SP_DMEM(0x08) = SP_DMEM(0x14) = PHYS(list) + JOB_BYTES;
            SP_DMEM(0x0C) = PHYS(list) + LIST_BYTES;
            SP_DMEM(0x10) = 1;
            SP_DMEM(0x18) = PHYS(strips);
            rsp_knows = 1;
        } else DPC_START = PHYS(list_sent);
        rdp_started = 1;
        rdp_since = ticks();
    } else if (list_sent == list_synced) rdp_since = ticks();               /* it has had nothing to do until now */
    if (use_rsp) {
        SP_DMEM(0) = PHYS(list_sent);
        SP_DMEM(0x48) = copy_wanted;
        copying = copy_wanted != 0;
        copy_wanted = 0;
        u32 lines = turned_end[0] - turned_sent[0], more = turned_end[1] - turned_sent[1];
        if (lines | more) ground_first(lines, more);
        turned_parts = 0;
        SP_PC_ = 0;
        SP_STATUS_ = 0x20D;                             /* go: clear halt, broke, interrupt, signal 0 */
    } else DPC_END = PHYS(lp);
    gfx_list_bytes += (u32)lp - (u32)list_sent;
    list_sent = lp;
    if (use_rsp) commands_open();
}

/* Clears the RDP's interrupt. NEVER while it draws: the RDP of the Analogue 3D can stop for good then. (Seen on the console.
 * libdragon does the same in one place, see finding 13 in docs/LIBDRAGON_FINDINGS.md of stephen-moskal/n64-analogue3d-engine.)
 * So only after a full sync, and it must have arrived before the RDP gets anything new. */
static void rdp_interrupt_clear(void)
{
    u32 t0 = ticks();
    while (DPC_STATUS & DP_BUSY && ticks() - t0 < tick_hz / 5000) {}
    MI_MODE = 0x800;
    while (MI_INTR & INTR_DP && ticks() - t0 < tick_hz / 2500) {}
    MI_MASK = 0x800;                                    /* the next one is noted in video_irq.drawn */
}

/* Ask for an interrupt once everything before this is in memory. */
static void list_end(void)
{
    if (rdp_finishing) return;
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_SYNC_FULL, 0);
    rdp_finishing = 1;
}
static void gfx_finish(void)
{
    if (!rdp_started || rdp_finishing) return;
    list_end();
    gfx_kick();
}

int gfx_drawn;
void gfx_wait(void)
{
    if (stopped || list_sent == list_synced) return;    /* nothing new since the last time */
    gfx_finish();
    u32 t0 = ticks();
    while (!(MI_INTR & INTR_DP))
        if (ticks() - t0 > tick_hz / 2) { chip_stopped(); return; }
    gfx_times.wait_early += ticks() - t0;
    rdp_interrupt_clear();
    rdp_finishing = 0;
    copying = 0;
    gfx_times.busy += (MI_MASK & INTR_DP ? ticks() : video_irq.drawn) - rdp_since;      /* not noted yet: it is just done */
    list_synced = list_sent;
    gfx_drawn = 1;
    gfx_drawn_no++;
}

/* Is the last picture complete? The CPU does not wait here. */
int gfx_finished(void)
{
    if (list_sent == list_synced) return 1;
    if (!rdp_finishing || !(MI_INTR & INTR_DP)) return 0;
    gfx_wait();
    return 1;
}

static void list_begin(void)
{
    rdp_mode = MODE_NONE;
    rdp_has.owner = 0;
    rdp_scissor[0] = 0;
    EMIT2(C_SYNC_PIPE, 0);
    EMIT2(C_COLOR_IMAGE | FMT_RGBA << 21 | 2u << 19 | 239, PHYS(fb) - (OY * 240) * 2);
    EMIT2(C_BLEND_COLOR, 1);                            /* alpha 0 = see-through */
    for (u32 i = 0; i < 8; i++) EMIT2(C_TILE_SIZE, i << 24 | 15u << 14 | 1023u);
    if (use_rsp) {                                      /* the RSP's descriptors: loading, a layer's strip, a sprite's */
        EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19, 6u << 24);
        EMIT2(C_SET_TILE | FMT_CI << 21 | 1u << 19 | 32u << 9, 7u << 24 | 8u << 14 | 8u << 4);
        EMIT2(C_SET_TILE | FMT_CI << 21 | 1u << 19 | 8u << 9, 3u << 24 | 8u << 14 | 6u << 4);
    }
    draw_forget();
    tmem_forget();
    job_forget();
    loads_big = 0;
}

/* The memory of the lists and of gfx_behind, for something else as long as nothing is drawn. Returns how much there is of the first. */
u32 gfx_lend(void)
{
    gfx_wait();
    return LIST_BYTES;
}
void gfx_given_back(void)
{
    dcache_wbinv(gfx_list, LIST_BYTES);
    dcache_wbinv(gfx_behind, sizeof gfx_behind);
    list_reset();
}

/* The first commands of a picture: now the last one has to be finished. */
static void picture_begin(void)
{
    u32 early = gfx_times.wait_early;
    gfx_wait();
    gfx_times.wait_end += gfx_times.wait_early - early;
    gfx_times.wait_early = early;
    if (rdp_started) {
        gfx_times.pictures++;
        gfx_times.rdp += DPC_PIPE & 0xFFFFFF;
        gfx_times.tmem += DPC_TMEM & 0xFFFFFF;
        if (use_rsp) gfx_times.rsp += SP_DMEM(0x44) & 0xFFFFFF;
    }
    new_picture = 0;
    fb = lines_fb;
    list_reset();
    pictures_used = 0;
    spin_maps[0].used = spin_maps[1].used = 0;
}

static void draw_lines(const segment *g, int y0, int y1)
{
    if (g->edges) draw_edges(g, y0, y1);
    else draw_block(g, y0, y1);
}
/* Each line is brighter or darker than the next (the leaders' battle transitions end like that). If it concerns the whole picture, that is drawn as
 * it is, with a white or black veil over each line. At most one step (of 32) off. */
static void draw_fades(const segment *g, int y0, int y1)
{
    u32 disp = R16(g, REG_DISPCNT), cnt = R16(g, REG_BLDCNT), layers = disp >> 8 & mode_layers[disp & 7], on = disp >> 13;
    segment one = *g;
    int veil = !(disp & 0x80);
#define CONCERNS(what) (veil &= ((what) & 32) && !((((what) & layers) | 32) & ~cnt))
    if (!on) CONCERNS(0x3F);
    else {
        u32 in = R16(g, REG_WININ), out = R16(g, REG_WINOUT), h = R16(g, REG_WIN0H);
        int first = on & 1 && in_window_y(y0, R16(g, REG_WIN0V) >> 8, R16(g, REG_WIN0V) & 0xFF);
        if (first) CONCERNS(in);
        if (!first || g->edges || h >> 8 || h < 240) {  /* the first window is not everywhere */
            if (on & 2 && in_window_y(y0, R16(g, REG_WIN1V) >> 8, R16(g, REG_WIN1V) & 0xFF)) CONCERNS(in >> 8);
            if (on & 4 && disp & 0x1000) CONCERNS(out >> 8);
            CONCERNS(out);
        }
    }
    one.fades = 0;
    if ((cnt >> 6 & 3) < 2) { draw_lines(&one, y0, y1); return; }
    if (veil && layers & 16 && cnt >> 8 & 0x3F)         /* see-through ones that are mixed with something stay as bright as they are */
        for (int p = 0; p < 4; p++) for (int i = 0; i < sprite_count[p]; i++) if (sprites[p][i].flags & SPR_BLEND) veil = 0;
    if (!veil && !g->edges) { draw_block(g, y0, y1); return; }
    if (veil) {
        SET16(&one, REG_BLDCNT, cnt & ~0xC0);
        draw_lines(&one, y0, y1);
        zone = ZONE_ALL;
        set_scissor(0, 0, 240, 160);
        list_room(160 * 48 + 256);
    }
    for (int y = y0, e; y < y1; y = e) {
        for (e = y + 1; e < y1 && line_fade[e] == line_fade[y]; e++) {}
        if (!veil) {
            one.regs[FADE] = line_fade[y];
            draw_lines(&one, y, e);
            continue;
        }
        one.regs[FADE] = line_fade[y];
        u32 much = MIN(16, R16(&one, REG_BLDY) & 31), c = (cnt >> 6 & 3) == 2 ? 0xF8F8F800 : 0x09090900;            /* so that most dots are exact */
        if (!much) continue;
        set_mode(much == 16 ? MODE_RECT : MODE_VEIL, 0);
        EMIT2(C_SYNC_PIPE, 0);
        EMIT2(C_PRIM_COLOR, much == 16 ? (c >> 31 ? 0xFFFFFFFF : 0x000000FF) : c | much * 16);
        EMIT2(C_FILL_RECT | 240u << 14 | (e + OY) << 2, (y + OY) << 2);
        rdp_alpha = -1;
    }
}
/* Everything recorded so far goes off. last: that completes the picture */
/* ------------------------------------------------------------------ the screen: scan lines, or an old TV
 * The finished picture is drawn once more, into another one that has as many lines as the TV shows of it. Every second line is darker: by a
 * third, or, as on an old TV, more where the picture is dark than where it is bright. Between two lines of the GBA the RDP mixes them, as the
 * video chip does otherwise. One texture rectangle for each line. */
static int screen_look, screen_lines;
static u16 *screens[4], *screen_now;                    /* like the player's four pictures, see video_back() */
#define SCREEN_BYTES ((240 * 214 * 2 + 63) & ~63)
#define SCREEN_PAGES 10
#define PLAYERS_BYTES ((240 * 161 * 2 + 63) & ~63)
extern u8 video_frames[];

static void draw_screen(void)
{
    static const u32 one = C_COMBINE | (8u << 20 | 31u << 15 | 7u << 12 | 7u << 9);
    static const u32 two = 8u << 28 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 6u << 9 | 7u << 6 | 7u << 3 | 6u;
    int lines = screen_lines;
    list_room(1024);
    draw_on(PHYS(screen_now) - (OY * 240) * 2, 240);
    rdp_scissor[0] = 0;
    EMIT2(C_SCISSOR | OY << 2, 240u << 14 | (lines + OY) << 2);
    EMIT2(C_OTHER_MODES | 0xCF0 | 1u << 13, 0x200);     /* one cycle, between two texels a mixture */
    EMIT2(one | 1u << 5 | 3u, two | 8u << 24);          /* texel * primitive colour */
    EMIT2(C_ENV_COLOR, 0x14141400);
    EMIT2(C_SYNC_TILE, 0);
    EMIT2(C_SET_TILE | FMT_RGBA << 21 | 2u << 19 | 60u << 9, 4u << 24);
    EMIT2(C_TEX_IMAGE | FMT_RGBA << 21 | 2u << 19 | 239, PHYS(fb));
    for (int i = 0; i < lines; ) {
        /* where a line is in the picture, in 32nds. Eight of the picture's lines fit into the texture memory */
#define AT(i) MAX(0, ((2 * (i) + 1) * 160 * 16 / lines) - 16)
        int first = AT(i) >> 5, last = MIN(first + 7, 159), end = i;
        while (end < lines && ((AT(end) + 31) >> 5) <= first + 7) end++;
        list_room(12 * 16 + 64);
        EMIT2(C_SYNC_LOAD, 0);
        EMIT2(C_LOAD_TILE | first << 2, 4u << 24 | 239u << 14 | last << 2);
        for (int dark = 0; dark < 2; dark++) {
            EMIT2(C_SYNC_PIPE, 0);
            if (screen_look == 2) EMIT2(one | 1u << 5 | (dark ? 1u : 3u), two | (dark ? 5u : 8u) << 24);     /* (texel - 0.08) * texel */
            EMIT2(C_PRIM_COLOR, dark ? 0xA0A0A0FF : 0xFFFFFFFF);
            for (int y = i + ((i ^ dark) & 1); y < end; y += 2) {
                EMIT2(C_TEXRECT | 240u << 14 | (y + 1 + OY) << 2, 4u << 24 | (y + OY) << 2);
                EMIT2(AT(y), 1u << 26 | 1u << 10);
            }
        }
        i = end;
    }
    rdp_mode = MODE_NONE;
}
int gfx_screen(int look, int lines)
{
    if (look && !screens[1]) {                          /* the first one is where two of the player's pictures are, which are not needed then */
        u8 *more = gamepak_take(SCREEN_PAGES);
        if (!more) look = 0;
        else for (int i = 0; i < 4; i++) screens[i] = (u16 *)(i ? more + (i - 1) * SCREEN_BYTES : video_frames + 2 * PLAYERS_BYTES);
        for (int i = 1; i < 4 && more; i++) {
            memset(screens[i], 0, SCREEN_BYTES);
            dcache_wbinv(screens[i], SCREEN_BYTES);
        }
    }
    screen_look = gfx_enabled ? look : 0;
    screen_lines = lines;
    return screen_look != 0;
}
static void screen_next(void)
{
    u32 next = video_irq.next, on = video_irq.origin;   /* in this order, as in video_back() */
    u32 low = PHYS(video_frames), high = low + 4 * PLAYERS_BYTES;
    int i = PHYS(screens[0]) != on && on >= low && on < high;       /* one of the player's own is still on the screen */
    while (PHYS(screens[i]) == next || PHYS(screens[i]) == on || screens[i] == screen_now) i++;
    screen_now = screens[i];
}
u16 *gfx_result(void) { return screen_look ? screen_now : lines_fb; }
u16 *gfx_plain(void) { return lines_fb; }

static void flush(int last)
{
    int more = last && screen_look;
    if (!seg_count && !more) { if (last && !new_picture) gfx_finish(); return; }
    if (new_picture) picture_begin();
    for (int i = 0; i < seg_count; i++)
        for (int bg = 2; segs[i].spun && bg < 4; bg++)
            if (segs[i].spun >> (bg - 2) & 1 && segs[i].y1 - segs[i].y0 < 5) spin_undo(&segs[i], bg, segs[i].y1 - segs[i].y0);
    dcache_flush_all();                                 /* the RSP and the RDP read from memory, not from the cache */
    if (seg_count && use_rsp && reg[VRAM_DIRTY]) {      /* only the RSP reads the copy, and it is done with the lines further up when it is started again */
        copy_wanted |= reg[VRAM_DIRTY];
        spin_maps[0].stale |= reg[VRAM_DIRTY];
        spin_maps[1].stale |= reg[VRAM_DIRTY];
        reg[VRAM_DIRTY] = 0;
    }
    if (rdp_finishing) gfx_wait();                      /* one interrupt at a time */
    if (!rdp_started && list_sent == list) list_begin();
    else job_forget();
    tmem_forget();
    win_drawn = 0;
    for (int i = 0; i < seg_count; i++) {
        segment *g = &segs[i];
        int y = g->y0, y1 = g->y1;
        while (y < y1) {                                /* cut where a window begins or ends */
            u32 on = R16(g, REG_DISPCNT) >> 13 & 3;
            int a = 0, b = 0, e = y + 1;
            if (on & 1) a = in_window_y(y, R16(g, REG_WIN0V) >> 8, R16(g, REG_WIN0V) & 0xFF);
            if (on & 2) b = in_window_y(y, R16(g, REG_WIN1V) >> 8, R16(g, REG_WIN1V) & 0xFF);
            if (!on) e = y1;
            for (; e < y1; e++) {
                if (on & 1 && a != in_window_y(e, R16(g, REG_WIN0V) >> 8, R16(g, REG_WIN0V) & 0xFF)) break;
                if (on & 2 && b != in_window_y(e, R16(g, REG_WIN1V) >> 8, R16(g, REG_WIN1V) & 0xFF)) break;
            }
            if (g->fades) draw_fades(g, y, e);
            else draw_lines(g, y, e);
            y = e;
        }
    }
    seg_count = 0;
    hues_end();
    memset(tile_ranges, 0, sizeof tile_ranges);
    if (more) draw_screen();
    if (last) list_end();
    gfx_kick();
}
void gfx_flush(void) { flush(0); }

/* ------------------------------------------------------------------ the core's side */
int gfx_skip;

void gfx_init(void)
{
    MI_MODE = 0x800;
    MI_MASK = 0x800;
    use_rsp = gfx_rsp;
    rdp_clock_hz();
    if (use_rsp) { rsp_init(); list_bytes = JOB_BYTES; }
    lp = list_sent = list_synced = list;
    commands_open();
    list_sent = list;
    reg[PAL_UPDATED] = 1;
    reg[VRAM_DIRTY] = 0x3F;
}

/* A new picture begins. The last one may not be finished. */
void gfx_frame(u16 *frame)
{
    lines_fb = frame;
    new_picture = 1;
    line_scroll = scroll_tables[line_scroll == scroll_tables[0]];
    turned_now ^= 1;
    if (turned_asked == 1) {
        turned = (void *)gamepak_take(TURNED_PAGES);
        turned_asked = 2;
    }
    if (turned) for (int i = 0; i < 2; i++) turned_sent[i] = turned_end[i] = (turned_job *)(turned + 2) + turned_now * 320 + i * 160;
    for (int i = 0; i < 2; i++) if ((spin_asked >> i & 5) == 1) {
        spin_maps[i].dots = gamepak_take(SPIN_PAGES);
        spin_maps[i].key = ~0u;
        spin_asked |= 4u << i;
    }
    seg_count = 0;
    hues_end();
    memset(tile_ranges, 0, sizeof tile_ranges);
    cur_valid = 0;
    if (screen_look) screen_next();
}

static void take_palette(void)
{
    reg[PAL_UPDATED] = reg[PAL_NOTES] = 0;
    if (seg_count && (snap_now + 1) % PAL_SNAPSHOTS == segs[0].pal) gfx_flush();       /* the recorded lines need all the others */
    snapshot *p = &snaps[snap_now];
    snap_now = (snap_now + 1) % PAL_SNAPSHOTS;
    const snapshot *last = p;
    p = &snaps[snap_now];
    /* Many games write all of their colours for each picture, and most are as they were: what has been made from those still fits */
    u32 differ = 0;
    u32 *to = (u32 *)p->raw;
    const u32 *from = (const u32 *)palette_ram_converted, *was = (const u32 *)last->raw;
    for (u32 bit = 1; bit; bit <<= 1) {
        u32 other = 0;
        for (int i = 0; i < 2; i++, from += 4, was += 4, to += 4) {
            u32 a = from[0], b = from[1], c = from[2], d = from[3];
            to[0] = a; to[1] = b; to[2] = c; to[3] = d;
            other |= (a ^ was[0]) | (b ^ was[1]) | (c ^ was[2]) | (d ^ was[3]);
        }
        if (other) differ |= bit;
    }
    p->differ = last->differ | differ;
    for (int half = 0; half < 2; half++) {
        u32 mine = 0xFFFFu << half * 16, all = p->differ & mine, same = last->first == last->last && last->serial[half];
        p->serial[half] = same && !(differ & mine) ? last->serial[half] : ++snap_serial;
        p->base[half] = last->base[half];
        if (!same || __builtin_popcount(all) > 8) {
            p->base[half] = p->serial[half];
            p->differ &= ~mine;
        }
    }
    p->first = p->last = p->pos = hue_count;
    memset(p->top, 255, sizeof p->top);
}
/* Only a few colours have changed since the last line: reg[PAL_NOTE] says which, see PAL_NOTED() in cpu.h. 0: it has to be a new snapshot */
static int take_hues(u32 y)
{
    u32 n = reg[PAL_NOTES];
    if (!n || n > PAL_NOTE_ROOM || !seg_count || !cur_valid || cur_soft || obj_any_soft || gfx_check || hue_count + n * 2 > MAX_HUES) return 0;
    const segment *g = &segs[seg_count - 1];
    if (g->y1 != y || g->edges) return 0;
    for (u32 i = 0; i < n; i++) {
        u32 at = reg[PAL_NOTE + i], k = at >> 1 & 511;
        for (u32 wide = at >> 15; ; wide--, k++) {
            hues[hue_count++] = (hue){ y, k, palette_ram_converted[k] };
            if (!wide) break;
        }
    }
    snaps[snap_now].last = hue_count;
    reg[PAL_UPDATED] = reg[PAL_NOTES] = 0;
    return 1;
}

static void one_software_line(u32 y)
{
    write_ioreg(REG_VCOUNT, y);
    reg[OAM_UPDATED] = !software_sorted;                /* gpSP keeps its own sprite lists */
    software_scanline();
    reg[OAM_UPDATED] = 0;
    software_sorted = 1;
}

enum { SAME_NOT, SAME_BUT_LINES, SAME_ALL };             /* LINES: a layer has moved, or an end of a window, or how bright it is */

static void rdp_lines(u32 y0, u32 y1, int same)
{
    segment *g = &segs[seg_count - 1];
    int follows = seg_count && g->y1 == y0;
    gfx_rdp_lines += y1 - y0;
    if (follows && same == SAME_BUT_LINES)              /* a layer with mosaic cannot move within a segment */
        for (u32 bg = 0; bg < 4; bg++)
            if (cur_regs[4 + bg] != g->regs[4 + bg] && has_mosaic(cur_regs, bg)) follows = 0;
    if (follows && !g->edges && cur_regs[EDGES] != g->regs[EDGES] && snaps[snap_now].first != snaps[snap_now].last) follows = 0;     /* draw_edges() knows no hues */
    if (follows && same != SAME_NOT) {                  /* the same picture goes on, perhaps with a layer moved */
        for (u32 bg = 0; bg < 4; bg++) {
            u32 now = cur_regs[4 + bg];
            if (!(g->moving >> bg & 1)) {
                u32 was = g->regs[4 + bg];
                if (now == was) continue;
                g->moving |= 1 << bg;
                for (u32 y = g->y0; y < y0; y++) line_scroll[bg][y] = was;
            }
            for (u32 y = y0; y < y1; y++) line_scroll[bg][y] = now;
        }
        if (g->edges || cur_regs[EDGES] != g->regs[EDGES]) {
            if (!g->edges) for (u32 y = g->y0; y < y0; y++) line_edges[y] = g->regs[EDGES];
            g->edges = 1;
            for (u32 y = y0; y < y1; y++) line_edges[y] = cur_regs[EDGES];
        }
        if (g->fades || cur_regs[FADE] != g->regs[FADE]) {
            if (!g->fades) for (u32 y = g->y0; y < y0; y++) line_fade[y] = g->regs[FADE];
            g->fades = 1;
            for (u32 y = y0; y < y1; y++) line_fade[y] = cur_regs[FADE];
        }
        g->y1 = y1;
        return;
    }
    if (seg_count == MAX_SEGMENTS) gfx_flush();
    g = &segs[seg_count++];
    g->moving = g->edges = g->fades = g->spun = 0;
    memcpy(g->regs, cur_regs, sizeof g->regs);
    g->y0 = y0;
    g->y1 = y1;
    g->pal = snap_now;
}

/* Lines y0 to y1-1 have been shown with the registers, palette, sprites and video memory as they are now. */
void gfx_lines(u32 y0, u32 y1)
{
    if (gfx_skip) return;                               /* what has changed stays marked as changed */
    u32 keep = read_ioreg(REG_VCOUNT), rotates = read_ioreg(REG_DISPCNT) & 7;
    const u32 *io = (const u32 *)io_registers;
    const segment *now = (const segment *)cur_regs;

    if (reg[PAL_UPDATED]) take_hues(y0);
    /* The usual case with a DMA after every line: only a layer has moved, or an end of a window, or nothing at all */
    if (!(video_dirty & 2) && cur_valid && !cur_soft && seg_count && segs[seg_count - 1].y1 == y0 &&
        !reg[PAL_UPDATED] && !reg[OAM_UPDATED] && !obj_any_soft && !gfx_check && y1 < 160) {
        segment *g = &segs[seg_count - 1];
        if (!(video_dirty & ~8) && !(g->moving | g->edges | g->fades)) {        /* only layers that are turned: turned_lines() looks at that */
            video_dirty = 0;
            g->y1 = y1;
            gfx_rdp_lines += y1 - y0;
            if (rotates) { turned_lines(y0, y1); write_ioreg(REG_VCOUNT, keep); }
            return;
        }
        if (video_dirty) {
            for (int i = 4; i < 8; i++) cur_regs[i] = io[i];
            cur_regs[EDGES] = io[EDGES];
            cur_regs[FADE] = io[FADE];
        }
        video_dirty = 0;
        rdp_lines(y0, y1, SAME_BUT_LINES);
        if (rotates) { turned_lines(y0, y1); write_ioreg(REG_VCOUNT, keep); }
        return;
    }
    video_dirty = 0;

    if (!gfx_enabled) {
        for (u32 y = y0; y < y1; y++) {
            write_ioreg(REG_VCOUNT, y);
            software_scanline();
            if (rotates) advance_affine();
        }
        write_ioreg(REG_VCOUNT, keep);
        return;
    }
    if (reg[PAL_UPDATED]) { take_palette(); cur_valid = 0; }
    if (reg[OAM_UPDATED] || sprite_key() != sprites_key) {
        if (seg_count) gfx_flush();
        read_sprites(sprite_key());
        reg[OAM_UPDATED] = 0;
        software_sorted = 0;
        cur_valid = 0;
    }
    /* DISPSTAT and VCOUNT (word 1) change all the time and do not matter */
    u32 diff = io[0] ^ cur_regs[0], scrolled = 0;
    for (int i = 2; i < VREG_WORDS; i++) {
        if ((i >= REG_BG0HOFS / 2 && i <= REG_BG3VOFS / 2) || i == EDGES || i == FADE) scrolled |= io[i] ^ cur_regs[i];
        else if (i >= REG_BG2PA / 2 && i <= REG_BG3Y_H / 2) continue;           /* see turned_lines() */
        else diff |= io[i] ^ cur_regs[i];
    }
    int same = !cur_valid || diff ? SAME_NOT : scrolled ? SAME_BUT_LINES : SAME_ALL;
    if (same != SAME_ALL) {
        cur_regs[0] = io[0];
        cur_regs[1] = 0;
        for (int i = 2; i < VREG_WORDS; i++) cur_regs[i] = io[i];
        if (same == SAME_NOT) cur_soft = always_software(now);
    }

    if (gfx_check) {                                    /* tests: the same lines once more, all in software */
        u16 *real = gba_screen_pixels;
        s32 refs[4] = { affine_reference_x[0], affine_reference_x[1], affine_reference_y[0], affine_reference_y[1] };
        gba_screen_pixels = gfx_check;
        for (u32 y = y0; y < y1; y++) { one_software_line(y); if (rotates) advance_affine(); }
        gba_screen_pixels = real;
        affine_reference_x[0] = refs[0]; affine_reference_x[1] = refs[1];
        affine_reference_y[0] = refs[2]; affine_reference_y[1] = refs[3];
    }

    u32 disp = R16(now, REG_DISPCNT);
    int check_obj = obj_any_soft && disp & 0x1000;
    if (disp & 0x80) check_obj = 0;

    for (u32 y = y0; y < y1; ) {
        u32 e = y1;
        int soft = cur_soft;
        if (!soft && check_obj) {
            soft = obj_soft[y];
            for (e = y + 1; e < y1 && obj_soft[e] == soft; e++) {}
            if (soft) gfx_why |= 8;
        }
        if (soft) {
            for (u32 l = y; l < e; l++) {
                one_software_line(l);
                if (rotates) advance_affine();
                dcache_wb(lines_fb + l * 240, 480);
            }
            gfx_soft_lines += e - y;
        } else {
            rdp_lines(y, e, same);
            same = SAME_ALL;
            if (rotates && !(disp & 0x80) && turned && rotates < 3) turned_lines(y, e);
            else if (rotates) for (u32 l = y; l < e; l++) { write_ioreg(REG_VCOUNT, l); advance_affine(); }
        }
        y = e;
    }
    cur_valid = 1;

    write_ioreg(REG_VCOUNT, keep);
    if (y1 == 160) flush(1);
}

/* The usual race track: nothing changes but how layers are turned, and that comes from a table, `words` for each line, the first one for layer 2. Lines
 * y0 to y1-1 in one go, if it is that simple. */
int gfx_rows(u32 y0, u32 y1, const u32 *row, u32 words)
{
    const u32 *io = (const u32 *)io_registers;
    u32 disp = io[REG_DISPCNT / 2], cnt = io[REG_BG2CNT / 2], here = disp >> 10 & (disp & 1 ? 1 : 3), mode = disp & 7;
    segment *g = &segs[seg_count - 1];
    if (mode < 1 || mode > 2 || disp & 0x80 || !turned || !use_rsp || video_dirty || !cur_valid || cur_soft || obj_any_soft || gfx_check || !gfx_enabled ||
        !seg_count || g->y1 != y0 || g->spun || reg[PAL_UPDATED] || reg[OAM_UPDATED] || (cnt | cnt >> 16) & 0x40) return 0;
    if (g->moving | g->edges | g->fades) rdp_lines(y0, y1, SAME_BUT_LINES);
    else { g->y1 = y1; gfx_rdp_lines += y1 - y0; }
    int hides = here == 3 && turned_hides(disp, cnt);
    turned_parts |= (here & 1 ? turned_shows(cnt & 0xFFFF) : 0) | (here & 2 ? turned_shows(cnt >> 16) : 0);
    const u32 *row3 = words >= 6 ? row + 4 : io + REG_BG3PA / 2;
    s32 x3 = affine_reference_x[1], y3 = affine_reference_y[1];
    turned_job *j = turned_end[0], *k = turned_end[1];
    for (u32 l = y0; l < y1; l++, row += words) {
        s32 pa = (s16)row[0], pc = (s16)row[1], x = (s32)(row[2] << 4) >> 4, y = (s32)(row[3] << 4) >> 4;
        int can = ground_can(cnt & 0xFFFF, x, y, pa, pc);
        if (here & 1) {
            if (can) {
                line_ready((u32 *)j);
                j->x = x; j->y = y;
                ((u32 *)j)[2] = (u32)pa << 16 | (pc & 0xFFFF);
                ((u32 *)j)[3] = cnt << 16 | l | (hides ? GROUND_COVERS : 0);
                j++;
            } else turned_line(cnt & 0xFFFF, x, y, pa, pc, turned[turned_now][0][l]);
        }
        if (here & 2) {
            s32 pa3 = (s16)row3[0], pc3 = (s16)row3[1];
            if (words == 8) { x3 = (s32)(row3[2] << 4) >> 4; y3 = (s32)(row3[3] << 4) >> 4; }
            if (ground_can(cnt >> 16, x3, y3, pa3, pc3)) {
                line_ready((u32 *)k);
                k->x = x3; k->y = y3;
                ((u32 *)k)[2] = (u32)pa3 << 16 | (pc3 & 0xFFFF);
                ((u32 *)k)[3] = (cnt & 0xFFFF0000) | (160 + l) | (hides && can ? GROUND_COVERED : 0);
                k++;
            } else turned_line(cnt >> 16, x3, y3, pa3, pc3, turned[turned_now][1][l]);
        }
        x3 += (s32)row3[0] >> 16;
        y3 += (s32)row3[1] >> 16;
        if (words >= 6) row3 += words;
    }
    turned_end[0] = j;
    turned_end[1] = k;
    affine_reference_x[1] = x3;
    affine_reference_y[1] = y3;
    if (y1 == 160) flush(1);
    else ground_ahead(y1);
    return 1;
}

/* The game is about to write to this part of video memory. Do the lines that are recorded show nothing of it? Then they do not have to go off
 * first. Many games are not quite done with the new tiles when a picture begins (Pokemon Pinball), and each of these copies would make a piece
 * of a few lines. Says yes only if that is quickly found out. */
static int over(u32 a, u32 b, u32 from, u32 to) { return a < to && from < b; }
/* The map's rows that lines y0 to y1-1 show. tiles: are there any of these in them? 0: does that part of the map overlap with from-to? */
static int rows_have(u32 cnt, u32 vofs, u32 y0, u32 y1, u32 from, u32 to, u32 tile, u32 tiles, u16 *lo, u16 *hi)
{
    u32 size = cnt >> 14, map = (cnt >> 8 & 31) * 2048;
    for (u32 row = (vofs + y0) >> 3; row <= (vofs + y1 - 1) >> 3; row++) {
        u32 at = map + (row & 31) * 64 + (size >= 2 && row & 32 ? (size == 3 ? 4096 : 2048) : 0);
        for (int screen = 0; screen < (size & 1 ? 2 : 1); screen++, at += 2048) {
            const u32 *m = (const u32 *)(vram + at);
            if (lo) for (int k = 0; k < 16; k++) {
                u32 a = m[k] & 1023, b = m[k] >> 16 & 1023;
                if (a < *lo) *lo = a;
                if (a > *hi) *hi = a;
                if (b < *lo) *lo = b;
                if (b > *hi) *hi = b;
            } else if (!tiles) {
                if (over(at, at + 64, from, to)) return 1;
            } else for (int k = 0; k < 16; k++) if ((m[k] & 1023) - tile < tiles || (m[k] >> 16 & 1023) - tile < tiles) return 1;
        }
    }
    return 0;
}
int gfx_unseen(u32 from, u32 bytes)
{
    u32 to = from + bytes, lines = 0;
    if (!use_rsp || !seg_count || seg_count > TILE_RANGES || spin_asked) return 0;
    for (int i = 0; i < seg_count; i++) {
        const segment *g = &segs[i];
        u32 disp = R16(g, REG_DISPCNT), layers = disp >> 8 & mode_layers[disp & 7];
        if (disp & 0x80) continue;
        if ((lines += g->y1 - g->y0) > 64) return 0;
        for (int bg = 0; bg < 4 && from < 0x10000; bg++) {
            if (!(layers >> bg & 1)) continue;
            u32 cnt = R16(g, REG_BGxCNT(bg)), size = cnt >> 14, map = (cnt >> 8 & 31) * 2048, chars = (cnt >> 2 & 3) * 0x4000, big = cnt >> 7 & 1;
            if (is_turned(g, bg)) {
                if (over(map, map + (256u << size * 2), from, to) || over(chars, chars + 0x4000, from, to)) return 0;
                continue;
            }
            u32 in_map = over(map, map + (size == 3 ? 8192 : size ? 4096 : 2048), from, to), in_chars = over(chars, chars + (0x8000u << big), from, to);
            if (!in_map && !in_chars) continue;
            if (g->moving >> bg & 1 || has_mosaic(g->regs, bg)) return 0;
            u32 vofs = R16(g, REG_BGxVOFS(bg));
            if (in_map && rows_have(cnt, vofs, g->y0, g->y1, from, to, 0, 0, NULL, NULL)) return 0;
            if (!in_chars) continue;
            u32 tile = from > chars ? (from - chars) >> (5 + big) : 0, tiles = ((to - chars - 1) >> (5 + big)) + 1 - tile;        /* the ones that are written to */
            __typeof__(&tile_ranges[0][0]) t = &tile_ranges[i][bg];
            if (t->y0 != g->y0 || !t->y1 || t->y1 > g->y1) { t->y0 = t->y1 = g->y0; t->lo = 1023; t->hi = 0; }
            if (t->y1 != g->y1) rows_have(cnt, vofs, t->y1, g->y1, 0, 0, 0, 0, &t->lo, &t->hi);
            t->y1 = g->y1;
            if (tile <= t->hi && tile + tiles > t->lo && rows_have(cnt, vofs, g->y0, g->y1, 0, 0, tile, tiles, NULL, NULL)) return 0;
        }
        if (to > 0x10000 && layers & 16) {
            u32 a = from > 0x10000 ? (from - 0x10000) >> 5 : 0, b = (to - 0x10000 + 31) >> 5;         /* tiles */
            for (int prio = 0; prio < 5; prio++) {
                const sprite *o = prio < 4 ? sprites[prio] : win_sprites;
                for (int n = prio < 4 ? sprite_count[prio] : win_count; n > 0; n--, o++) {
                    if (o->y >= g->y1 || o->y + o->bh * 8 <= g->y0) continue;
                    u32 big = (o->flags & SPR_BIG) != 0, wide = o->w << big, t = o->tile;
                    u32 end = obj_1d ? t + wide * o->h : t + 32 * (o->h - 1) + wide;
                    if (over(t, end, a, b) || end > 1024) return 0;
                }
            }
        }
    }
    copy_wait();                                        /* the RSP has to be done with the lines before these */
    return !stopped;
}

/* The game is about to write to video memory. */
void gfx_release(void)
{
    if (seg_count) gfx_flush();
    if (use_rsp) copy_wait();
    else gfx_wait();
}
