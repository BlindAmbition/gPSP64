/* An SD card image for the test emulator, made with the menu's own FatFs. tests/card.sh builds it.
 *   card IMAGE new MB [exfat]     card IMAGE put FILE /path/on/card [pieces]     card IMAGE get /path FILE
 *   card IMAGE ls [/folder]       card IMAGE rm /path      card IMAGE mv /a /b      pieces: a file in between after every so many KB */
#include "ff.h"
#include "diskio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static FILE *img; static LBA_t sectors;
DSTATUS disk_initialize(BYTE d) { return 0; }
DSTATUS disk_status(BYTE d) { return 0; }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) { fseek(img, (long)s * 512, 0); return fread(b, 512, n, img) == n ? RES_OK : RES_ERROR; }
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) { fseek(img, (long)s * 512, 0); return fwrite(b, 512, n, img) == n ? RES_OK : RES_ERROR; }
DRESULT disk_ioctl(BYTE d, BYTE c, void *p) { if (c == GET_SECTOR_COUNT) *(LBA_t *)p = sectors; if (c == GET_BLOCK_SIZE) *(DWORD *)p = 8; return RES_OK; }
DWORD get_fattime(void) { return (DWORD)46 << 25 | 12 << 21 | 31 << 16 | 12 << 11; }
static void ok(FRESULT r, const char *what) { if (r) { fprintf(stderr, "card: %s: error %d\n", what, r); exit(1); } }
static void folders(char *p) { for (char *q = p + 1; (q = strchr(q, '/')); q++) { *q = 0; f_mkdir(p); *q = '/'; } }
int main(int n, char **a)
{
    static FATFS fs; static FIL f, g; static BYTE buf[1 << 16]; UINT k; char p[600];
    if (n < 3) return 1;
    if (!strcmp(a[2], "new")) {
        img = fopen(a[1], "w+b"); sectors = (LBA_t)atoi(a[3]) * 2048; fseek(img, (long)sectors * 512 - 1, 0); fputc(0, img);
        MKFS_PARM m = { n > 4 ? FM_EXFAT : FM_FAT32, 1, 0, 0, n > 5 ? atoi(a[5]) : 0 }; ok(f_mkfs("", &m, buf, sizeof buf), "mkfs"); fclose(img); return 0;
    }
    img = fopen(a[1], "r+b"); if (!img) { perror(a[1]); return 1; }
    ok(f_mount(&fs, "", 1), "mount");
    if (!strcmp(a[2], "put")) {
        FILE *h = fopen(a[3], "rb"); if (!h) { perror(a[3]); return 1; }
        strcpy(p, a[4]); folders(p); long every = n > 5 ? atol(a[5]) * 1024 : 0, done = 0;
        ok(f_open(&f, p, FA_WRITE | FA_CREATE_ALWAYS), p);
        if (every) ok(f_open(&g, "/between.bin", FA_WRITE | FA_CREATE_ALWAYS), "between");
        size_t r; while ((r = fread(buf, 1, every && every < (long)sizeof buf ? (size_t)every : sizeof buf, h)) > 0) {
            ok(f_write(&f, buf, r, &k), p); if (k != r) { fprintf(stderr, "card: full\n"); return 1; }
            if (every && (done += r) % every == 0) { ok(f_sync(&f), p); ok(f_write(&g, buf, 512 * fs.csize, &k), "between"); ok(f_sync(&g), "between"); }
        }
        ok(f_close(&f), p); if (every) f_close(&g);
    } else if (!strcmp(a[2], "get")) {
        ok(f_open(&f, a[3], FA_READ), a[3]); FILE *h = fopen(a[4], "wb"); do { ok(f_read(&f, buf, sizeof buf, &k), a[3]); fwrite(buf, 1, k, h); } while (k); fclose(h);
    } else if (!strcmp(a[2], "ls")) {
        DIR d; FILINFO i; const char *w = n > 3 ? a[3] : "/"; ok(f_opendir(&d, w), w);
        while (!f_readdir(&d, &i) && i.fname[0]) printf("%s %10llu %04d-%02d-%02d %02d:%02d  %s\n", i.fattrib & AM_DIR ? "d" : "-", (unsigned long long)i.fsize, (i.fdate >> 9) + 1980, i.fdate >> 5 & 15, i.fdate & 31, i.ftime >> 11, i.ftime >> 5 & 63, i.fname);
    } else if (!strcmp(a[2], "rm")) ok(f_unlink(a[3]), a[3]);
    else if (!strcmp(a[2], "mv")) ok(f_rename(a[3], a[4]), a[3]);
    f_unmount(""); fclose(img); return 0;
}
