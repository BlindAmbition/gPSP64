/* The GBA save (up to 128 KB) lives in the cart's FlashRAM, which is exactly 128 KB.
 * Changed 16 KB blocks are written back in small steps, a little each frame, once the game stops touching them. */
#include "sys.h"
#include "save.h"
#include <string.h>

#define FLASH      0x08000000u
#define FLASH_CMD  0x08010000u
#define BLOCK      0x4000u
#define BLOCKS     8

extern u8 gamepak_backup[128 * 1024];
extern u32 backup_writes;

static int found, half_addresses;
static u8 shadow[128 * 1024] ALIGNED(16);       /* what the FlashRAM holds */
static u32 seen_writes, quiet, waiting;         /* frames since the last write, and since the first one not stored yet */
static int state, block, page;
static u8 page_buf[128] ALIGNED(16);

int save_present(void) { return found; }
int save_busy(void) { return found && (state != 0 || waiting != 0); }

static u32 status(void) { return cart_word(FLASH); }
static void clear_status(void) { cart_word_write(FLASH_CMD, 0xD2000000); cart_word_write(FLASH, 0); }

void save_load(void)
{
    static u32 id[2] ALIGNED(16);
    static const u32 dom2[4] = { 0x05, 0x0C, 0x0F, 0x02 };
    for (int i = 0; i < 4; i++) PI_DOM2(i) = dom2[i];
    cart_word_write(FLASH_CMD, 0xE1000000);
    cart_read(id, FLASH, 8);
    found = id[0] == 0x11118001;
    memset(gamepak_backup, 0xFF, sizeof shadow);
    if (!found) return;
    half_addresses = id[1] == 0x00C2001E || id[1] == 0x00C20001 || id[1] == 0x00C20000;     /* the oldest chips */
    cart_word_write(FLASH_CMD, 0xF0000000);
    cart_word(FLASH);
    for (u32 o = 0; o < sizeof shadow; o += BLOCK) cart_read(shadow + o, FLASH + (half_addresses ? o / 2 : o), BLOCK);

    /* a brand new save file may be all zeroes, where a real GBA chip would be all ones */
    u32 any = 0;
    for (u32 i = 0; i < sizeof shadow / 4; i++) any |= ((u32 *)shadow)[i];
    if (!any) memset(shadow, 0xFF, sizeof shadow);
    memcpy(gamepak_backup, shadow, sizeof shadow);
}

/* Call once per frame. */
void save_step(void)
{
    if (!found) return;
    switch (state) {
    case 0:
        if (backup_writes != seen_writes) { seen_writes = backup_writes; quiet = 0; if (!waiting) waiting = 1; }
        if (!waiting) return;
        waiting++;
        if (++quiet < 20 && waiting < 300) return;              /* a third of a second without a write; five seconds with */
        waiting = 0;
        block = 0;
        state = 1;
        /* fall through */
    case 1:                                                     /* look for the next changed block */
        while (block < BLOCKS && !memcmp(shadow + block * BLOCK, gamepak_backup + block * BLOCK, BLOCK)) block++;
        if (block == BLOCKS) { state = 0; return; }
        memcpy(shadow + block * BLOCK, gamepak_backup + block * BLOCK, BLOCK);
        clear_status();
        cart_word_write(FLASH_CMD, 0x4B000000 | (block * BLOCK / 128));
        cart_word_write(FLASH_CMD, 0x78000000);
        page = 0;
        state = 2;
        return;
    case 2:                                                     /* erasing */
        if (status() & 2) return;
        clear_status();
        state = 3;
        /* fall through */
    case 3:                                                     /* 128 pages of 128 bytes */
        for (int n = 0; n < 8; n++) {
            u32 o = block * BLOCK + page * 128;
            memcpy(page_buf, shadow + o, 128);
            cart_word_write(FLASH_CMD, 0xB4000000);
            cart_write(page_buf, FLASH, 128);
            cart_word_write(FLASH_CMD, 0xA5000000 | (o / 128));
            u32 t0 = ticks();
            while (status() & 1) if (ticks() - t0 > tick_hz / 50) break;
            clear_status();
            if (++page == 128) { block++; state = 1; return; }
        }
        return;
    }
}
