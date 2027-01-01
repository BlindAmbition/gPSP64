/* gPSP64: a GBA player for the N64, built on gpSP's core. */
#include "../core/common.h"
#include "../core/state.h"
#include "sys.h"
#include "save.h"
#include "clock.h"
#include "audio.h"
#include "gfx.h"
#include "../menu/panel.h"

static gba_rom_info info ALIGNED(16);
extern u32 frame_counter;
extern const u8 gba_bios_words[];               /* the open BIOS, already in word order */
extern u8 bios_rom[];
extern u32 sound_frequency, sound_freq_bits;

#ifdef TEST_RUNS
static void note(u32 number)                                        /* the test emulator writes it down, for tests/load.py */
{
    register u32 a0 __asm__("$4") = number;
    __asm__ volatile("sltiu $0, $4, 2001" :: "r"(a0));
}
#else
#define note(number)
#endif
/* A plain .gba file: the words are turned round when a piece has come in */
void swap_words(void *p, u32 bytes);
static int raw;
static void *raw_piece;                         /* on its way */
static u32 raw_len;
static void raw_finish(void)
{
    if (!raw_piece) return;
    void *p = raw_piece;
    raw_piece = NULL;
    swap_words(p, raw_len);
}
void platform_read_rom(void *dst, uint32_t offset, uint32_t len)
{
    note(len >> 10);
    if (offset >= info.stored_size) memset(dst, 0xFF, len);
    else {
        cart_read(dst, CART_ROM + info.rom_offset + offset, len);
        if (raw) swap_words(dst, len);
    }
}
void platform_rom_start(void *dst, uint32_t offset, uint32_t len)
{
    note(1000 + (len >> 10));
    if (offset >= info.stored_size) memset(dst, 0xFF, len);
    else {
        cart_start(dst, CART_ROM + info.rom_offset + offset, len);
        if (raw) { raw_piece = dst; raw_len = len; }
    }
}
int platform_rom_busy(void)
{
    if (cart_busy()) return 1;
    raw_finish();
    return 0;
}
void platform_rom_wait(void) { note(2000); cart_wait(); raw_finish(); }
void platform_sync_code(void *start, void *end)
{
    dcache_wb(start, (u32)end - (u32)start);
    icache_inv(start, (u32)end - (u32)start);
}
void crash_details(char *out, size_t size)
{
    snprintf(out, size, "GBA pc %08x lr %08x sp %08x\nframe %d  %s", reg[REG_PC], reg[REG_LR], reg[REG_SP], frame_counter,
             dynarec_enable ? "recompiler" : "interpreter");
}

/* ------------------------------------------------------------------ when something does not work on a console */
extern u32 mem_faults[4], cache_full;
static u32 step;                                        /* what the main loop is doing: 1 the game, 2 its picture, 3 and 4 sound, 5 the rest */
void platform_stuck(u32 epc, u32 ra, u32 sp)
{
    static char calls[80];
    int at = 0;
    for (u32 *p = (u32 *)(sp & ~3u), n = 0; n < 400 && at < 54 && (u32)p < 0x80800000u && (u32)p >= 0x80000400u; p++, n++) {
        u32 v = *p;                                     /* return addresses: behind a jal or jalr and its delay slot */
        if (v & 3 || v < 0x80000408u || v >= (u32)_end) continue;
        u32 op = ((u32 *)v)[-2];
        if (op >> 26 == 3 || (op & 0xFC00003F) == 9) at += snprintf(calls + at, sizeof calls - at, "%x ", v & 0x7FFFFF);
    }
    fatal("THE PLAYER IS STUCK", "Please photograph this.\nat %08x ra %08x\n%s\nstep %d frame %d\nGBA pc %08x lr %08x\nPI %x %08x %08x\nSI %x AI %x DP %x SP %x\nMI %x faults %d %d %d %d",
          epc, ra, calls, step, frame_counter, reg[REG_PC], reg[REG_LR], PI_STATUS, PI_CART_ADDR, PI_DRAM_ADDR,
          SI_STATUS, AI_STATUS >> 24, DPC_STATUS, IO(0xA4040010) & 0xFFFF, MI_INTR, mem_faults[0], mem_faults[1], mem_faults[2], mem_faults[3]);
}

/* A picture with some lines of text, while nothing else is drawn */
static void message(const char *title, const char *text)
{
    u16 *frame = video_back();
    memset(frame, 0, SCREEN_W * SCREEN_H * 2);
    video_text(frame, 8, 60, RGB(160, 200, 255), title);
    video_text(frame, 8, 76, RGB(232, 236, 244), text);
    dcache_wb(frame, SCREEN_W * SCREEN_H * 2);
    video_show(frame, 0);
}

