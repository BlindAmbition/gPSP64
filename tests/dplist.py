#!/usr/bin/env python3
"""dplist.py FILE                          the RDP's command lists in a file made with CM_DPDUMP=FILE: number, address, bytes, pieces
   dplist.py FILE LIST [FROM TO]          prints the commands of one list, addresses in hexadecimal
   dplist.py --new OLD... -- NEW...       what is in the new lists that no old one has: sizes, places, modes, windows, triangles, syncs.
                                          OLD can be FILE:N for the first N lists. When the RDP of a console stops, this shows what was new there
   dplist.py --narrow FILE...             fills and two-cycle rectangles less than 12 dots wide: the Analogue 3D's RDP stopped at one (docs/how-it-works.md, rules)
A list begins where the RDP's START was written. libdragon's rdpq_debug.c, compiled on a PC, can check the same words."""
import struct
import sys
from collections import OrderedDict
import numpy as np

NAMES = {0x24: 'TEX_RECT', 0x25: 'TEX_RECT_FLIP', 0x26: 'SYNC_LOAD', 0x27: 'SYNC_PIPE', 0x28: 'SYNC_TILE', 0x29: 'SYNC_FULL', 0x2D: 'SCISSOR', 0x2E: 'PRIM_DEPTH',
         0x2F: 'OTHER_MODES', 0x30: 'LOAD_TLUT', 0x32: 'TILE_SIZE', 0x33: 'LOAD_BLOCK', 0x34: 'LOAD_TILE', 0x35: 'SET_TILE', 0x36: 'FILL_RECT', 0x37: 'FILL_COLOR',
         0x38: 'FOG', 0x39: 'BLEND', 0x3A: 'PRIM', 0x3B: 'ENV', 0x3C: 'COMBINE', 0x3D: 'TEX_IMAGE', 0x3E: 'Z_IMAGE', 0x3F: 'COLOR_IMAGE', 0: 'NOOP', 0x0A: 'TRIANGLE'}


