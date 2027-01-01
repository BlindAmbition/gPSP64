/* Save states on the SD card: /gPSP64/states/NAME.state1 to .state3. What they consist of is the player's business, see core/state.h: a list of small
 * pieces with names, and a few big ones that go to the card straight from where they are. The game stands still, so nothing changes meanwhile.
 *   512 bytes   state_head
 *   small ones, filled up to a multiple of 512
 *   big ones
 * A new one is written under another name first. So there is a good one at any time, also when the console is switched off. */
#include "menu.h"
#include "states.h"
#include "disk.h"
#include "../core/state.h"
#include "libcart/cart.h"
#include <string.h>

#define MAGIC "gPSP64S1"
typedef struct {
    char magic[8];
    u32 game_bytes, game_stamp;                         /* its size, and the date of its file: a hack gets new versions, and their states do not fit each other */
    char game_code[8];
    u32 small, big;                                     /* bytes */
    u32 sum;                                            /* CRC-32 of what follows these 512 bytes */
    platform_time saved;
    u8 none[512 - 8 - 8 - 8 - 12 - sizeof(platform_time) - 4];
    u32 head_sum;                                       /* of the 508 before */
} state_head;
_Static_assert(sizeof(state_head) == 512, "one sector");

static const gba_rom_info *game;
static FATFS card;
static int open;
static struct { u8 there, fits; platform_time saved; } slots[SLOTS];
static state_head head ALIGNED(16);
static u8 small[STATE_SMALL_MOST] ALIGNED(16);
static char name[300], path[400], path2[400], text[500];

void states_begin(const gba_rom_info *g) { game = g; open = 0; }
void states_end(void)
{
    if (!open) return;
    f_unmount("");
    cart_exit();
    open = 0;
}
static int sorry(const char *what, const char *reason) { ui_ask(what, reason, "OK", NULL); return 0; }
static void path_of(char *to, int slot, const char *more) { snprintf(to, sizeof path, FOLDER "/states/%s.state%d%s", name, slot + 1, more); }

static FRESULT head_read(int slot, FIL *f)              /* f stays open if all is well */
{
    UINT n = 0;
    path_of(path, slot, "");
    FRESULT r = f_open(f, path, FA_READ);
    if (r) return r;
    r = f_read(f, &head, sizeof head, &n);
    if (!r && (n != sizeof head || memcmp(head.magic, MAGIC, 8) || head.head_sum != sum_of((u8 *)&head, 508))) r = FR_INVALID_OBJECT;
    if (r) f_close(f);
    return r;
}
int states_look(void)
{
    static FIL f;
    u32 n;
    FRESULT r;
    if (open) return 1;
    if (!game || !game->last_sum) return sorry("No save states", "The card could not be written to when this game was started.");
    if (cart_init() < 0) return sorry("No save states", "The cartridge does not answer.");
    open = 1;
    if ((r = f_mount(&card, "", 1)) || (r = file_get(FOLDER "/last.txt", small, 1200, &n))) { states_end(); return sorry("No save states", why(r)); }
    /* Which file is it? The list has written that down when it started the game */
    small[n] = 0;
    char *p = strchr((char *)small, '\n'), *e = p ? strchr(p + 1, '\n') : NULL;
    if (!e || sum_of(small, n) != game->last_sum || e - p < 6 || e - p > (int)sizeof name) { states_end(); return sorry("No save states", "The card is not the one that this game came from."); }
    memcpy(name, p + 1, e - p - 5);                     /* without .gba */
    name[e - p - 5] = 0;
    for (int i = 0; i < SLOTS; i++) {
        memset(&slots[i], 0, sizeof slots[i]);
        r = head_read(i, &f);
        if (r == FR_NO_FILE || r == FR_NO_PATH) continue;
        slots[i].there = 1;
        if (r) continue;
        slots[i].fits = 1;
        slots[i].saved = head.saved;
        f_close(&f);
    }
    return 1;
}
static u32 when(const platform_time *t) { return ((((u32)t->year * 12 + t->month) * 31 + t->day) * 24 + t->hour) * 3600 + t->minute * 60 + t->second; }
int states_newest(void)
{
    int best = 0;
    for (int i = 1; i < SLOTS; i++) if (slots[i].fits && (!slots[best].fits || when(&slots[i].saved) > when(&slots[best].saved))) best = i;
    return best;
}
int states_there(int slot) { return slots[slot].there; }
const char *states_text(int slot)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const platform_time *t = &slots[slot].saved;
    if (!open) snprintf(text, 40, "Slot %d", slot + 1);
    else if (!slots[slot].there) snprintf(text, 40, "Slot %d: empty", slot + 1);
    else if (!slots[slot].fits || t->month < 1 || t->month > 12) snprintf(text, 40, "Slot %d: damaged", slot + 1);
    else {
        char m[4] = { months[t->month * 3 - 3], months[t->month * 3 - 2], months[t->month * 3 - 1], 0 };
        snprintf(text, 40, "Slot %d: %d %s %02d:%02d", slot + 1, t->day, m, t->hour, t->minute);
    }
    return text;
}
static void page(const char *what)
{
    ui_begin();
    ui_wrap(TEXT, NORMAL, 20, 108, what, W - 40);
    ui_end();
}

