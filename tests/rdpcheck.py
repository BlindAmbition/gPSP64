#!/usr/bin/env python3
"""rdpcheck.py NAME [--no-rsp] [--show N]   looks through the RDP commands of the last picture in the memory left by a
compare.py --stop run: missing syncs, things the hardware forbids, and a rough guess at the RDP's time."""
import argparse, os, re, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
p = argparse.ArgumentParser()
p.add_argument('name'); p.add_argument('--no-rsp', action='store_true'); p.add_argument('--show', type=int, default=0)
p.add_argument('--elf', default=f'{ROOT}/build/player.elf')
a = p.parse_args()
ram = np.fromfile(f'{ROOT}/build/cmp/{a.name}.run/ram.bin', dtype='<u4')
nm = subprocess.run(['llvm-nm', a.elf], capture_output=True, text=True).stdout
at = (int(re.search(r'^([0-9a-f]+) \w list$', nm, re.M)[1], 16) & 0x7FFFFF) // 4 + (0 if a.no_rsp else 0x10000 // 4)
end = at + (0x40000 if a.no_rsp else 0x30000) // 4
NAMES = {0x24: 'TEX_RECT', 0x25: 'TEX_RECT_FLIP', 0x26: 'SYNC_LOAD', 0x27: 'SYNC_PIPE', 0x28: 'SYNC_TILE', 0x29: 'SYNC_FULL', 0x2A: 'KEY_GB',
         0x2B: 'KEY_R', 0x2C: 'CONVERT', 0x2D: 'SCISSOR', 0x2E: 'PRIM_DEPTH', 0x2F: 'OTHER_MODES', 0x30: 'LOAD_TLUT', 0x32: 'TILE_SIZE',
         0x33: 'LOAD_BLOCK', 0x34: 'LOAD_TILE', 0x35: 'SET_TILE', 0x36: 'FILL_RECT', 0x37: 'FILL_COLOR', 0x38: 'FOG', 0x39: 'BLEND',
         0x3A: 'PRIM', 0x3B: 'ENV', 0x3C: 'COMBINE', 0x3D: 'TEX_IMAGE', 0x3E: 'Z_IMAGE', 0x3F: 'COLOR_IMAGE', 0: 'NOOP'}
pipe = False; tmem = False; tiles = set(); loading = set()
bad = {}; count = {}; pixels = clocks = 0; mode = None; seen = set()
def err(what):
    bad.setdefault(what, []).append(n)
RGB_A = 'comb tex0 tex1 prim shade env one noise'.split() + ['0'] * 8
RGB_B = 'comb tex0 tex1 prim shade env center k4'.split() + ['0'] * 8
RGB_C = 'comb tex0 tex1 prim shade env scale comb.a tex0.a tex1.a prim.a shade.a env.a lod primlod k5'.split() + ['0'] * 16
RGB_D = 'comb tex0 tex1 prim shade env one 0'.split()
A_ABD = 'comb tex0 tex1 prim shade env one 0'.split()
A_C = 'lod tex0 tex1 prim shade env primlod 0'.split()
def combine(h, l):
    f = lambda v, s, m: v >> s & m
    return [f'({RGB_A[f(h, 20, 15)]}-{RGB_B[f(l, 28, 15)]})*{RGB_C[f(h, 15, 31)]}+{RGB_D[f(l, 15, 7)]} | '
            f'({A_ABD[f(h, 12, 7)]}-{A_ABD[f(l, 12, 7)]})*{A_C[f(h, 9, 7)]}+{A_ABD[f(l, 9, 7)]}',
            f'({RGB_A[f(h, 5, 15)]}-{RGB_B[f(l, 24, 15)]})*{RGB_C[f(h, 0, 31)]}+{RGB_D[f(l, 6, 7)]} | '
            f'({A_ABD[f(l, 21, 7)]}-{A_ABD[f(l, 3, 7)]})*{A_C[f(l, 18, 7)]}+{A_ABD[f(l, 0, 7)]}']
BL_P = 'comb mem blend fog'.split(); BL_A = 'comb.a fog.a shade.a 0'.split(); BL_B = '1-a mem.a 1 0'.split()
def blend(l):
    f = lambda s: l >> s & 3
    return [f'{BL_P[f(30)]}*{BL_A[f(26)]}+{BL_P[f(22)]}*{BL_B[f(18)]}', f'{BL_P[f(28)]}*{BL_A[f(24)]}+{BL_P[f(20)]}*{BL_B[f(16)]}']
