/* The letters in font.c, which tools/font.py makes */
#ifndef FONT_H
#define FONT_H
typedef struct { unsigned short code; unsigned char w, h; signed char x, y; unsigned char step; unsigned int at; } glyph;
typedef struct { const glyph *g; int count, height; const unsigned char *dots; } font;     /* dots: 4 bits each, two in a byte */
extern const font text_font, small_font, title_font;
#endif
