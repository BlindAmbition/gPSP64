/* The same core on a PC, for reference: host GAME.gba FRAMES LOG [options]
 *   save=N rtc=N flags=N    as in the builder      script=FILE   lines "from to buttons [every]"
 *   sav=FILE                what the save chip holds at the start     clock=DAYS,MINUTES   since 1 Jan 2000, at power-on
 *   shots=PREFIX every=N from=N at=N,N,...         writes PREFIX00123.ppm                    */
#include "../core/common.h"
#include "../core/platform.h"
#include "testlog.h"
#include <stdio.h>

extern u32 sound_frequency, sound_freq_bits;
static gba_rom_info info;
static u8 *rom;
static u32 rom_len, clock_days = 26 * 365 + 7, clock_minutes = 720;

void platform_read_rom(void *dst, uint32_t offset, uint32_t len)
{
    memset(dst, 0xFF, len);
    if (offset < rom_len) memcpy(dst, rom + offset, rom_len - offset < len ? rom_len - offset : len);
}
void platform_get_time(platform_time *t)
{
    extern u32 frame_counter;
    static const u8 month_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    u32 s = clock_minutes * 60 + frame_counter / 60, days = clock_days + s / 86400, y = 0, m = 0;
    s %= 86400;
    t->weekday = (days + 6) % 7;
    while (days >= 365u + (y % 4 == 0)) { days -= 365 + (y % 4 == 0); y++; }
    while (days >= month_days[m] + (u32)(m == 1 && y % 4 == 0)) { days -= month_days[m] + (m == 1 && y % 4 == 0); m++; }
    t->year = y; t->month = m + 1; t->day = days + 1;
    t->hour = s / 3600; t->minute = s / 60 % 60; t->second = s % 60;
}
void platform_sync_code(void *start, void *end) { (void)start; (void)end; }

static void shot(const char *name, const u16 *p)
{
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6 240 160 255\n");
    for (int i = 0; i < 240 * 160; i++) {
        u32 r = p[i] >> 11, g = p[i] >> 6 & 31, b = p[i] >> 1 & 31;
        u8 c[3] = { r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2 };
        fwrite(c, 1, 3, f);
    }
    fclose(f);
}

static FILE *rec;                                                                /* rec=FILE: the sound, 32768 Hz stereo */
int main(int argc, char **argv)
{
    static u16 screen[240 * 161];
    static s16 samples[4096];
    static gba_script_step script[GBA_SCRIPT_MAX];
    const char *shots = NULL, *sav = NULL, *at = NULL, *dump = NULL;             /* dump=FILE: EWRAM and IWRAM at the end */
    int every = 60, from = 0, frames = atoi(argv[2]);
    FILE *f = fopen(argv[1], "rb");
    rom = malloc(32 << 20);
    rom_len = fread(rom, 1, 32 << 20, f);
    fclose(f);
    info.rom_size = info.stored_size = rom_len;
    memcpy(info.game_code, rom + 0xAC, 4);
    u32 pages = 196;
    for (int i = 4; i < argc; i++) {
        char *v = strchr(argv[i], '=');
        *v++ = 0;
        if (!strcmp(argv[i], "save")) info.save_type = atoi(v);
        if (!strcmp(argv[i], "rtc")) info.flags |= atoi(v) ? GBA_FLAG_RTC : 0;
        if (!strcmp(argv[i], "pages")) pages = atoi(v);
        if (!strcmp(argv[i], "shots")) shots = v;
        if (!strcmp(argv[i], "every")) every = atoi(v);
        if (!strcmp(argv[i], "sav")) sav = v;
        if (!strcmp(argv[i], "at")) at = v;
        if (!strcmp(argv[i], "clock")) sscanf(v, "%u,%u", &clock_days, &clock_minutes);
        if (!strcmp(argv[i], "dump")) dump = v;
        if (!strcmp(argv[i], "rec")) rec = fopen(v, "wb");
        if (!strcmp(argv[i], "from")) from = atoi(v);
        if (!strcmp(argv[i], "script")) {
            unsigned n = 0;
            char line[200];
            FILE *s = fopen(v, "r");
            while (fgets(line, sizeof line, s)) {
                unsigned a, b, c, every = 0;
                if (sscanf(line, "%u %u %x %u", &a, &b, &c, &every) >= 3) script[n++] = (gba_script_step){ a, b, c, every };
            }
            fclose(s);
        }
    }
    u8 *pool = aligned_alloc(32768, pages * 32768);
    init_gamepak_buffer(pool, pages);
    f = fopen(BIOS, "rb");
    if (fread(bios_rom, 1, 16384, f) != 16384) return 1;
    fclose(f);
    load_gamepak(&info);
    memset(gamepak_backup, 0xFF, 128 * 1024);
    if (sav) {
        FILE *s = fopen(sav, "rb");
        if (!s || fread(gamepak_backup, 1, 128 * 1024, s) < 512) return 1;
        fclose(s);
    }
    dynarec_enable = 0;
    sound_frequency = 32768;
    sound_freq_bits = 15;
    gba_screen_pixels = screen;
    init_sound();
    reset_gba();
    FILE *log = fopen(argv[3], "wb");
#ifdef COUNT_INSTRUCTIONS
    extern u32 instructions_run[16];
#endif
    for (int n = 0; n < frames; n++) {
        update_input(test_buttons(script, frame_counter));
        clear_gamepak_stickybits();
        execute_arm(execute_cycles);
        u32 got = sound_read_samples(samples, 1000);
        if (rec) fwrite(samples, 4, got, rec);
        gba_test_line l;
        test_line(&l, samples, got, 0);
        l.picture = test_picture(screen);
        fwrite(&l, sizeof l, 1, log);
#ifdef COUNT_INSTRUCTIONS
        if (n % every == 0) printf("frame %4d: BIOS %6u  EWRAM %6u  IWRAM %6u  ROM %6u\n", n, instructions_run[0], instructions_run[2],
                                   instructions_run[3], instructions_run[8] + instructions_run[9]);
        memset(instructions_run, 0, sizeof instructions_run);
#endif
        int wanted = !at && n >= from && (n - from) % every == 0;
        for (const char *p = at; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) wanted |= atoi(p) == n;
        if (shots && wanted) {
            char name[300];
            snprintf(name, sizeof name, "%s%05d.ppm", shots, n);
            shot(name, screen);
        }
    }
    fclose(log);
    if (dump) {
        FILE *d = fopen(dump, "wb");
        fwrite(ewram, 1, 0x40000, d);
        fwrite(iwram + 0x8000, 1, 0x8000, d);
        fwrite(reg, 4, 64, d);
        extern u32 cpu_ticks;
        fwrite(&cpu_ticks, 4, 1, d);
#ifdef TRACE_EVENTS
        extern u32 trace_log[8192], trace_count;
        fwrite(&trace_count, 4, 1, d);
        fwrite(trace_log, 4, 8192, d);
#endif
        fclose(d);
    }
    return 0;
}