used = {}
comb = None
n = 0; i = at; cyc = 0
while i < end:
    w = [int(x) for x in ram[i:i + 44]]
    op = w[0] >> 24 & 63
    size = 2
    if 8 <= op <= 15: size = 8 + 16 * bool(op & 4) + 16 * bool(op & 2) + 4 * bool(op & 1)
    elif op in (0x24, 0x25): size = 4
    name = NAMES.get(op, f'TRI_{op:x}' if 8 <= op <= 15 else f'?{op:02x}')
    count[name] = count.get(name, 0) + 1
    if n < a.show: print(n, name, ' '.join(f'{x:08x}' for x in w[:size]))
    if name[0] == '?': print('unknown command at', n, hex(w[0])); break
    if op == 0x27: pipe = False; clocks += 50
    elif op == 0x28: tiles.clear(); clocks += 33
    elif op == 0x26: tmem = False; clocks += 25
    elif op == 0x29: break
    elif op == 0x2F:
        if pipe: err('OTHER_MODES without SYNC_PIPE')
        mode = w[0], w[1]; cyc = w[0] >> 20 & 3; seen.add(op); clocks += 1
        if (w[1] >> 0) & 0: pass
    elif op in (0x37, 0x38, 0x39, 0x3B, 0x3C, 0x3E, 0x3F, 0x2C):
        if pipe: err(name + ' without SYNC_PIPE')
        seen.add(op); clocks += 1
        if op == 0x3C: comb = w[0], w[1]
        if op in (0x3E, 0x3F) and w[1] & 63: err(name + ' not on a 64-byte boundary')
    elif op in (0x35, 0x32):
        t = w[1] >> 24 & 7
        if t in tiles: err(name + ' of a tile in use without SYNC_TILE')
        clocks += 1
    elif op in (0x30, 0x33, 0x34):
        t = w[1] >> 24 & 7
        if tmem: err(name + ' without SYNC_LOAD')
        if op != 0x33 and t in tiles: err(name + ' of a tile in use without SYNC_TILE')
        tiles.add(t)
        if op == 0x33: words = ((w[1] >> 12 & 0xFFF) - (w[0] >> 12 & 0xFFF) + 1) / 4
        elif op == 0x34: words = ((w[1] >> 14 & 0x3FF) - (w[0] >> 14 & 0x3FF) + 1) / 4 * ((w[1] >> 2 & 0x3FF) - (w[0] >> 2 & 0x3FF) + 1)
        else: words = (w[1] >> 14 & 0x3FF) - (w[0] >> 14 & 0x3FF) + 1
        clocks += 20 + words * 2                        # memory start-up, then 64 bits every other clock at best
    elif op in (0x24, 0x25, 0x36) or 8 <= op <= 15:
        pipe = True
        if mode:
            c = combine(*comb) if comb and cyc < 2 else ['', '']
            b = blend(mode[1]) if mode[1] >> 14 & 1 or cyc == 1 else ['', 'copied']
            key = ('1-cycle', '2-cycle', 'copy', 'fill')[cyc], *((c + b) if cyc == 1 else (c[1], b[0] if mode[1] >> 14 & 1 else 'as it is'))
            if cyc >= 2: key = key[:1]
            key += (f'modes {mode[0]:08x} {mode[1]:08x}',)
            used[key] = used.get(key, 0) + 1
        if 0x3F not in seen or 0x2F not in seen: err(name + ' before the first modes')
        if op != 0x36:
            tmem = True; tiles.add(w[1] >> 24 & 7 if op < 0x30 and op > 15 else w[0] >> 16 & 7)
        if op in (0x24, 0x25, 0x36):
            x1, y1, x0, y0 = w[0] >> 12 & 0xFFF, w[0] & 0xFFF, w[1] >> 12 & 0xFFF, w[1] & 0xFFF
            if cyc >= 2: px = ((x1 >> 2) - (x0 >> 2) + 1) * ((y1 >> 2) - (y0 >> 2) + 1); clocks += 12 + px / 4 + ((y1 >> 2) - (y0 >> 2) + 1) * 4
            else: px = max(0, (x1 - x0) / 4) * max(0, (y1 - y0) / 4); clocks += 12 + px * (1 + cyc) + (y1 - y0) / 4 * 4
            pixels += px
            if op == 0x36 and cyc == 2: err('FILL_RECT in copy mode')
            if op != 0x36 and cyc == 3: err('TEX_RECT in fill mode')
            if x1 < x0 or y1 < y0: err('rectangle inside out')
            if cyc & 1 and x1 - x0 < 44: err('fill or two-cycle rectangle less than 12 dots wide')      # (without looking at the scissor)
        else: clocks += 40
    else:
        clocks += 1; seen.add(op)
        if op == 0x3D and w[1] & 7: err('TEX_IMAGE not on an 8-byte boundary')
    i += size; n += 1
else: print('no end found')
print(f'{a.name}: {n} commands, {(i - at) * 4 / 1024:.0f} KB; ' + ', '.join(f'{v} {k}' for k, v in sorted(count.items(), key=lambda x: -x[1])))
print(f'{pixels:.0f} pixels; at the very least {clocks / 1000:.0f}K RDP clocks = {clocks / 62.5e6 * 1000:.1f} ms of 16.7')
for k, v in sorted(used.items(), key=lambda x: -x[1]): print(f'  {v:5} x', '; '.join(k))
for k, v in bad.items(): print(f'  {len(v)} x {k}, first at command {v[0]}')
if not bad: print('  no missing syncs')
