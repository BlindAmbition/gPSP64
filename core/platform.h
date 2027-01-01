/* What the emulator core needs from the machine it runs on. */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>

/* Written into the N64 ROM by the builder, which has the whole GBA ROM at hand to look through. */
#define GBA_INFO_MAGIC    0x47424136u       /* "GBA6" */
#define GBA_INFO_OFFSET   0x000FFF00u       /* in the N64 ROM */
#define GBA_INFO_MEMORY   0x80000200u       /* or here in memory, from our own menu (menu/), which then starts the player */

#define GBA_SAVE_NONE     0
#define GBA_SAVE_SRAM     1
#define GBA_SAVE_EEPROM   2
#define GBA_SAVE_FLASH64  3
#define GBA_SAVE_FLASH128 4

#define GBA_FLAG_RTC      1
#define GBA_FLAG_INTERP   2                 /* test builds: use the plain interpreter */
#define GBA_FLAG_TEST     4                 /* test builds: no frame limit, no overlay */
#define GBA_FLAG_SOFT     16                /* no RDP: gpSP's own renderer draws everything */
#define GBA_FLAG_CHECK    32                /* test builds: draw with both and compare */
#define GBA_FLAG_NO_RSP   64                /* the CPU prepares the RDP's commands, not the RSP */
#define GBA_FLAG_STOP     128               /* test builds: stop for good at frame profile_to */
#define GBA_FLAG_SPEED    256               /* show the line of figures from the start */
#define GBA_FLAG_SKIP     512               /* test builds: draw only every second frame */
#define GBA_FLAG_EMPTY    1024              /* test builds: throw away all translated code every few frames */
#define GBA_FLAG_DETAIL 2048    /* and where the time goes */
#define GBA_FLAG_VERIFY 4096                /* read the whole game once and compare the sums before it starts */
#define GBA_FLAG_RAW 8192                   /* the game is in the cartridge as it is, a plain .gba file: no words turned round, no sums */
#define GBA_FLAG_STATE    16384             /* test builds: a save state at frame profile_from, back to it at profile_to */
#define GBA_FLAG_QUICK    8                 /* test builds: leave memory out of the log */

typedef struct
{
  uint32_t magic;
  uint32_t rom_offset;                      /* of the GBA ROM in the N64 ROM; stored as 32-bit words */
  uint32_t rom_size;
  uint32_t stored_size;                     /* the rest, up to rom_size, is empty (0xFF) and not in the file */
  uint32_t save_type;
  uint32_t flags;
  char game_code[8];                        /* zero terminated */
  char title[16];
  uint32_t profile_from, profile_to;        /* test builds: frames to profile */
  uint32_t menu_at, menu_bytes;             /* where our own menu is in the N64 ROM, if it has started the game */
  uint32_t sums[32];                        /* one for every MB of the file: a += word, b += a; then b ^ (a << 16 | a >> 16) */
  /* Only from our own menu: */
  uint32_t player_at, player_bytes, player_entry;       /* to start the game again */
  uint32_t panel_at, panel_bytes;           /* the settings (menu/panel.c), a piece of program for the place of the drawing lists */
  uint32_t settings;                        /* SET_... */
  uint32_t settings_at;                     /* the sector of the SD card that keeps them. 0: none */
  uint32_t game_stamp;                      /* date and time of the game's file, as FAT has them */
  uint32_t last_sum;                        /* CRC-32 of last.txt, which says which file it is. 0: it could not be written */
} gba_rom_info;

#define SET_SPEED(s)   ((s) & 3)            /* turbo: 0 as fast as it goes, 1 150 %, 2 200 %, 3 300 % */
#define SET_QUIET      8                    /* turbo without sound */
#define SET_SHARP      16                   /* the picture in whole dots, smaller */
#define SET_SOFT       128                  /* sound without the highest notes, and with less of the hiss that 8-bit samples have */
#define SET_COLOURS(s) ((s) >> 8 & 3)       /* 0 a little darker and quieter, 1 like the GBA's own screen, 2 as the numbers are */
#define SET_SCREEN(s)  ((s) >> 10 & 3)      /* 0 clean, 1 with scan lines, 2 like an old TV: gfx_screen() */
#define SET_FIGURES(s) ((s) >> 5 & 3)       /* 1 a line at the bottom: how the console copes; 2 and where the time goes */

/* Test runs: which buttons are down in which frames. Behind the game. */
#define GBA_SCRIPT_MAX    1024
typedef struct { uint16_t from, to, buttons, every; } gba_script_step;      /* every: 0 = held, n = tapped once in n frames; to = 0 ends the list,
                                                                               then from = days since 1 Jan 2000, buttons = minutes: the clock at power-on */

/* Test runs: one line per frame, compared with the same core running on a PC. */
typedef struct { uint32_t picture, sound, memory, check, soft; } gba_test_line;   /* check: pixels that differ << 8 | worst difference */

typedef struct
{
  uint8_t year;                             /* 0-99 */
  uint8_t month;                            /* 1-12 */
  uint8_t day;                              /* 1-31 */
  uint8_t weekday;                          /* 0-6, 0 = Sunday */
  uint8_t hour, minute, second;
} platform_time;

#ifdef __cplusplus
extern "C" {
#endif
void platform_read_rom(void *dst, uint32_t offset, uint32_t len);   /* GBA ROM words; dst 16-byte aligned */
void platform_rom_start(void *dst, uint32_t offset, uint32_t len);  /* the same, but does not wait for it... */
int  platform_rom_busy(void);                                       /* ...until this is 0 */
void platform_rom_wait(void);
void gamepak_idle(void);                                            /* gba_memory.c: call this while waiting */
void platform_get_time(platform_time *t);
void platform_sync_code(void *start, void *end);                    /* freshly written code: data cache out, instruction cache in */
int  printf(const char *fmt, ...);
#ifdef N64
void fatal(const char *title, const char *fmt, ...) __attribute__((noreturn));
void crash(uint32_t epc, uint32_t cause, uint32_t address, uint32_t ra, uint32_t sp) __attribute__((noreturn));
void platform_stuck(uint32_t epc, uint32_t ra, uint32_t sp) __attribute__((noreturn));      /* the timer went off, see n64/sys.h */
#endif
#ifdef __cplusplus
}
#endif

#endif