/* Does the cartridge give back what the builder has written? One sum for every MB. room: 64 KB of memory */
#define CHECK_PART 0x8000u
void words_sum(const u32 *from, u32 words, u32 *sum);
static u32 game_sum(u32 mb, u8 *room)
{
    u32 sum[2] = { 0, 0 }, from = mb << 20, bytes = MIN(info.stored_size - from, 1u << 20);
    cart_start(room, CART_ROM + info.rom_offset + from, CHECK_PART);
    for (u32 at = 0; at < bytes; at += CHECK_PART) {    /* the next part comes while this one is added up */
        u8 *here = room + (at & CHECK_PART);
        cart_wait();
        if (at + CHECK_PART < bytes) cart_start(room + (~at & CHECK_PART), CART_ROM + info.rom_offset + from + at + CHECK_PART, CHECK_PART);
        words_sum((u32 *)here, CHECK_PART / 4, sum);
    }
    return sum[1] ^ (sum[0] << 16 | sum[0] >> 16);
}
static void game_check(u8 *room)
{
    static const u16 slower[2] = { 0x8020, 0xFF40 };    /* how long the cartridge gets for an address, and for each word */
    static char text[256];
    u32 all = (info.stored_size + 0xFFFFF) >> 20, bad = 0, first[4][3], speed;
    for (speed = 0; ; speed++) {
        bad = 0;
        for (u32 mb = 0; mb < all && mb < 32; mb++) {
            snprintf(text, sizeof text, "%d of %d MB%s", mb + 1, all, speed ? ", slower" : "");
            message("CHECKING THE GAME", text);
            u32 sum = game_sum(mb, room);
            if (sum == info.sums[mb]) continue;
            if (bad < 4) { first[bad][0] = mb; first[bad][1] = sum; first[bad][2] = game_sum(mb, room); }
            bad++;
        }
        if (!bad) return;
        if (speed == 2) break;
        PI_DOM1(0) = slower[speed] >> 8;
        PI_DOM1(1) = slower[speed] & 0xFF;
    }
    int at = snprintf(text, sizeof text, "%d of %d MB are not what the builder wrote. Copy the file again. If that does not help, photograph this.\n\n", bad, all);
    for (u32 i = 0; i < bad && i < 4; i++)
        at += snprintf(text + at, sizeof text - at, "%d: %08x %08x\n", first[i][0] + 1, first[i][1], first[i][2]);
    fatal("THE GAME DATA IS WRONG", "%s", text);
}

/* ------------------------------------------------------------------ controller */
static const u8 pad_ask[64] = { 1, 4, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, [63] = 1 };
static u32 pad;                                 /* A B Z START UP DOWN LEFT RIGHT - - L R CU CD CL CR, from bit 15 down */
static s8 stick_x, stick_y;

static int pad_look(void)                       /* is the last answer there? */
{
    u8 o[64];
    int r = pif_result(o);
    if (r == 1 && !(o[1] & 0xC0)) { pad = o[3] << 8 | o[4]; stick_x = o[5]; stick_y = o[6]; }
    return r;
}
static void pad_poll(void)                      /* picks up the last answer and asks again; never waits long */
{
    u32 t0 = ticks();
    while (pad_look() == 0) if (ticks() - t0 > tick_hz / 500) return;
    pif_start(pad_ask);
}

static u32 gba_buttons(void)
{
    u32 b = 0;
    if (pad & 0x8000) b |= BUTTON_A;
    if (pad & 0x4000) b |= BUTTON_B;
    if (pad & 0x1000) b |= BUTTON_START;
    if (pad & 0x0002 || pad & 0x0004) b |= BUTTON_SELECT;       /* C-left, C-down */
    if (pad & 0x0020 || pad & 0x2000) b |= BUTTON_L;            /* L, Z */
    if (pad & 0x0010) b |= BUTTON_R;
    if (pad & 0x0800 || stick_y >  40) b |= BUTTON_UP;
    if (pad & 0x0400 || stick_y < -40) b |= BUTTON_DOWN;
    if (pad & 0x0200 || stick_x < -40) b |= BUTTON_LEFT;
    if (pad & 0x0100 || stick_x >  40) b |= BUTTON_RIGHT;
    if ((b & (BUTTON_UP | BUTTON_DOWN)) == (BUTTON_UP | BUTTON_DOWN)) b &= ~(BUTTON_UP | BUTTON_DOWN);
    if ((b & (BUTTON_LEFT | BUTTON_RIGHT)) == (BUTTON_LEFT | BUTTON_RIGHT)) b &= ~(BUTTON_LEFT | BUTTON_RIGHT);
    return b;
}

