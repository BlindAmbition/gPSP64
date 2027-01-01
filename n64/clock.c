/* Date and time: read once from the cart's clock chip, then kept by the CPU's own counter. */
#include "sys.h"
#include "clock.h"

static int present;
static u32 base_days, base_secs;            /* days since 1 Jan 2000, seconds into the day */
static u64 run_ticks;
static u32 last_tick;

static u32 bcd(u8 v) { return (v >> 4) * 10 + (v & 15); }
static int leap(u32 y) { return y % 4 == 0; }                           /* right from 2000 to 2099 */
static const u8 month_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

void clock_tick(void)                       /* at least once a minute: the counter wraps after about 90 seconds */
{
    u32 now = ticks();
    run_ticks += now - last_tick;
    last_tick = now;
}

void clock_init(void)
{
    static const u8 ask[64] = { 0, 0, 0, 0, 1, 3, 6, 0xFF, 0xFF, 0xFF, 0xFE, [63] = 1 };
    static const u8 get[64] = { 0, 0, 0, 0, 2, 9, 7, 2, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, [63] = 1 };
    u8 o[64];
    last_tick = ticks();
    run_ticks = 0;
    present = pif_exec(ask, o) && !(o[5] & 0xC0) && o[7] == 0 && o[8] == 0x10 && pif_exec(get, o) && !(o[5] & 0xC0);
    if (present) {
        u32 sec = bcd(o[8]), min = bcd(o[9]), hour = bcd(o[10] & 0x7F), day = bcd(o[11]), mon = bcd(o[13]), year = bcd(o[14]);
        if (sec > 59 || min > 59 || hour > 23 || day < 1 || day > 31 || mon < 1 || mon > 12) { present = 0; }
        else {
            base_days = day - 1;
            for (u32 y = 0; y < year; y++) base_days += 365 + leap(y);
            for (u32 m = 0; m + 1 < mon; m++) base_days += month_days[m] + (m == 1 && leap(year));
            base_secs = hour * 3600 + min * 60 + sec;
        }
    }
    if (!present) { base_days = 26 * 365 + 7; base_secs = 12 * 3600; }  /* 1 Jan 2026, noon */
}
int clock_present(void) { return present; }

void platform_get_time(platform_time *t)
{
    clock_tick();
#ifdef TEST_RUNS
    extern u32 frame_counter, test_days, test_minutes, test_back;                  /* the same time on every run */
    base_days = test_days;
    base_secs = test_minutes * 60;
    run_ticks = (u64)((frame_counter - test_back) / 60) * tick_hz;
#endif
    u32 secs = base_secs + (u32)(run_ticks / tick_hz), days = base_days + secs / 86400, y = 0, m = 0;
    secs %= 86400;
    t->weekday = (days + 6) % 7;                                        /* 1 Jan 2000 was a Saturday */
    while (days >= 365u + leap(y)) { days -= 365 + leap(y); y++; }
    while (days >= month_days[m] + (u32)(m == 1 && leap(y))) { days -= month_days[m] + (m == 1 && leap(y)); m++; }
    t->year = y % 100;
    t->month = m + 1;
    t->day = days + 1;
    t->hour = secs / 3600;
    t->minute = secs / 60 % 60;
    t->second = secs % 60;
}
