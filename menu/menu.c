/* The game list. It is a program of its own: the boot code loads it, and it puts a game from the SD card into the cartridge's
 * memory, its save into the save chip, and then the player over itself (n64/chain.S). */
#include "menu.h"
#include "panel.h"
#include "../core/platform.h"
#include "../n64/clock.h"
#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include "libcart/cart.h"
#include <string.h>

#define GAME_AT    0x200000u                            /* in the cartridge; where the carts' menus put it, too */
#define GAME_MAX   0x2000000u
#define FOLDER     "/gPSP64"                            /* on the card, for what this program wants to remember */
#define OLD_FOLDER "/gba64"                             /* its name in test versions before 1.0 */

typedef struct { u32 magic, none, player_at, player_bytes, player_entry, menu_at, menu_bytes, panel_at, panel_bytes; char version[24]; } menu_info_block;
static menu_info_block menu_info ALIGNED(16);

char *strchr(const char *s, int c) { for (; ; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
int video_busy;                                         /* sys.h: nothing of this in here */
void video_poll(void) {}
void platform_stuck(u32 epc, u32 ra, u32 sp) { fatal("STUCK", "at %08x ra %08x", epc, ra); }
static u32 kb(u32 bytes) { return (bytes + 1023) >> 10; }

/* ------------------------------------------------------------------ the SD card */
static FATFS card;
static int card_there, chip_there;
DSTATUS disk_initialize(BYTE d) { return cart_card_init() ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE d) { return 0; }
/* Three tries each. The same sectors once more, that does no harm when writing either. */
#define TRY(what) do { for (int i = 0; i < 3; i++) { if (!(what)) return RES_OK; cart_card_stop(); wait_us(20000); } return RES_ERROR; } while (0)
DRESULT disk_read(BYTE d, BYTE *to, LBA_t at, UINT n) { TRY(cart_card_rd_dram(to, (u32)at, n)); }
static DRESULT one_write(const BYTE *from, u32 at) { TRY(cart_card_wr_dram(from, at, 1)); }
DRESULT disk_write(BYTE d, const BYTE *from, LBA_t at, UINT n)
{
    if (!cart_card_wr_dram(from, (u32)at, n)) return RES_OK;
    cart_card_stop();
    for (UINT i = 0; i < n; i++) if (one_write(from + i * 512, (u32)at + i)) return RES_ERROR;
    return RES_OK;
}
static DRESULT card_to_cart(u32 to, u32 at, u32 n) { TRY(cart_card_rd_cart(to, at, n)); }
DRESULT disk_ioctl(BYTE d, BYTE what, void *p) { return what == CTRL_SYNC ? RES_OK : RES_PARERR; }
DWORD get_fattime(void)
{
    platform_time t;
    platform_get_time(&t);
    return (DWORD)(20 + t.year) << 25 | (DWORD)t.month << 21 | (DWORD)t.day << 16 | t.hour << 11 | t.minute << 5 | t.second >> 1;
}
static const char *why(FRESULT r)
{
    switch (r) {
    case FR_DISK_ERR: return "The card did not answer.";
    case FR_NOT_READY: return "There is no card in the cartridge, or it does not answer.";
    case FR_NO_FILE: case FR_NO_PATH: return "It is not there any more.";
    case FR_DENIED: return "The card or the folder is full.";
    case FR_WRITE_PROTECTED: return "The card is write protected.";
    case FR_NO_FILESYSTEM: return "No FAT32 or exFAT on this card.";
    default: return "The file system on the card may be damaged.";
    }
}
static FRESULT file_get(const char *path, u8 *to, u32 most, u32 *got)
{
    static FIL f;
    UINT n = 0;
    *got = 0;
    FRESULT r = f_open(&f, path, FA_READ);
    if (r) return r;
    r = f_read(&f, to, most, &n);
    f_close(&f);
    *got = n;
    return r;
}
static FRESULT file_put(const char *path, const u8 *from, u32 bytes)
{
    static FIL f;
    UINT n = 0;
    FRESULT r = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS), c;
    if (r) return r;
    r = f_write(&f, from, bytes, &n);
    if (!r && n != bytes) r = FR_DENIED;
    c = f_close(&f);
    return r ? r : c;
}

/* ------------------------------------------------------------------ saves
 * The game writes to the cartridge's save chip, as with every N64 game, and nothing touches the card while it runs. When this
 * program starts the next time, the chip's content goes to a .sav file next to the game, the same kind that other emulators
 * use. A note on the card says what is in the chip. */
static const u32 save_bytes[5] = { 0, 0x8000, 0x2000, 0x10000, 0x20000 };
static u8 chip[CHIP_SIZE] ALIGNED(16), file[CHIP_SIZE] ALIGNED(16), check[CHIP_SIZE] ALIGNED(16);
static struct { char game[600]; u32 sum, type; } note;
static char path[640], path2[640], path3[640];

static u32 sum_of(const u8 *p, u32 n)                   /* CRC-32 */
{
    static u32 table[256];
    u32 c = 0xFFFFFFFF;
    if (!table[1]) for (u32 i = 0; i < 256; i++) { u32 v = i; for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320 : v >> 1; table[i] = v; }
    while (n--) c = c >> 8 ^ table[(c ^ *p++) & 0xFF];
    return ~c;
}
static const char *note_path(void)                      /* one for each kind of cart: each has its own save chip */
{
    static const char *const names[] = { FOLDER "/chip-64drive.txt", FOLDER "/chip-everdrive-x.txt", FOLDER "/chip-everdrive.txt", FOLDER "/chip-sc64.txt" };
    return names[cart_type & 3];
}
static int note_read(void)
{
    u32 n;
    if (file_get(note_path(), file, 700, &n) || n < 24) return 0;
    file[n] = 0;
    u32 v = 0;
    char *p = (char *)file + (!memcmp(file, "gPSP64 1 ", 9) ? 9 : !memcmp(file, "gba64 1 ", 8) ? 8 : n);
    if (!*p) return 0;
    for (int i = 0; i < 8; i++, p++) v = v << 4 | (*p >= 'a' ? *p - 'a' + 10 : *p - '0');
    note.sum = v;
    note.type = p[1] - '0';
    if (note.type < 1 || note.type > 4) return 0;
    p += 3;
    char *e = strchr(p, '\n');
    if (!e || e - p >= (int)sizeof note.game) return 0;
    *e = 0;
    memcpy(note.game, p, e - p + 1);
    return 1;
}
static FRESULT note_write(void)                         /* no game: the chip's content belongs to nobody */
{
    int n = note.type ? snprintf((char *)file, sizeof file, "gPSP64 1 %08x %d %s\n", note.sum, note.type, note.game) : snprintf((char *)file, sizeof file, "gPSP64 1 -\n");
    FRESULT made = f_mkdir(FOLDER);
    if (made && made != FR_EXIST) return made;
    return file_put(note_path(), file, n);
}
static void with_ending(char *to, const char *game, const char *ending)
{
    int n = strlen(game), dot = n;
    for (int i = n; i > 0 && game[i - 1] != '/'; i--) if (game[i - 1] == '.') { dot = i - 1; break; }
    memcpy(to, game, dot);
    memcpy(to + dot, ending, strlen(ending) + 1);
}
static int all_the_same(const u8 *p, u32 n) { while (n > 1 && p[n - 1] == p[0]) n--; return n == 1; }

/* The new file is written and read back first, then the old one is renamed. So there is a good one at any time. */
static FRESULT save_put(const char *game, const u8 *from, u32 bytes)
{
    u32 n;
    with_ending(path, game, ".sav");
    with_ending(path2, game, ".sav.new");
    with_ending(path3, game, ".sav.bak");
    FRESULT r = file_put(path2, from, bytes);
    if (r) { f_unlink(path2); return r; }
    r = file_get(path2, check, sizeof check, &n);
    if (r || n != bytes || memcmp(check, from, bytes)) { f_unlink(path2); return r ? r : FR_DISK_ERR; }
    FILINFO i;
    if (!f_stat(path, &i)) {
        f_unlink(path3);
        if ((r = f_rename(path, path3))) return r;
    }
    return f_rename(path2, path);
}
static const char *last_part(const char *p)
{
    const char *l = p;
    for (; *p; p++) if (*p == '/' && p[1]) l = p + 1;
    return l;
}

/* What the last game has saved goes to the card. 0: not everything went well, and the chip must stay as it is. */
static int saves_home(void)
{
    static char text[900];
    if (!chip_there || !note_read()) return 1;
    u32 n = save_bytes[note.type], have = 0;
    chip_read(chip);
    u32 now = sum_of(chip, n);
    printf("menu: chip %08x, note %08x type %d %s\n", now, note.sum, note.type, note.game);
    if (now == note.sum || all_the_same(chip, n)) return 1;             /* nothing has been saved since */
    with_ending(path, note.game, ".sav");
    memset(file, 0xFF, sizeof file);
    FRESULT r = file_get(path, file, sizeof file, &have);
    if (r && r != FR_NO_FILE && r != FR_NO_PATH) have = 0;
    if (have && sum_of(file, n) == now) { note.sum = now; note_write(); return 1; }     /* it is there */
    if (have && sum_of(file, n) != note.sum) {
        snprintf(text, sizeof text, "%s\n\nIts save file on the card has been changed since you played it here, and so has the save in the cartridge. "
                 "Which one do you want to go on with? The other one is kept with the ending .bak.", last_part(note.game));
        if (!ui_ask("Two saves for one game", text, "the cartridge's", "the card's")) {
            with_ending(path3, note.game, ".sav.bak");
            f_unlink(path3);
            if ((r = file_put(path3, chip, n)) == FR_OK) { note.sum = now; note_write(); return 1; }
        }
    }
    if (note.type == GBA_SAVE_EEPROM && have == 512) n = 512;
    ui_begin();
    ui_wrap(TEXT, NORMAL, 20, 100, "Saving to the SD card…", W - 40);
    ui_fit(SMALL, DIM, 40, 124, last_part(note.game), W - 80);
    ui_end();
    while ((r = save_put(note.game, chip, n))) {
        if (r == FR_NO_PATH || r == FR_NO_FILE) {                       /* the game's folder has gone */
            snprintf(text, sizeof text, FOLDER "/%s", last_part(note.game));
            if (!save_put(text, chip, n)) {
                memcpy(note.game, text, strlen(text) + 1);
                ui_ask("The game has moved", "Its folder is not there any more. The save is now in the folder gPSP64 on the card.", "OK", NULL);
                break;
            }
        }
        f_mount(&card, "", 1);                                          /* forget what could not be written */
        snprintf(text, sizeof text, "%s\n\n%s\n\nThe save is still in the cartridge. It stays there until you start another game.", last_part(note.game), why(r));
        if (!ui_ask("The save did not get to the card", text, "try again", "go on")) return 0;
    }
    note.sum = sum_of(chip, save_bytes[note.type]);
    note_write();
    return 1;
}

/* ------------------------------------------------------------------ the game's facts */
static const struct { char tag[12]; u8 bytes, type; } tags[] = {
    { "FLASH1M_V", 9, GBA_SAVE_FLASH128 }, { "FLASH512_V", 10, GBA_SAVE_FLASH64 }, { "FLASH_V", 7, GBA_SAVE_FLASH64 },
    { "SRAM_F_V", 8, GBA_SAVE_SRAM }, { "SRAM_V", 6, GBA_SAVE_SRAM }, { "EEPROM_V", 8, GBA_SAVE_EEPROM } };
#define PART 0x10000u
static u8 parts[2][PART + 16] ALIGNED(16);

/* Nintendo's libraries leave their names in every game, on 4-byte boundaries. A second one, if there is one, is close by.
 * *clock: there was one for the clock among them. */
static int save_type(u32 at, u32 bytes, int *clock)
{
    int best = -1;
    u32 end = bytes, words[4];
    memcpy(words, "FLASSRAMEEPRSIIR", 16);
    cart_start(parts[0], CART_ROM + at, PART + 16);
    for (u32 o = 0, k = 0; o < end; o += PART, k ^= 1) {
        cart_wait();
        if (o + PART < end) cart_start(parts[!k], CART_ROM + at + o + PART, PART + 16);
        const u32 *p = (u32 *)parts[k], *stop = p + PART / 4;
        for (; p < stop; p++) {
            u32 w = *p;
            if (w != words[0] && w != words[1] && w != words[2] && w != words[3]) continue;
            if (!memcmp(p, "SIIRTC_V", 8)) *clock = 1;
            for (int t = 0; t < 6; t++)
                if (!memcmp(p, tags[t].tag, tags[t].bytes) && (best < 0 || t < best)) {
                    if (best < 0 && o + 0x100000 < end) end = o + 0x100000;
                    best = t;
                }
        }
    }
    cart_wait();
    return best < 0 ? GBA_SAVE_NONE : tags[best].type;
}
static int looks_like_a_game(const u8 *h)               /* the fixed byte, and the sum over title and code */
{
    u8 s = 0x19;
    for (int i = 0xA0; i < 0xBD; i++) s += h[i];
    return h[3] == 0xEA && (h[0xB2] == 0x96 || (u8)(s + h[0xBD]) == 0);
}
static int is(const u8 *h, const char *codes)           /* three letters each */
{
    for (; *codes; codes += 3) if (!memcmp(h + 0xAC, codes, 3)) return 1;
    return 0;
}

static gba_rom_info info;
static u32 settings, settings_at;                       /* SET_... in platform.h; the sector of the card that has them */
static void facts(u32 bytes)
{
    static u8 h[0x100] ALIGNED(16);
    cart_read(h, CART_ROM + GAME_AT, sizeof h);
    memset(&info, 0, sizeof info);
    info.magic = GBA_INFO_MAGIC;
    info.rom_offset = GAME_AT;
    info.rom_size = info.stored_size = (bytes + 0x7FFF) & ~0x7FFFu;
    info.profile_from = info.profile_to = 0xFFFFFFFF;
    info.flags = GBA_FLAG_RAW;
    for (int i = 0; i < 4; i++) info.game_code[i] = h[0xAC + i] >= 32 && h[0xAC + i] < 127 ? h[0xAC + i] : '?';
    for (int i = 0; i < 12 && h[0xA0 + i] >= 32 && h[0xA0 + i] < 127; i++) info.title[i] = h[0xA0 + i];
    /* The third generation of Pokemon games, and what has been made from them: hacks bring their own clock and save code */
    if (is(h, "BPRBPGBPEAXVAXP")) {
        info.save_type = GBA_SAVE_FLASH128;
        if (is(h, "BPEAXVAXP") || bytes > 0x1000000) info.flags |= GBA_FLAG_RTC;
        return;
    }
    int clock = is(h, "U3IU32U33BR4BKA");                               /* others with a clock */
    info.save_type = save_type(GAME_AT, bytes, &clock);
    if (clock) info.flags |= GBA_FLAG_RTC;
}
static void start_player(void) __attribute__((noreturn));
static void start_player(void)
{
    info.menu_at = menu_info.menu_at; info.menu_bytes = menu_info.menu_bytes;
    info.player_at = menu_info.player_at; info.player_bytes = menu_info.player_bytes; info.player_entry = menu_info.player_entry;
    info.panel_at = menu_info.panel_at; info.panel_bytes = menu_info.panel_bytes;
    info.settings = settings; info.settings_at = settings_at;
    printf("menu: %s (%s), %d KB, save %d, flags %x\n", info.title, info.game_code, info.rom_size >> 10, info.save_type, info.flags);
    memcpy((void *)GBA_INFO_MEMORY, &info, sizeof info);
    chain_to(CART_ROM + menu_info.player_at, menu_info.player_bytes, menu_info.player_entry);
}

/* ------------------------------------------------------------------ from the card into the cartridge */
static void progress(const char *name, const char *what, u32 done, u32 all)
{
    ui_begin();
    ui_wrap(TITLE, BRIGHT, 24, 60, name, W - 48);
    ui_box(60, 140, 200, 8, RGB(44, 50, 88));
    if (all) ui_box(60, 140, 8 + (u32)((u64)192 * done / all), 8, RGB(124, 146, 255));
    ui_wrap(SMALL, DIM, 20, 156, what, W - 40);
    ui_wrap(SMALL, DIM, 10, 196, "C-down: Select    Z: L    C-up: turbo    C-right: settings\nHold L + R + Start: back to the list", W - 20);
    ui_end();
}
static DWORD places[0x4000];                            /* where the file is on the card, for up to 8000 pieces */
static FRESULT game_load(const char *game, const char *name, u32 bytes)
{
    static FIL f;
    static char text[80];
    FRESULT r = f_open(&f, game, FA_READ);
    if (r) return r;
    places[0] = sizeof places / sizeof places[0];
    f.cltbl = places;
    r = f_lseek(&f, CREATE_LINKMAP);
    if (r) { f_close(&f); return r; }
    u32 all = (bytes + 511) / 512, done = 0, last_shown = 0;
    printf("menu: %d sectors in %d pieces\n", all, (places[0] - 1) / 2);
    for (DWORD *p = places + 1; p[0] && done < all; p += 2) {
        u32 n = p[0] * card.csize, at = 0;
        LBA_t from = card.database + (LBA_t)(p[1] - 2) * card.csize;
        while (at < n && done < all) {
            u32 now = n - at;
            if (now > 1024) now = 1024;                 /* half a megabyte at a time */
            if (now > all - done) now = all - done;
            if (!done || done - last_shown >= 2048) {
                snprintf(text, sizeof text, "%d of %d MB", done >> 11, (all + 2047) >> 11);
                progress(name, text, done, all);
                last_shown = done;
            }
            if (card_to_cart(CART_ROM + GAME_AT + done * 512, (u32)from + at, now)) { f_close(&f); return FR_DISK_ERR; }
            at += now;
            done += now;
        }
    }
    f.cltbl = NULL;
    /* Is it really there? A few samples, the other way: from the card to memory */
    static u8 a[512] ALIGNED(16), b[512] ALIGNED(16);
    for (u32 i = 0; i < 12 && !r; i++) {
        u32 at = (u32)((u64)(all - 1) * i / 11) * 512, want = bytes - at < 512 ? bytes - at : 512;
        UINT got;
        if ((r = f_lseek(&f, at)) || (r = f_read(&f, a, want, &got))) break;
        cart_read(b, CART_ROM + GAME_AT + at, 512);
        if (got != want || memcmp(a, b, want)) r = FR_INT_ERR;
    }
    f_close(&f);
    return r;
}

/* ------------------------------------------------------------------ the list */
#define MOST 2000
#define ROWS 9
typedef struct { char *name; u32 bytes; u8 folder, saved; } entry;
static entry list[MOST];
static char names[256 * 1024];
static char here[600] = "/";
static int count, too_many;
static FRESULT trouble;                                 /* why there is no list */

static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int before(const entry *a, const entry *b)       /* folders first; 2 before 10 */
{
    if (a->folder != b->folder) return a->folder;
    const u8 *p = (u8 *)a->name, *q = (u8 *)b->name;
    while (*p && *q) {
        if (*p >= '0' && *p <= '9' && *q >= '0' && *q <= '9') {
            u32 m = 0, n = 0;
            while (*p >= '0' && *p <= '9') m = m * 10 + *p++ - '0';
            while (*q >= '0' && *q <= '9') n = n * 10 + *q++ - '0';
            if (m != n) return m < n;
            continue;
        }
        if (low(*p) != low(*q)) return low(*p) < low(*q);
        p++; q++;
    }
    return !*p && *q;
}
static int named(const char *s, const char *name)       /* name: in small letters */
{
    while (*name && low((u8)*s) == *name) s++, name++;
    return !*name && !*s;
}
static int ends(const char *s, const char *with)
{
    int n = strlen(s), m = strlen(with);
    if (n <= m) return 0;
    for (int i = 0; i < m; i++) if (low((u8)s[n - m + i]) != with[i]) return 0;
    return 1;
}
static FRESULT list_read_(void)
{
    static DIR d;
    static FILINFO i;
    char *room = names;
    count = too_many = 0;
    FRESULT r = f_opendir(&d, here);
    if (r) return r;
    while (!(r = f_readdir(&d, &i)) && i.fname[0]) {
        int folder = (i.fattrib & AM_DIR) != 0, n = strlen(i.fname) + 1;
        if (i.fname[0] == '.' || i.fattrib & (AM_HID | AM_SYS)) continue;
        if (folder && here[1] == 0 && (ends(i.fname, "ed64") || named(i.fname, "ed64") || named(i.fname, "gpsp64") || named(i.fname, "gba64") || named(i.fname, "menu"))) continue;
        if (!folder && !ends(i.fname, ".gba")) continue;
        if (count == MOST || room + n > names + sizeof names) { too_many = 1; break; }
        memcpy(room, i.fname, n);
        list[count++] = (entry){ room, i.fsize > 0xFFFFFFFF ? 0xFFFFFFFF : (u32)i.fsize, folder, 0 };
        room += n;
    }
    f_closedir(&d);
    if (r) return r;
    for (int gap = count / 2; gap; gap /= 2)
        for (int k = gap; k < count; k++) {
            entry e = list[k];
            int m = k;
            for (; m >= gap && before(&e, &list[m - gap]); m -= gap) list[m] = list[m - gap];
            list[m] = e;
        }
    /* Which games have a save file? One look through the folder is quicker than asking for each. */
    if (count && !f_opendir(&d, here)) {
        while (!f_readdir(&d, &i) && i.fname[0]) {
            if (i.fattrib & AM_DIR || !ends(i.fname, ".sav")) continue;
            int n = strlen(i.fname) - 4;
            for (int k = 0; k < count; k++) {
                if (list[k].folder || (int)strlen(list[k].name) != n + 4) continue;
                int m = 0;
                while (m < n && low((u8)list[k].name[m]) == low((u8)i.fname[m])) m++;
                if (m == n) { list[k].saved = 1; break; }
            }
        }
        f_closedir(&d);
    }
    return FR_OK;
}
static FRESULT list_read(void) { return trouble = list_read_(); }
static void full_path(char *to, const char *name) { snprintf(to, 600, here[1] ? "%s/%s" : "%s%s", here, name); }

static void list_draw(int at, int top, u32 beat)
{
    static char text[64];
    ui_begin();
    int x = ui_text(TITLE, BRIGHT, 14, 8, "gPSP64", -1, 0, W);
    ui_text(SMALL, DIM, x + 8, 15, menu_info.version, -1, 0, W);
    if (clock_present()) {
        platform_time t;
        platform_get_time(&t);
        snprintf(text, sizeof text, "%02d:%02d", t.hour, t.minute);
        ui_text(SMALL, DIM, W - 14 - ui_width(SMALL, text, -1), 15, text, -1, 0, W);
    }
    ui_fit(SMALL, ACCENT, 14, 32, here[1] ? here + 1 : "SD card", 220);
    if (count) {
        snprintf(text, sizeof text, "%d / %d", at + 1, count);
        ui_text(SMALL, DIM, W - 14 - ui_width(SMALL, text, -1), 32, text, -1, 0, W);
    } else {
        ui_wrap(TEXT, NORMAL, 30, 100, trouble ? why(trouble) : "No .gba files in this folder.\nCopy your games to the SD card.", W - 60);
    }
    for (int k = 0; k < ROWS && top + k < count; k++) {
        const entry *e = &list[top + k];
        int y = 50 + k * 18, chosen = top + k == at, right = W - 24, room;
        if (chosen) { ui_box(8, y - 1, W - 22, 18, RGB(52, 62, 124)); ui_box(8, y + 2, 3, 12, RGB(143, 163, 255)); }
        if (!e->folder) {
            snprintf(text, sizeof text, e->bytes >= 1 << 20 ? "%d MB" : "%d KB", e->bytes >= 1 << 20 ? (e->bytes + 0x7FFFF) >> 20 : kb(e->bytes));
            ui_text(SMALL, chosen ? NORMAL : DIM, right - ui_width(SMALL, text, -1), y + 1, text, -1, 0, W);
            right -= 40;
            if (e->saved) ui_text(SMALL, ACCENT, right - ui_width(SMALL, "Save", -1), y + 1, "Save", -1, 0, W);
            right -= 32;
        } else {
            ui_text(TEXT, ACCENT, right - ui_width(TEXT, ">", -1) - 2, y - 1, ">", -1, 0, W);
            right -= 20;
        }
        x = 18;
        room = right - x;
        int bytes = strlen(e->name) - (e->folder ? 0 : 4), w = ui_width(TEXT, e->name, bytes);
        int ink = chosen ? BRIGHT : e->folder ? ACCENT : NORMAL;
        if (w <= room) ui_text(TEXT, ink, x, y - 1, e->name, bytes, 0, W);
        else if (chosen && beat > 60) {                 /* a long name moves past, after a second */
            int way = w - room + 24, step = (beat - 60) / 2 % (way + 60);
            ui_text(TEXT, ink, x - (step < way ? step : way), y - 1, e->name, bytes, x, right);
        } else {
            static char cut[300];
            if (bytes > 299) bytes = 299;
            memcpy(cut, e->name, bytes);
            cut[bytes] = 0;
            ui_fit(TEXT, ink, x, y - 1, cut, room);
        }
    }
    if (count > ROWS) {
        int all = ROWS * 18 - 2, h = all * ROWS / count;
        if (h < 10) h = 10;
        ui_box(W - 9, 50, 3, all, RGB(38, 43, 74));
        ui_box(W - 9, 50 + (all - h) * top / (count - ROWS), 3, h, RGB(110, 124, 196));
    }
    x = 14;
    x = ui_text(SMALL, ACCENT, x, 219, "A", -1, 0, W) + 4; x = ui_text(SMALL, DIM, x, 219, "open", -1, 0, W) + 14;
    if (here[1]) { x = ui_text(SMALL, ACCENT, x, 219, "B", -1, 0, W) + 4; x = ui_text(SMALL, DIM, x, 219, "back", -1, 0, W) + 14; }
    if (count > ROWS) { x = ui_text(SMALL, ACCENT, x, 219, "L R", -1, 0, W) + 4; x = ui_text(SMALL, DIM, x, 219, "page", -1, 0, W) + 14; }
    x = ui_text(SMALL, ACCENT, x, 219, "C-right", -1, 0, W) + 4; x = ui_text(SMALL, DIM, x, 219, "settings", -1, 0, W) + 14;
    if (!chip_there) ui_text(SMALL, WARN, W - 14 - ui_width(SMALL, "no save memory", -1), 219, "no save memory", -1, 0, W);
    ui_end();
}

/* Everything between choosing a game and playing it. Comes back if something is not right. */
static void game_start(const entry *e)
{
    static char game[600], title[260], text[700];
    static u8 h[0x100] ALIGNED(16);
    u32 n;
    full_path(game, e->name);
    int bytes = strlen(e->name) - 4;
    if (bytes > 255) bytes = 255;
    memcpy(title, e->name, bytes);
    title[bytes] = 0;
    FRESULT r = file_get(game, h, sizeof h, &n);
    if (r) { ui_ask("The game cannot be read", why(r), "OK", NULL); return; }
    if (e->bytes > GAME_MAX || n < sizeof h || !looks_like_a_game(h)) {
        ui_ask("Not a GBA game", e->bytes > GAME_MAX ? "This file is larger than 32 MB." : "The beginning of this file does not look like a GBA game. It may be damaged, or packed.", "OK", NULL);
        return;
    }
    if (!saves_home()) {                                /* the last game's save is only in the chip */
        snprintf(text, sizeof text, "The save of\n%s\ncould not be written to the SD card. It is lost if you start a game with a save now.", last_part(note.game));
        if (!ui_ask("Start all the same?", text, "start, lose that save", "back")) return;
    }
    r = game_load(game, title, e->bytes);
    if (r) {
        ui_ask("The game did not load", r == FR_INT_ERR ? "What is in the cartridge is not what is on the card." : r == FR_NOT_ENOUGH_CORE ?
               "The file lies on the card in too many pieces. Copy it to the card again." : why(r), "OK", NULL);
        return;
    }
    progress(title, "Looking at the game", 1, 1);
    facts(e->bytes);
    if (info.save_type && chip_there) {
        progress(title, "Getting the save", 1, 1);
        with_ending(path, game, ".sav");
        static u8 save[CHIP_SIZE] ALIGNED(16);
        memset(save, 0xFF, sizeof save);
        r = file_get(path, save, sizeof save, &n);
        if (r && r != FR_NO_FILE) { ui_ask("The save cannot be read", why(r), "OK", NULL); return; }
        chip_read(chip);
        memset(&note, 0, sizeof note);
        FRESULT w = note_write();                       /* first: from now on the chip is nobody's */
        if (!w && !chip_write(save, chip)) { ui_ask("The save did not get into the cartridge", "The save memory did not take it. The save file on the card is unchanged.", "OK", NULL); return; }
        note.sum = sum_of(save, save_bytes[info.save_type]);
        note.type = info.save_type;
        memcpy(note.game, game, strlen(game) + 1);
        if (!w) w = note_write();
        if (w) {
            f_mount(&card, "", 1);
            snprintf(text, sizeof text, "%s\n\nIf you play now, your progress will not get to the card.", why(w));
            if (!ui_ask("The card cannot be written to", text, "play without saving", "back")) return;
            info.save_type = GBA_SAVE_NONE;
        }
    }
    snprintf((char *)file, sizeof file, "%s\n%s\n", here, e->name);
    file_put(FOLDER "/last.txt", file, strlen((char *)file));
    f_unmount("");
    cart_exit();
    start_player();
}

/* The settings are one sector of a file. The player changes them while a game runs, without knowing the file system: it is told where that
 * sector is (settings_at), and only writes there while nothing else uses the card. */
#define SETTINGS_FILE FOLDER "/settings.txt"
static u32 from_game;                                   /* from the player, when a game has been left for the list */
static void settings_find(void)
{
    static FIL f;
    static u8 text[512] ALIGNED(16);
    u32 n = 0;
    settings_at = 0;
    if (!file_get(SETTINGS_FILE, text, sizeof text, &n)) settings = settings_read(text, n);
    if (from_game & 0x80000000u) { settings = from_game & 0x7FFFFFFF; n = 0; }         /* they may have been changed without going to the card */
    if (n != 512) {                                     /* none yet */
        settings_text(text, settings);
        f_mkdir(FOLDER);
        if (file_put(SETTINGS_FILE, text, 512)) { f_mount(&card, "", 1); return; }
    }
    if (f_open(&f, SETTINGS_FILE, FA_READ)) return;
    if (f_size(&f) == 512 && f.obj.sclust >= 2) settings_at = (u32)(card.database + (LBA_t)(f.obj.sclust - 2) * card.csize);
    f_close(&f);
}
static void settings_change(void)
{
    static u8 text[512] ALIGNED(16);
    panel_call c = { settings, 0, 0, 0 };
    settings_menu(&c, 0);
    if (c.settings == settings) return;
    settings = c.settings;
    settings_text(text, settings);
    if (settings_at) disk_write(0, text, settings_at, 1);
}

static int last_place(void)                             /* where the last game was started; which one it was */
{
    u32 n;
    if (!file_get(FOLDER "/last.txt", file, 1200, &n)) {
        file[n] = 0;
        char *folder = (char *)file, *e = strchr(folder, '\n');
        if (e && e - folder < 600) {
            char *name = e + 1, *e2 = strchr(name, '\n');
            *e = 0;
            if (e2) *e2 = 0;
            memcpy(here, folder, strlen(folder) + 1);
            static char wanted[300];
            snprintf(wanted, sizeof wanted, "%s", name);
            if (!list_read()) { for (int i = 0; i < count; i++) if (!strcmp(list[i].name, wanted)) return i; return 0; }
        }
    }
    memcpy(here, "/", 2);                               /* a folder "gba", however it is written, or else the top one */
    if (!list_read())
        for (int i = 0; i < count; i++)
            if (list[i].folder && (!list[i].name[3]) && low(list[i].name[0]) == 'g' && low(list[i].name[1]) == 'b' && low(list[i].name[2]) == 'a') {
                here[0] = '/';
                memcpy(here + 1, list[i].name, 4);
                if (list_read()) { here[1] = 0; list_read(); }
                break;
            }
    return 0;
}

static void browse(void) __attribute__((noreturn));
static void browse(void)
{
    static char wanted[300];
    int at = last_place(), top = 0, again = 1, minute = -1;
    u32 beat = 0;
    for (;;) {
        if (at >= count) at = count ? count - 1 : 0;
        if (at < top) top = at;
        if (at >= top + ROWS) top = at - ROWS + 1;
        if (top > count - ROWS) top = count > ROWS ? count - ROWS : 0;
        platform_time t;
        platform_get_time(&t);
        beat++;
        /* Drawn again only if there is something new: a key, the clock, or a long name that moves past */
        if (again || t.minute != minute || (beat > 60 && beat % 2 == 0 && count && !list[at].folder && ui_width(TEXT, list[at].name, -1) > 180)) {
            list_draw(at, top, beat);
            minute = t.minute;
            again = 0;
        } else ui_field();
        u32 k = ui_keys();
        if (!k) continue;
        beat = 0;
        again = 1;
        if (k & KEY_CR) { settings_change(); continue; }
        int was = at;
        if (k & KEY_DOWN) at = at + 1 < count ? at + 1 : 0;
        if (k & KEY_UP) at = at ? at - 1 : count - 1;
        if (k & (KEY_RIGHT | KEY_R)) at = at + ROWS < count ? at + ROWS : count - 1;
        if (k & (KEY_LEFT | KEY_L | KEY_Z)) at = at > ROWS ? at - ROWS : 0;
        if (at < 0) at = 0;
        if (at != was) continue;
        FRESULT r = FR_OK;
        if (k & (KEY_A | KEY_START) && count) {
            if (list[at].folder) {
                char next[600];
                if (strlen(here) + strlen(list[at].name) > 500) continue;
                full_path(next, list[at].name);
                memcpy(here, next, strlen(next) + 1);
                r = list_read();
                at = top = 0;
            } else {
                game_start(&list[at]);
                f_mount(&card, "", 1);
                r = list_read();
            }
        } else if (k & KEY_B && here[1]) {
            const char *name = last_part(here);
            snprintf(wanted, sizeof wanted, "%s", name);
            here[name - here > 1 ? name - here - 1 : 1] = 0;
            r = list_read();
            for (at = 0; at < count && strcmp(list[at].name, wanted); at++) {}
            if (at == count) at = 0;
        }
        if (r) {
            ui_ask("The folder cannot be read", why(r), "OK", NULL);
            here[1] = 0;
            if (list_read()) count = 0;
            at = top = 0;
        }
    }
}

int main(void)
{
    gba_rom_info *left = (gba_rom_info *)GBA_INFO_MEMORY;
    if (left->magic == GBA_INFO_MAGIC) from_game = left->settings;
    left->magic = 0;
    sys_init();
    video_init();
    cart_read(&menu_info, CART_ROM + GBA_INFO_OFFSET, sizeof menu_info);
    if (boot_memsize < 0x800000)
        fatal("EXPANSION PAK NEEDED", "gPSP64 needs 8 MB of memory. On the Analogue 3D, switch on the Virtual Expansion Pak.");
    if (menu_info.magic != 0x4742414Cu) fatal("THIS FILE IS DAMAGED", "Copy it to the card again.");
    time_calibrate();
    clock_init();
    ui_init();

    chip_there = chip_find();
    for (;;) {
        const char *text = NULL;
        FRESULT r;
        if (cart_init() < 0)
            text = "This cartridge is not one whose SD card I can read. That works with the EverDrive 64 X5, X7, V2.5 and V3, the SummerCart64 and the 64drive.";
        else if ((r = f_mount(&card, "", 1))) text = why(r);
        else break;
        if (!ui_ask("No SD card", text, "try again", NULL)) continue;
    }
    card_there = 1;
    if (f_stat(FOLDER, NULL) == FR_NO_FILE) f_rename(OLD_FOLDER, FOLDER);
    saves_home();
    settings_find();
    browse();
}