/* ------------------------------------------------------------------ test runs */
#ifdef TEST_RUNS
#include "../tests/testlog.h"
#ifndef TEST_LOG_FRAMES
#define TEST_LOG_FRAMES 4096
#endif
struct { u32 magic, count; gba_test_line line[TEST_LOG_FRAMES]; } test_log ALIGNED(16);
static gba_script_step script[GBA_SCRIPT_MAX] ALIGNED(16);
u32 test_days = 26 * 365 + 7, test_minutes = 12 * 60;
#define MARK(n) __asm__ volatile("sltiu $0, $0, %0" :: "i"(n))      /* does nothing; the test emulator logs it */
static void mark_picture(const u16 *p, u32 n)                       /* the test emulator can keep this picture */
{
    register u32 a0 __asm__("$4") = (u32)p, a1 __asm__("$5") = n;
    __asm__ volatile("sltiu $0, $4, 2000" :: "r"(a0), "r"(a1));
}
#else
#define MARK(n)
#endif

/* ------------------------------------------------------------------ pictures
 * The RSP and the RDP draw a picture while the CPU is already at the next frame. */
static u16 *due;                                        /* being drawn, to be shown when it is complete */
static u32 due_field;                                   /* and not before this field */
static int locked;                                      /* the game runs at the pace of the fields, see below */
int video_busy;
static u32 settings;                                    /* SET_... in platform.h. The program in menu/ keeps them on the SD card */
static int turbo;                                       /* C-up: the game runs as fast as it can, or as the settings say */
static u32 speed, pictures, detail[6];                  /* pictures: in the last second */
static struct { char text[64]; u32 since, last, longest, shown, frames, gaps; int fresh; } fig;    /* the line of figures */
static u32 replaced;                                    /* pictures in this second that came too late to be seen */
static const char *low;                                 /* a line at the bottom */
#ifdef TEST_RUNS
static gba_test_line test_next;                         /* of the frame `due` belongs to */
static int test_pending;
static u32 pictures_seen, test_frames;
static u8 *test_state;                                  /* GBA_FLAG_STATE */
static u32 test_state_bytes;
u32 test_back;
static void test_push(void)
{
    if (!test_pending || test_log.count >= TEST_LOG_FRAMES) return;
    gba_test_line *l = &test_log.line[test_log.count];
    *l = test_next;
    dcache_wb(l, sizeof *l);
    test_log.count++;
    dcache_wb(&test_log, 8);
    test_pending = 0;
}
#endif

/* The line of figures at the bottom: once a second, like the one in BlindAmbition's PlayStation ports. Pictures a second, the longest time
 * between two, how busy the CPU is, and the RSP or the RDP, whichever has more to do; gaps in the sound; and the CPU's clock, if it is not
 * an N64's. With turbo first of all how fast the game runs. */
