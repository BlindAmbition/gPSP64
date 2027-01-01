#!/usr/bin/env python3
"""font.py: menu/font.c, and menu/font_small.c with fewer letters for the settings over a game, from the Inter typeface (SIL Open Font License, https://rsms.me/inter). Needs Pillow and the font; the
result is in the source, so nobody has to run this to build. Four bits a dot, two dots a byte."""
from PIL import Image, ImageDraw, ImageFont
D = '/usr/share/fonts/opentype/inter/'
plain = [chr(c) for c in range(32, 127)]
sets = {'menu/font.c': plain + [chr(c) for c in range(0xA1, 0x180) if c != 0xAD] + list('–—‘’“”•…'), 'menu/font_small.c': plain + list('’…')}
for file_name, chars in sets.items():
    out = ['/* Made by tools/font.py from Inter, Copyright (c) 2016 The Inter Project Authors, SIL Open Font License 1.1 */',
           '#include "font.h"']
    for name, file, size in (('text', 'Inter-Medium.otf', 13), ('small', 'Inter-Medium.otf', 11), ('title', 'InterDisplay-Bold.otf', 18)):
        f = ImageFont.truetype(D + file, size)
        asc, desc = f.getmetrics()
        dots, glyphs = bytearray(), []
        for c in chars:
            l, t, r, b = f.getbbox(c)
            w, h = max(0, r - l), max(0, b - t)
            at = len(dots)
            if w and h:
                m = Image.new('L', (w, h), 0)
                ImageDraw.Draw(m).text((-l, -t), c, font=f, fill=255)
                p = [min(15, (v * 15 + 127) // 255) for v in m.tobytes()]
                for y in range(h):
                    row = p[y * w:(y + 1) * w] + [0]
                    dots += bytes(row[x] << 4 | row[x + 1] for x in range(0, w, 2))
            glyphs.append((ord(c), w, h, l, t, round(f.getlength(c)), at))
        out.append(f'static const glyph {name}_glyphs[] = {{')
        out += ['  ' + ' '.join('{%d,%d,%d,%d,%d,%d,%d},' % g for g in glyphs[i:i + 6]) for i in range(0, len(glyphs), 6)]
        out.append('};')
        out.append(f'static const unsigned char {name}_dots[] = {{')
        out += ['  ' + ','.join(map(str, dots[i:i + 40])) + ',' for i in range(0, len(dots), 40)]
        out.append('};')
        out.append(f'const font {name}_font = {{ {name}_glyphs, {len(glyphs)}, {asc + desc}, {name}_dots }};')
        print(name, size, len(glyphs), 'glyphs', len(dots), 'bytes, line', asc + desc)
    open(file_name, 'w').write('\n'.join(out) + '\n')