int states_save(int slot)
{
    static FIL f;
    UINT n = 0;
    FRESULT r, c;
    if (!states_look()) return 0;
    snprintf(text, sizeof text, "Saving state %d…", slot + 1);
    page(text);
    memset(small, 0, sizeof small);
    memset(&head, 0, sizeof head);
    memcpy(head.magic, MAGIC, 8);
    head.game_bytes = game->rom_size;
    head.game_stamp = game->game_stamp;
    memcpy(head.game_code, game->game_code, 8);
    head.small = (state_pack(small) + 511) & ~511u;
    head.sum = sum_more(0, small, head.small);
    for (const state_part *s = state_big; s->bytes; s++) { watch(); head.big += s->bytes; head.sum = sum_more(head.sum, s->at, s->bytes); }
    platform_get_time(&head.saved);
    head.head_sum = sum_of((u8 *)&head, 508);

    f_mkdir(FOLDER);
    f_mkdir(FOLDER "/states");
    path_of(path, slot, "");
    path_of(path2, slot, ".new");
    r = f_open(&f, path2, FA_WRITE | FA_CREATE_ALWAYS);
    if (!r) {
        r = f_write(&f, &head, sizeof head, &n);
        if (!r && n != sizeof head) r = FR_DENIED;
        if (!r) { r = f_write(&f, small, head.small, &n); if (!r && n != head.small) r = FR_DENIED; }
        for (const state_part *s = state_big; !r && s->bytes; s++) { r = f_write(&f, s->at, s->bytes, &n); if (!r && n != s->bytes) r = FR_DENIED; }
        c = f_close(&f);
        if (!r) r = c;
        if (r) f_unlink(path2);
        else {
            f_unlink(path);
            r = f_rename(path2, path);
        }
    }
    if (r) { f_mount(&card, "", 1); return sorry("The state was not saved", why(r)); }
    slots[slot].there = slots[slot].fits = 1;
    slots[slot].saved = head.saved;
    return 1;
}

int states_load(int slot)
{
    static FIL f;
    UINT n = 0;
    FRESULT r;
    u32 sum = 0;
    if (!states_look()) return 0;
    if (!slots[slot].there) return sorry("This slot is empty", "You have not saved a state there yet.");
    snprintf(text, sizeof text, "Loading state %d…", slot + 1);
    page(text);
    r = head_read(slot, &f);
    if (r == FR_INVALID_OBJECT) return sorry("This state is damaged", "It cannot be loaded. The game goes on as it was.");
    if (r) return sorry("The state was not loaded", why(r));
    /* All of it is looked at once before anything of the game is overwritten */
    u32 big = 0;
    for (const state_part *s = state_big; s->bytes; s++) big += s->bytes;
    for (u32 left = head.small + head.big; !r && left; left -= n) {
        r = f_read(&f, small, left < sizeof small ? left : sizeof small, &n);
        if (!r && !n) r = FR_INVALID_OBJECT;
        sum = sum_more(sum, small, n);
    }
    if (!r && sum != head.sum) r = FR_INVALID_OBJECT;
    if (!r && head.small <= sizeof small) { r = f_lseek(&f, sizeof head); if (!r) r = f_read(&f, small, head.small, &n); }
    if (r) { f_close(&f); return sorry("The state was not loaded", r == FR_INVALID_OBJECT ? "It is damaged. The game goes on as it was." : why(r)); }
    if (head.small > sizeof small || head.big != big || !state_fits(small, head.small)) {
        f_close(&f);
        return sorry("The state was not loaded", "It is from another version of gPSP64. The game goes on as it was.");
    }
    if (head.game_bytes != game->rom_size || memcmp(head.game_code, game->game_code, 8) || head.game_stamp != game->game_stamp) {
        if (!ui_ask("Another version of the game?", "This state was made with another file of this name. If the game has changed since, it may hang or show nonsense.", "load it", "back")) { f_close(&f); return 0; }
        page(text);
    }
    for (;;) {
        for (const state_part *s = state_big; !r && s->bytes; s++) { r = f_read(&f, s->at, s->bytes, &n); if (!r && n != s->bytes) r = FR_DISK_ERR; }
        if (!r) break;
        f_close(&f);                                    /* in the middle of it: the game cannot go on like this */
        snprintf(text, sizeof text, "%s The game has to start again if this does not work.", why(r));
        if (!ui_ask("The state was not loaded", text, "try again", "start again")) return -1;
        r = f_mount(&card, "", 1);
        if (!r) r = head_read(slot, &f);
        if (!r) r = f_lseek(&f, sizeof head + head.small);
    }
    f_close(&f);
    state_unpack(small, head.small);
    state_loaded();
    return 1;
}
