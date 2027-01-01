/* The SD card, as FatFs wants it, for the list of games and for the save states over a game that stands still. */
#include "menu.h"
#include "disk.h"
#include "../core/platform.h"
#include "fatfs/diskio.h"
#include "libcart/cart.h"
#include <string.h>

char *strchr(const char *s, int c) { for (; ; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }

#ifndef PANEL
#define watch()                                         /* the player's timer, which goes off when nothing happens for too long */
#endif
DSTATUS disk_initialize(BYTE d) { return cart_card_init() ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE d) { return 0; }
/* Three tries each. The same sectors once more, that does no harm when writing either. */
#define TRY(what) do { for (int i = 0; i < 3; i++) { watch(); if (!(what)) return RES_OK; cart_card_stop(); wait_us(20000); } return RES_ERROR; } while (0)
DRESULT disk_read(BYTE d, BYTE *to, LBA_t at, UINT n) { TRY(cart_card_rd_dram(to, (u32)at, n)); }
static DRESULT one_write(const BYTE *from, u32 at) { TRY(cart_card_wr_dram(from, at, 1)); }
DRESULT disk_write(BYTE d, const BYTE *from, LBA_t at, UINT n)
{
    watch();
    if (!cart_card_wr_dram(from, (u32)at, n)) return RES_OK;
    cart_card_stop();
    for (UINT i = 0; i < n; i++) if (one_write(from + i * 512, (u32)at + i)) return RES_ERROR;
    return RES_OK;
}
DRESULT card_to_cart(u32 to, u32 at, u32 n) { TRY(cart_card_rd_cart(to, at, n)); }
DRESULT disk_ioctl(BYTE d, BYTE what, void *p) { return what == CTRL_SYNC ? RES_OK : RES_PARERR; }
DWORD get_fattime(void)
{
    platform_time t;
    platform_get_time(&t);
    return (DWORD)(20 + t.year) << 25 | (DWORD)t.month << 21 | (DWORD)t.day << 16 | t.hour << 11 | t.minute << 5 | t.second >> 1;
}
const char *why(FRESULT r)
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
FRESULT file_get(const char *path, u8 *to, u32 most, u32 *got)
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
FRESULT file_put(const char *path, const u8 *from, u32 bytes)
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
u32 sum_more(u32 c, const u8 *p, u32 n)                  /* CRC-32 */
{
    static u32 table[256];
    c = ~c;
    if (!table[1]) for (u32 i = 0; i < 256; i++) { u32 v = i; for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320 : v >> 1; table[i] = v; }
    while (n--) c = c >> 8 ^ table[(c ^ *p++) & 0xFF];
    return ~c;
}
u32 sum_of(const u8 *p, u32 n) { return sum_more(0, p, n); }