#include "figures.h"
static void small_text(u16 *frame, int y, const char *s)        /* white on black, 9 lines high */
{
    u16 *line = frame + y * SCREEN_W;
    for (int i = 0; i < SCREEN_W * 9; i++) line[i] = 1;
    for (int x = 5; *s; s++) {                          /* the video chip leaves the first dots out */
        const u8 *g = NULL;
        for (int i = 0; i < FIGURES; i++) if (figure_shapes[i][0] == (u8)*s) g = figure_shapes[i];
        if (!g) { x += 3; continue; }
        if (x + g[1] > SCREEN_W - 2) break;
        for (int j = 0; j < 7; j++) for (int i = 0; i < g[1]; i++) if (g[2 + j] >> i & 1) line[(j + 1) * SCREEN_W + x + i] = RGB(232, 236, 244);
        x += g[1] + 1;
    }
    dcache_wb(line, SCREEN_W * 9 * 2);
}
static u32 cpu_clock(void)                              /* in percent of an N64's. The CPU's counter does not tell: on an Analogue 3D it keeps its pace */
{
    u32 best = ~0u;
    for (int k = 0; k < 2; k++) {
        u32 n = 4000, t0 = ticks();
        __asm__ volatile(".set push\n.set noreorder\n1: addiu %0, %0, -1\nnop\nnop\nnop\nnop\nbnez %0, 1b\nnop\n.set pop" : "+r"(n));
        t0 = ticks() - t0;
        if (t0 < best) best = t0;
    }
    return (u32)((u64)4000 * 7 * tick_hz / best / 937500);
}
static void figures_new(u32 busy)                       /* busy: ticks, since the last time */
{
    u32 clock, t = ticks(), took = t - fig.since, ms = took / (tick_hz / 1000);
    clock = cpu_clock();                                /* each time: an Analogue 3D can be told to be faster or slower at any moment */
    if (!took || !ms) return;
#ifdef DEBUG_LOG
    printf("row: frame %d, %d.%d fps, speed %d, longest %d ms, cpu %d, gpu %d, gaps %d, waits %d%%, trouble soft %d of %d, mode %x\n", frame_counter, fig.shown * 10000 / ms / 10, fig.shown * 10000 / ms % 10, fig.frames * 100000 / ms * 100 / 5973,
           fig.longest / (tick_hz / 1000), busy / (took / 100), gfx_times.busy / (took / 100), audio_underruns - fig.gaps, (gfx_times.wait_end + gfx_times.wait_early) / (took / 100), gfx_soft_lines, gfx_rdp_lines, read_ioreg(REG_DISPCNT));
    gfx_soft_lines = gfx_rdp_lines = 0;
#endif
    u32 gpu = gfx_times.busy / (took / 100), tenths = fig.shown * 10000 / ms, cpu = busy / (took / 100);
    int at = 0;
    u32 rate = fig.frames * 100000 / ms * 100 / 5973;   /* how fast the game runs. It is never exactly a second */
    at = snprintf(fig.text, sizeof fig.text, "%d%%  ", rate >= 99 && rate <= 102 ? 100 : rate);
    at += snprintf(fig.text + at, sizeof fig.text - at, "%d.%d FPS  %dMS  CPU %d%%  GPU %d%%  SND %d", tenths / 10, tenths % 10, fig.longest / (tick_hz / 1000),
                   MIN(cpu, 100), MIN(gpu, 100), audio_underruns - fig.gaps);
    if (clock < 97 || clock > 103) snprintf(fig.text + at, sizeof fig.text - at, "  X%d.%02d", clock / 100, clock % 100);
    fig.since = t;
    fig.gaps = audio_underruns;
    fig.longest = fig.shown = fig.frames = 0;
}
static void figures_start(void)                         /* nobody is to see what was before a pause */
{
    fig.since = fig.last = ticks();
    fig.gaps = audio_underruns + 1;
    fig.longest = fig.shown = fig.frames = 0;
    fig.fresh = 1;                                      /* the main loop's figures begin again, too */
    snprintf(fig.text, sizeof fig.text, "...");
}

static int due_lines = SCREEN_H, on_lines = SCREEN_H;   /* of the picture that is being drawn, see gfx_screen(); what the video chip is set to */
static void picture_complete(void)
{
    u16 *frame = due;
    int lines = gfx_enabled ? due_lines : SCREEN_H;
    due = NULL;
#ifdef TEST_RUNS
    mark_picture(frame, pictures_seen);
    pictures_seen++;
    if (test_pending) test_next.picture = test_picture(frame);
#endif
    int figures = SET_FIGURES(settings);
    u32 t = ticks();
    if (t - fig.last > fig.longest) fig.longest = t - fig.last;
    fig.last = t;
    fig.shown++;
    if (figures) small_text(frame, lines - 9, fig.text);
    if (figures == 2) {                                 /* milliseconds a picture, and where the game is */
        char line[32];
        u32 colour = speed >= 100 ? RGB(96, 224, 128) : RGB(255, 196, 72);
        for (int i = 0; i < 6; i++) {
            static const char *const what[6] = { "CPU  ", "WAIT ", "wait ", "RSP  ", "RDP  ", "TMEM " };
            snprintf(line, sizeof line, "%s%d.%d", what[i], detail[i] / 10, detail[i] % 10);
            video_text(frame, 2, 2 + i * 9, colour, line);
        }
        snprintf(line, sizeof line, "%08x %d", reg[REG_PC], frame_counter);
        video_text(frame, 2, 56, colour, line);
        dcache_wb(frame, SCREEN_W * 65 * 2);
    }
    if (turbo) {
        video_text(frame, SCREEN_W - 18, 2, RGB(255, 196, 72), ">>");
        dcache_wb(frame + SCREEN_W * 2, SCREEN_W * 8 * 2);
    }
    if (gfx_trouble[0][0]) {
        static u32 since;
        if (!low) low = "GRAPHICS CHIP STOPPED: SAVE!";
        if (!since) since = frame_counter | 1;
        for (int i = 0; i < 3 && (figures == 2 || frame_counter - since < 1800); i++) video_text(frame, 2, 80 + i * 9, RGB(255, 196, 72), gfx_trouble[i]);
        dcache_wb(frame + SCREEN_W * 80, SCREEN_W * 27 * 2);
    }
    if (low) {
        int y = lines - (figures ? 19 : 10);
        video_text(frame, 2, y, RGB(255, 196, 72), low);
        dcache_wb(frame + SCREEN_W * y, SCREEN_W * 8 * 2);
    }
    if (video_irq.next) replaced++;
    video_show(frame, due_field);
    if (lines != on_lines) {                            /* only after the settings: the first one with another height */
        for (u32 t0 = ticks(); video_irq.next && ticks() - t0 < tick_hz / 10; ) {}
        video_height(on_lines = lines);
    }
}
static void look_as_set(int test)                           /* what the settings say about the picture */
{
    colours_set(test ? 2 : MIN(2, SET_COLOURS(settings)));
    due_lines = gfx_screen(SET_SCREEN(settings) % 3, video_view_lines()) ? video_view_lines() : SCREEN_H;
}