def lists(f):
    """every list as (start, words, ends of its pieces)"""
    d, o, out, end = open(f, 'rb').read(), 0, [], None
    while o < len(d):
        a, b = struct.unpack_from('<II', d, o)
        o += 8
        w = np.frombuffer(d, '<u4', (b - a) // 4, o) if b > a else np.zeros(0, '<u4')
        o += max(b - a, 0)
        if a != end or not out:
            out.append([a, [], []])
        out[-1][1].append(w)
        out[-1][2].append(b)
        end = b
    return [(a, np.concatenate(w), e) for a, w, e in out]


def commands(w):
    i = 0
    while i < len(w):
        op, size = int(w[i]) >> 24 & 63, 2
        if 8 <= op <= 15:
            size = 8 + 16 * bool(op & 4) + 16 * bool(op & 2) + 4 * bool(op & 1)
        elif op in (0x24, 0x25):
            size = 4
        yield i * 4, op, [int(y) for y in w[i:i + size]]
        i += size


def box(c):
    return (c[1] >> 12 & 0xFFF) / 4, (c[1] & 0xFFF) / 4, (c[0] >> 12 & 0xFFF) / 4, (c[0] & 0xFFF) / 4       # x0, y0, x1, y1


def window(c):
    return (c[0] >> 12 & 0xFFF) / 4, (c[0] & 0xFFF) / 4, (c[1] >> 12 & 0xFFF) / 4, (c[1] & 0xFFF) / 4


def tri(c):
    f = lambda y: (y - 0x4000 if y & 0x2000 else y) / 4
    s = lambda v: (v - (1 << 32) if v & 0x80000000 else v) / 65536
    return (c[0] >> 23 & 1, f(c[1] & 0x3FFF), f(c[1] >> 16 & 0x3FFF), f(c[0] & 0x3FFF)) + tuple(s(v) for v in c[2:8])


def spans(c):
    """left and right end on every quarter of a line"""
    _, yh, ym, yl, xl, dl, xh, dh, xm, dm = tri(c)
    out, top, y = [], int(yh // 1), int(yh * 4)
    while y < yl * 4:
        yy = y / 4
        h, o = xh + dh * (yy - top), xm + dm * (yy - top) if yy < ym else xl + dl * (yy - ym)
        out.append((yy, min(h, o), max(h, o)))
        y += 1
    return out


def text(op, c):
    x, y = c[0], c[1]
    if op in (0x24, 0x25):
        x0, y0, x1, y1 = box(c)
        return f'tile {y >> 24 & 7} x {x0:g}-{x1:g} y {y0:g}-{y1:g} s {(c[2] >> 16) / 32:g} t {(c[2] & 0xFFFF) / 32:g} steps {c[3]:08x}'
    if op == 0x36:
        return 'x %g-%g y %g-%g' % tuple(box(c)[i] for i in (0, 2, 1, 3))
    if op == 0x2D:
        return 'x %g-%g y %g-%g' % tuple(window(c)[i] for i in (0, 2, 1, 3))
    if op in (0x32, 0x34):
        return f'tile {y >> 24 & 7} s {(x >> 12 & 0xFFF) / 4:g}-{(y >> 12 & 0xFFF) / 4:g} t {(x & 0xFFF) / 4:g}-{(y & 0xFFF) / 4:g}'
    if op == 0x35:
        return f'tile {y >> 24 & 7} format {x >> 21 & 7}.{x >> 19 & 3} line {x >> 9 & 0x1FF} at {x & 0x1FF:03x} palette {y >> 20 & 15} low {y & 0xFFFFF:05x}'
    if op == 0x3D:
        return f'address {y:06x} width {(x & 0x3FF) + 1} format {x >> 21 & 7}.{x >> 19 & 3}'
    if 8 <= op <= 15:
        return 'left %d yh %g ym %g yl %g  xl %.3f %+.3f  xh %.3f %+.3f  xm %.3f %+.3f' % tri(c)
    return f'{x:08x} {y:08x}'


def rough(x):
    for k in (-64, -32, -16, -8, -4, 0):
        if x < k:
            return f'below {k}'
    for k in (1, 2, 3, 4, 8, 16, 32, 64, 128, 256, 512):
        if x <= k:
            return f'up to {k}'
    return 'more'


def features(w):
    cycle, win, before = 0, (0, 0, 0, 0), []
    for at, op, c in commands(w):
        F = []
        narrow = win[2] - win[0] if win[2] - win[0] < 5 else 'wide'
        word = int(win[0]) >> 2 == int(win[2]) >> 2
        if op == 0x2F:
            cycle = c[0] >> 20 & 3
            F = [('mode', hex(c[0]), hex(c[1]))]
        elif op == 0x2D:
            win = window(c)
        elif op in (0x24, 0x25, 0x36):
            x0, y0, x1, y1 = box(c)
            x1, y1 = (x1 + 1, y1 + 1) if cycle >= 2 else (x1, y1)
            name = ('fill' if op == 0x36 else 'rectangle', cycle)
            v = max(min(x1, win[2]) - max(x0, win[0]), 0)
            F = [name + ('dots to be seen', v if v < 5 else 'more', int(max(x0, win[0])) & 3 if v < 5 else ''), name + ('width', rough(x1 - x0)), name + ('window', narrow, 'in one word' if word else ''),
                 name + ('cut on the left', rough(max(win[0] - x0, 0)))]
            if op != 0x36:
                F.append(name + ('steps', hex(c[3])))
        elif op == 0x34:
            F = [('load tile, width', ((c[1] >> 12 & 0xFFF) - (c[0] >> 12 & 0xFFF)) / 4 + 1)]
        elif op == 0x33:
            F = [('load block', rough((c[1] >> 12 & 0xFFF) + 1), c[1] & 0xFFF)]
        elif op in (0x3C, 0x30):
            F = [(NAMES[op], hex(c[0]), hex(c[1]))]
        elif op in (0x3D, 0x3E, 0x3F):
            F = [(NAMES[op], hex(c[0]), 'address & 63', c[1] & 63)]
        elif 8 <= op <= 15:
            p, t = spans(c), tri(c)
            F = [('triangle', op, cycle, 'window', narrow, 'in one word' if word else ''), ('triangle without lines', not p)]
            if p:
                seen = sum(min(q[2], win[2]) > max(q[1], win[0]) for q in p if win[1] <= q[0] < win[3])
                F += [('triangle, first line end', rough(min(q[2] for q in p)) if min(q[2] for q in p) < 0 else 'inside'), ('triangle, last line end', rough(max(q[2] for q in p))),
                      ('triangle, edge starts', rough(min(t[4], t[6], t[8])) if min(t[4], t[6], t[8]) < 0 else 'inside'), ('triangle, slope', rough(max(abs(t[5]), abs(t[7]), abs(t[9])))),
                      ('triangle that cannot be seen', not seen), ('triangle, quarter lines', len(p) if len(p) < 8 else 'more')]
        elif 0x26 <= op <= 0x29:
            F = [(NAMES[op], 'after') + tuple(before[-2:])]
        before.append(NAMES.get(op, hex(op)))
        yield at, F


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    if a[0] == '--narrow':
        for f in a[1:]:
            found, total, all_lists = [], 0, lists(f)
            for i, (start, w, _) in enumerate(all_lists):
                cycle, win = 0, (0, 0, 4096, 4096)
                for at, op, c in commands(w):
                    if op == 0x2F:
                        cycle = c[0] >> 20 & 3
                    elif op == 0x2D:
                        win = window(c)
                    elif op in (0x24, 0x25, 0x36) and cycle & 1:
                        x0, y0, x1, y1 = box(c)
                        total += 1
                        if min(x1 + (cycle == 3), win[2]) - max(x0, win[0]) < 12:
                            found.append((i, start + at, text(op, c)))
            print(f'{f}: {len(all_lists)} lists, {total} fills and two-cycle rectangles, {len(found)} of them too narrow', *(f'\n   list {i} at {at:06x}: {t}' for i, at, t in found[:5]))
    elif a[0] == '--new':
        k, old = a.index('--'), set()
        for spec in a[1:k]:
            f, _, n = spec.partition(':')
            for x in lists(f)[:int(n) if n else None]:
                for _, F in features(x[1]):
                    old.update(F)
        for f in a[k + 1:]:
            new = OrderedDict()
            for i, (start, w, _) in enumerate(lists(f)):
                for at, F in features(w):
                    for x in F:
                        if x not in old:
                            new.setdefault(x, [0, i, start + at])[0] += 1
            print(f)
            for x, (n, i, at) in new.items():
                print('   ', *x, f'| {n} times, first in list {i} at {at:06x}')
    elif len(a) == 1:
        for i, (start, w, e) in enumerate(lists(a[0])):
            print(i, f'{start:06x}-{start + len(w) * 4:06x}', len(w) * 4, 'bytes,', len(e), 'pieces')
    else:
        start, w, e = lists(a[0])[int(a[1])]
        lo, hi = (int(a[2], 16), int(a[3], 16)) if len(a) > 3 else (0, 1 << 30)
        for at, op, c in commands(w):
            if lo <= start + at <= hi:
                print(f'{start + at:06x} {"|" if start + at in e else " "} {NAMES.get(op, hex(op)):13} {text(op, c)}')
