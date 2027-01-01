/* The cartridge's save memory (FlashRAM, 128 KB), all of it at once. n64/save.c writes to it while a game runs. */
#include "../n64/sys.h"
#include "menu.h"
#include <string.h>

#define FLASH      0x08000000u
#define FLASH_CMD  0x08010000u
#define BLOCK      0x4000u

static int half_addresses;
static u32 status(void) { return cart_word(FLASH); }
static void clear_status(void) { cart_word_write(FLASH_CMD, 0xD2000000); cart_word_write(FLASH, 0); }
static int ready(u32 busy, u32 us)
{
    for (u32 t0 = ticks(); status() & busy; ) if (ticks() - t0 > tick_hz / 1000 * (us / 1000)) return 0;
    return 1;
}

int chip_find(void)
{
    static u32 id[2] ALIGNED(16);
    static const u32 dom2[4] = { 0x05, 0x0C, 0x0F, 0x02 };
    for (int i = 0; i < 4; i++) PI_DOM2(i) = dom2[i];
    cart_word_write(FLASH_CMD, 0xE1000000);
    cart_read(id, FLASH, 8);
    half_addresses = id[1] == 0x00C2001E || id[1] == 0x00C20001 || id[1] == 0x00C20000;
    return id[0] == 0x11118001;
}
void chip_read(u8 *to)
{
    cart_word_write(FLASH_CMD, 0xF0000000);
    cart_word(FLASH);
    for (u32 o = 0; o < CHIP_SIZE; o += BLOCK) cart_read(to + o, FLASH + (half_addresses ? o / 2 : o), BLOCK);
}
/* Only the blocks that differ. now: what is in there, brought up to date. Did it work? */
int chip_write(const u8 *from, u8 *now)
{
    static u8 page_buf[128] ALIGNED(16);
    for (u32 b = 0; b < CHIP_SIZE; b += BLOCK) {
        if (!memcmp(from + b, now + b, BLOCK)) continue;
        clear_status();
        cart_word_write(FLASH_CMD, 0x4B000000 | b / 128);
        cart_word_write(FLASH_CMD, 0x78000000);
        if (!ready(2, 2000000)) return 0;
        clear_status();
        for (u32 o = b; o < b + BLOCK; o += 128) {
            memcpy(page_buf, from + o, 128);
            cart_word_write(FLASH_CMD, 0xB4000000);
            cart_write(page_buf, FLASH, 128);
            cart_word_write(FLASH_CMD, 0xA5000000 | o / 128);
            if (!ready(1, 50000)) return 0;
            clear_status();
        }
    }
    chip_read(now);
    return !memcmp(from, now, CHIP_SIZE);
}