void video_poll(void)
{
    if (due) {
        if (!gfx_drawn && !gfx_finished()) return;
        if (video_irq.next && locked) return;           /* the one before that is still waiting for its field */
        picture_complete();
    }
    video_busy = 0;
}

/* ------------------------------------------------------------------ the pace
 * On NTSC consoles a frame of the game begins with each field, and its picture is on the screen from the second field after
 * that: the CPU, the RSP and the RDP together may need more than one field. When something takes longer, the game catches
 * up; the sound that is ready, AUDIO_AHEAD frames, bridges that. When that is not enough, the sound is made longer, and the
 * game is given the same time. */
static u32 frame_field;                                 /* when this frame should have begun */
static u32 field_ticks;

static void pace_start(void)
{
    video_start();
    field_ticks = (u32)((u64)tick_hz * field_clocks() / vi_clock());
    locked = TV_TYPE != 0;
    if (!locked) return;
    audio_start();
    frame_field = video_irq.fields + 1;
}

static void pace(void)                                  /* after a frame: until it is time for the next one */
{
    static int asked;
    if (!locked) return;
    frame_field++;
    u32 since = ticks() - video_irq.ticks;
    if (since > field_ticks) since = field_ticks;
    int late = (int)(video_irq.fields - frame_field);
    /* The sound that there would be, if the frame began on time */
    int ready = audio_waiting() + late * AUDIO_FRAME + (int)(since / (field_ticks / AUDIO_FRAME));
    while (late > 0 && ready > AUDIO_AHEAD * AUDIO_FRAME + AUDIO_FRAME * 3 / 4) { frame_field++; late--; ready -= AUDIO_FRAME; }
    int more = (AUDIO_AHEAD * AUDIO_FRAME - ready) / 64;
    audio_trim = more > 3 ? 3 : more < -3 ? -3 : more;
    asked = 0;
    while ((int)(video_irq.fields - frame_field) < 0) {
        if (audio_waiting() < AUDIO_FRAME) { frame_field = video_irq.fields; break; }   /* fields that take too long, or none at all */
        if (video_busy) video_poll();
        gamepak_idle();
        /* What is pressed: asked for just before the next frame begins */
        if (!asked && ticks() - video_irq.ticks > field_ticks - tick_hz / 400 && pad_look()) { pif_start(pad_ask); asked = 1; }
    }
}

/* Turbo. No frame waits for its field, or it waits for one that comes sooner. See also audio_turbo() */
static void turbo_pace(void)
{
    static const u8 in_two_fields[4] = { 0, 3, 4, 6 };  /* frames */
    static u32 field, steps;
    u32 most = in_two_fields[SET_SPEED(settings)];
    frame_field = video_irq.fields + 1;
    audio_trim = 0;
    if (!most) { if (video_busy) video_poll(); return; }
    for (steps += 2; steps >= most; steps -= most) field++;
    if ((int)(video_irq.fields - field) > 3 || (int)(video_irq.fields - field) < -3) field = video_irq.fields;
    while ((int)(video_irq.fields - field) < 0) {
        if (video_busy) video_poll();
        gamepak_idle();
    }
}

/* ------------------------------------------------------------------ away from the game */
static void quiet_down(void)                            /* until the save chip has everything, and nothing is drawn or played any more */
{
    for (u32 t0 = ticks(); save_busy() && ticks() - t0 < tick_hz * 4; wait_us(2000)) { watch(); save_step(); }
    gfx_wait();
    for (u32 t0 = ticks(); AI_STATUS & AI_BUSY && ticks() - t0 < tick_hz / 4; ) {}
}
static void game_again(void)
{
    quiet_down();
    info.settings = settings;
    *(gba_rom_info *)GBA_INFO_MEMORY = info;
    chain_to(CART_ROM + info.player_at, info.player_bytes, info.player_entry);
}
/* L, R and Start, held for half a second, or from the settings: back to the list of games. (Z and Start belong to the Analogue 3D's own menu.) */
static int leaving;
static void back_to_menu(void)
{
    static u32 since;
    if (!info.menu_bytes) return;
    if ((pad & 0x1030) != 0x1030 && !leaving) { since = ticks(); return; }
    if ((!leaving && ticks() - since < tick_hz / 2) || save_busy()) return;             /* never in the middle of saving: the game goes on until then */
    quiet_down();
    *(gba_rom_info *)GBA_INFO_MEMORY = (gba_rom_info){ .magic = GBA_INFO_MAGIC, .settings = settings | 0x80000000u };
    chain_to(CART_ROM + info.menu_at, info.menu_bytes, 0x80000400);
}

