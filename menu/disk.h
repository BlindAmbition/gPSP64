#ifndef DISK_H
#define DISK_H
#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#define FOLDER     "/gPSP64"                            /* on the card, for what these programs want to remember */
DRESULT card_to_cart(u32 to, u32 at, u32 n);            /* sectors, into the cartridge's memory */
const char *why(FRESULT r);                             /* in words */
FRESULT file_get(const char *path, u8 *to, u32 most, u32 *got);
FRESULT file_put(const char *path, const u8 *from, u32 bytes);
u32 sum_of(const u8 *p, u32 n);                         /* CRC-32 */
u32 sum_more(u32 sum, const u8 *p, u32 n);              /* the same, a piece at a time, from 0 */
#endif
