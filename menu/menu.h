#ifndef MENU_H
#define MENU_H
#include "../n64/sys.h"
#define CHIP_SIZE 0x20000u
int  chip_find(void);
void chip_read(u8 *to);
int  chip_write(const u8 *from, u8 *now);

/* ui.c: 320 x 240 dots, drawn by the CPU */
#define W 320
#define H 240
enum { BRIGHT, NORMAL, DIM, ACCENT, WARN, INK_COUNT };
enum { TEXT, SMALL, TITLE };
#define KEY_A     0x8000
#define KEY_B     0x4000
#define KEY_Z     0x2000
#define KEY_START 0x1000
#define KEY_UP    0x0800
#define KEY_DOWN  0x0400
#define KEY_LEFT  0x0200
#define KEY_RIGHT 0x0100
#define KEY_L     0x0020
#define KEY_R     0x0010
#define KEY_CU    0x0008
#define KEY_CR    0x0001
void ui_init(void);
extern u16 *ui_ground;
void ui_pictures(u16 *ground, u16 *a, u16 *b, u16 *c);  /* c may be NULL */
void ui_screen(void);
void ui_show(u16 *p);
void ui_field(void);                                    /* waits until the next field begins */
void ui_begin(void);                                    /* a fresh picture with the background */
void ui_end(void);                                      /* show it from the next field on */
int  ui_width(int font, const char *s, int bytes);      /* bytes < 0: all of it */
int  ui_text(int font, int ink, int x, int y, const char *s, int bytes, int left, int right);   /* only between left and right; where it ends */
int  ui_fit(int font, int ink, int x, int y, const char *s, int room);          /* with "..." if there is not enough room */
int  ui_wrap(int font, int ink, int x, int y, const char *s, int room);         /* several lines, centred; the y after them */
void ui_box(int x, int y, int w, int h, u16 colour);    /* with round corners if it is big enough */
u32  ui_keys(void);                                     /* pressed since the last call, with repeats for the arrows */
int  ui_ask(const char *title, const char *text, const char *a, const char *b);  /* 1 = A, 0 = B; b may be NULL */
#endif