/* C-right: the settings, menu/panel.c. The game stands still */
static void open_settings(void)
{
    if (!info.panel_bytes || info.panel_bytes > gfx_lend()) {          /* a game from the builder has none */
        settings = (settings & ~0x60u) | (SET_FIGURES(settings) + 1) % 3 << 5;
        return;
    }
    gfx_wait();
    if (due) { video_irq.next = 0; picture_complete(); }
    for (u32 t0 = ticks(); video_irq.next && ticks() - t0 < tick_hz / 5; ) {}
    platform_rom_wait();
    for (u32 t0 = ticks(); save_busy() && ticks() - t0 < tick_hz * 4; wait_us(2000)) { watch(); save_step(); }
    watch();
    cart_read(gfx_list, CART_ROM + info.panel_at, (info.panel_bytes + 15) & ~15u);
    icache_inv(gfx_list, info.panel_bytes);
    panel_call c = { settings, turbo, info.menu_bytes != 0, info.settings_at, on_lines != SCREEN_H ? gfx_plain() : NULL, &info };
    int what = ((int (*)(panel_call *))gfx_list)(&c);
    settings = c.settings;
    turbo = c.turbo;
    gfx_given_back();
    on_lines = SCREEN_H;                                /* the panel shows the last picture that way */
    look_as_set(0);
    watch();
    if (what == PANEL_RESTART) game_again();
    if (what == PANEL_LIST) leaving = 1;
    audio_start();
    frame_field = video_irq.fields + 1;
    figures_start();
}

/* ------------------------------------------------------------------ main loop */
int main(void)
{
    sys_init();
    video_init();
    gba_rom_info *given = (gba_rom_info *)GBA_INFO_MEMORY;
    if (given->magic == GBA_INFO_MAGIC) { info = *given; given->magic = 0; }
    else cart_read(&info, CART_ROM + GBA_INFO_OFFSET, sizeof info);
    raw = info.flags & GBA_FLAG_RAW;
    if (info.magic != GBA_INFO_MAGIC)
        fatal("NO GAME IN THIS FILE", "This is only the player. Use the builder to add your GBA game to it.");
    if (boot_memsize < 0x800000)
        fatal("EXPANSION PAK NEEDED", "The player needs 8 MB of memory. On the Analogue 3D, switch on the Virtual Expansion Pak.");

    time_calibrate();
    save_load();
    clock_init();
    audio_init();
    pif_start(pad_ask);

    int test = info.flags & GBA_FLAG_TEST;
    u8 *pool = (u8 *)(((u32)_end + 0x7FFF) & ~0x7FFF);
    u32 pages = (0x80000000u + boot_memsize - (u32)pool) >> 15;
    if (info.flags & GBA_FLAG_VERIFY) game_check(pool);
    init_gamepak_buffer(pool, pages);
    memcpy(bios_rom, gba_bios_words, 16 * 1024);
    int clock_wanted = info.flags & GBA_FLAG_RTC;
    /* Without a clock in the cartridge it is noon on the same day whenever the console is switched on. For Ruby, Sapphire and
     * Emerald that is still better than their message about an empty battery. Other games, which only have a clock because
     * somebody added it, are told that there is none, and can fall back on something of their own. */
    if (!test && !clock_present() && memcmp(info.game_code, "AXV", 3) && memcmp(info.game_code, "AXP", 3) && memcmp(info.game_code, "BPE", 3))
        info.flags &= ~GBA_FLAG_RTC;
    load_gamepak(&info);
    dynarec_enable = !(info.flags & GBA_FLAG_INTERP);
    sound_frequency = AUDIO_RATE;
    sound_freq_bits = 15;
    gba_screen_pixels = video_back();
    init_sound();
    reset_gba();
    gfx_enabled = !(info.flags & GBA_FLAG_SOFT);
    gfx_rsp = !(info.flags & GBA_FLAG_NO_RSP);
    gfx_init();
    printf("gPSP64: %s (%s), %d KB, save %d, flags %x, %d pages, program ends %x\n", info.title, info.game_code,
           info.rom_size >> 10, info.save_type, info.flags, pages, (u32)_end);

#ifdef TEST_RUNS
    test_log.magic = 0x54455354;
    cart_read(script, CART_ROM + info.rom_offset + info.stored_size, sizeof script);
    for (int i = 0; i < GBA_SCRIPT_MAX; i++) if (!script[i].to) {
        if (script[i].from) { test_days = script[i].from; test_minutes = script[i].buttons; }
        break;
    }
#endif
    settings = test ? 0 : info.settings;
    if (!test && info.flags & (GBA_FLAG_DETAIL | GBA_FLAG_SPEED)) settings = (settings & ~0x60u) | (info.flags & GBA_FLAG_DETAIL ? 0x40 : 0x20);
    if (settings & SET_SHARP) video_view(VIEW_SHARP);
    look_as_set(test);
    figures_start();
    u32 prev_pad = 0, count = 0, busy = 0, turbo_field = 0;
    u32 skipped = 0, drawn = 0;                         /* skipped: in a row; drawn: this second */
    const char *notice = NULL;                          /* on the screen for the first ten seconds */
    if (info.save_type && !save_present()) notice = "NO SAVE CHIP: PLAYING WITHOUT";
    else if (clock_wanted && !clock_present()) notice = "NO CLOCK IN THE CARTRIDGE";

    if (test) video_start();
    else pace_start();
    for (;;) {
        u32 t0 = ticks();
        watch();
        step = 1;
#ifdef TEST_RUNS
        if (frame_counter == info.profile_from) MARK(1000);
        if (frame_counter == info.profile_to) MARK(1001);
        if (info.flags & GBA_FLAG_STATE && (frame_counter == info.profile_from || (frame_counter == info.profile_to && test_state))) {
            u8 *at;
            gfx_wait();
            if (due) picture_complete();
            if (frame_counter == info.profile_from) {
                at = test_state = gamepak_take(16);
                if (!at) printf("RULE: no memory for the state\n");
                else {
                    test_state_bytes = state_pack(at);
                    at += 0x4000;
                    for (const state_part *s = state_big; s->bytes; at += s->bytes, s++) memcpy(at, s->at, s->bytes);
                    printf("state: %d bytes, %d\n", test_state_bytes, (int)(at - test_state));
                }
            } else {
                if (!state_fits(test_state, test_state_bytes)) printf("RULE: the state does not fit\n");
                state_unpack(test_state, test_state_bytes);
                at = test_state + 0x4000;
                for (const state_part *s = state_big; s->bytes; at += s->bytes, s++) memcpy(s->at, at, s->bytes);
                state_loaded();
                test_state = NULL;
                test_back = info.profile_to - info.profile_from;        /* the same buttons again */
            }
        }
        if (info.flags & GBA_FLAG_STOP && test_frames == info.profile_to) {
            gfx_wait();
            if (due) picture_complete();
            test_push();
            dcache_flush_all();
            for (;;) {}
        }
#endif
        MARK(1);
        pad_poll();
        u32 fresh = pad & ~prev_pad;
        prev_pad = pad;
        if (fresh & 0x0008) { turbo = !turbo; figures_start(); }                /* C-up */
        if ((pad & 0x2030) == 0x2030 && fresh & 0x2030) settings ^= SET_FIGURES(settings) ? settings & 0x60 : 0x20;    /* L, R and Z, as in BlindAmbition's other ports */
        if (fresh & 0x0001) { open_settings(); pad = prev_pad = 0; }            /* C-right */
        back_to_menu();
        if (video_busy) video_poll();
        u32 buttons = gba_buttons();
#ifdef TEST_RUNS
        if (test) buttons = test_buttons(script, frame_counter - test_back);
#endif
        update_input(buttons);

        /* When the sound is about to run out, the game goes on but some pictures are left out. Only if that is not enough,
         * the sound is made longer and everything gets slower, see audio.c. */
        static u16 *frame;
        if (turbo) {                                    /* one picture for each field, and nobody waits for one */
            gfx_skip = turbo_field == video_irq.fields || due || video_irq.next;
            if (!gfx_skip) turbo_field = video_irq.fields;
        } else
        gfx_skip = !test && count + pictures && skipped < 3 && audio_missing(AUDIO_RATE / 60 * 3 / 5) > 0;
#ifdef TEST_RUNS
        if (info.flags & GBA_FLAG_SKIP) gfx_skip = frame_counter & 1;
#endif
        if (gfx_skip) skipped++;
        else {
            skipped = 0;
            drawn++;
            gba_screen_pixels = frame = video_back();
            gfx_frame(frame);
        }
#ifdef TEST_RUNS
        static u16 check[240 * 161] ALIGNED(16);
        gfx_check = info.flags & GBA_FLAG_CHECK && gfx_enabled ? check : NULL;
        u32 soft_before = gfx_soft_lines;
#endif
#ifdef HAVE_DYNAREC
#ifdef TEST_RUNS
        if (dynarec_enable && info.flags & GBA_FLAG_EMPTY && frame_counter % 7 == 5) { if (frame_counter & 7) rom_next_part(); else flush_translation_cache_rom(); }
        if (dynarec_enable && info.flags & GBA_FLAG_EMPTY && frame_counter % 7 == 2) flush_translation_cache_ram();
#endif
        if (dynarec_enable && cache_full) {
            if (cache_full & 1) rom_next_part();
            if (cache_full & 2) flush_translation_cache_ram();
            cache_full = 0;
        }
        if (dynarec_enable) execute_arm_translate(execute_cycles);
        else
#endif
        {
            clear_gamepak_stickybits();
            execute_arm(execute_cycles);
        }
        step = 2;
        if (!gfx_skip) {
            if (due) {                                  /* the picture before took longer than a whole frame */
                u32 early = gfx_times.wait_early;
                gfx_wait();
                gfx_times.wait_end += gfx_times.wait_early - early;
                gfx_times.wait_early = early;
                picture_complete();
            }
            due = gfx_enabled ? gfx_result() : frame;
            due_field = turbo ? video_irq.fields : frame_field + 2;
            gfx_drawn = 0;
            video_busy = 1;
            if (!gfx_enabled) dcache_wb(frame, SCREEN_W * SCREEN_H * 2);
        }

        MARK(2);
        step = 3;
        s16 *samples = audio_buffer();
        u32 got = sound_read_samples(samples, AUDIO_MAX);
        u32 took = ticks() - t0;
        busy += took;
        MARK(3);
#ifdef TEST_RUNS
        if (test) {
            if (gfx_skip && due) { gfx_wait(); picture_complete(); }
            test_push();                                /* the line of the frame before: its picture is complete now */
            test_frames++;
            test_line(&test_next, samples, got, info.flags & GBA_FLAG_QUICK);
            test_pending = 1;
            if (gfx_skip) { gfx_wait(); test_next.picture = test_picture(frame); }
            test_next.soft = (gfx_soft_lines - soft_before) | gfx_why << 8;
            gfx_why = 0;
            if (gfx_check) {
                u32 n = 0, worst = 0;
                gfx_wait();
                for (int i = 0; i < 240 * 160; i++) {
                    u32 a = frame[i] & 0xFFFE, b = check[i] & 0xFFFE;
                    if (a == b) continue;
                    n++;
                    for (int s = 1; s < 16; s += 5) {
                        int d = (int)(a >> s & 31) - (int)(b >> s & 31);
                        if (d < 0) d = -d;
                        if ((u32)d > worst) worst = d;
                    }
                }
                test_next.check = n << 8 | worst;
            }
        }
#endif
        low = test ? NULL : save_busy() ? "SAVING" : frame_counter < 600 ? notice : NULL;
        if (video_busy) video_poll();
        step = 4;
        if (settings & SET_SOFT) audio_soften(got);
        if (turbo && audio_waiting() > AUDIO_FRAME) audio_turbo(got, settings & SET_QUIET);
        else audio_play(got, !test, took / (tick_hz / AUDIO_RATE), !gfx_skip);
#ifdef TEST_RUNS
        for (int i = 0; test && i < 6; i++) { gamepak_idle(); cart_wait(); }        /* about what fits in the time that is left */
        note(3000);
#endif
        step = 5;
        save_step();
        clock_tick();
        fig.frames++;
        if (fig.fresh) {
            fig.fresh = fig.frames = 0;
            fig.since = ticks();
            busy = count = drawn = replaced = 0;
            memset(&gfx_times, 0, sizeof gfx_times);
        }
        if (turbo) turbo_pace();
        else if (!test) pace();

        if (++count >= 60 && (!turbo || ticks() - fig.since > tick_hz)) {                                    /* speed = what the CPU could do without waiting */
            speed = (u32)((u64)tick_hz * count * 100 / busy * 1000 / 59727);
            figures_new(busy);
            /* For the detailed display, tenths of a millisecond a picture: all of the CPU's work and waiting; waiting for the RDP at
             * the end; waiting for it before that; the RSP; the RDP; the part of it that loads textures */
            u32 n = gfx_times.pictures ? gfx_times.pictures : 1, per = tick_hz / 10000, rdp_hz = rdp_clock_hz();
            detail[0] = busy / count / per;
            detail[1] = gfx_times.wait_end / n / per;
            detail[2] = gfx_times.wait_early / n / per;
            detail[3] = gfx_times.rsp / n / (rdp_hz / 10000);
            detail[4] = gfx_times.rdp / n / (rdp_hz / 10000);
            detail[5] = gfx_times.tmem / n / (rdp_hz / 10000);
            memset(&gfx_times, 0, sizeof gfx_times);
            pictures = drawn > replaced ? drawn - replaced : 0;
            busy = count = drawn = replaced = 0;
        }
    }
}
