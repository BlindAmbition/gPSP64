#!/usr/bin/env python3
"""rdptime.py FILE [--worst N]     how long the RDP takes for the pictures in a file made with CM_DPDUMP=FILE, in milliseconds

Two consoles: a Nintendo 64 (an Analogue 3D with "Force Original Hardware"), and an Analogue 3D with "Unleashed": the RDP's clock 1.595 times
as fast, and most of the waiting for memory gone. What a line of dots, a triangle and a load cost there was measured on such an Analogue 3D with
the speed test of BlindAmbition's PlayStation ports. A load costs the same for the CPU's and the RSP's lists.
A picture has 16.7 ms, and the RDP cannot begin before the first part of a list is there."""
import argparse
import numpy as np
from dplist import commands, lists

N64 = dict(copy=(.26, .0072), fill=(.2, .0088), plain=(.225, .02), read=(.6, .035), z=(.84, .0455), zcmp=(.6, .0432), zread=(1.02, .0476), two=(.05, .034),
           narrow=(.13, .0014), triangle=.5, load=(.3, .29, .0081), palette=1.6, clock=1)
A3D = dict(copy=(.02, .004), fill=(.02, .004), plain=(.073, .016), read=(.43, .026), z=(.66, .0365), zcmp=(.545, .035), zread=(.9, .0454), two=(.06, .032),
           narrow=(0, 0), triangle=.2, load=(.3, .29, .0081), palette=1.6, clock=1)


def line(c, n, cyc, z, zw, read, width):
    """microseconds for a line of n dots"""
    if cyc >= 2:
        a, b = c['fill' if cyc == 3 else 'copy']
        return a + b * n
    a, b = c['zread' if (z or zw) and read else 'z' if zw else 'zcmp' if z else 'read' if read else 'plain']
    if width < 1024:
        a, b = a - c['narrow'][0], b - c['narrow'][1]
    if cyc == 1:
        a, b = a + c['two'][0], max(b, c['two'][1])
    return a + b * n


def s14(v):
    v &= 0x3FFF
    return (v - 0x4000 if v & 0x2000 else v) / 4


def fix(v):
    v = int(v)
    return (v - (1 << 32) if v >> 31 else v) / 65536


def picture(words):
    """microseconds on both"""
    t = np.zeros(2)
    cyc = z = zw = read = 0
    x0 = y0 = 0
    x1 = y1 = 1024
    width = 240
    for _, op, c in commands(words):
        a, b = int(c[0]), int(c[1])
        if op in (0x24, 0x25, 0x36):
            l, r = max((b >> 12 & 0xFFF) / 4, x0), min((a >> 12 & 0xFFF) / 4 + (cyc >= 2), x1)
            u, d = max((b & 0xFFF) / 4, y0), min((a & 0xFFF) / 4 + (cyc >= 2), y1)
            if r > l and d > u:
                t += [np.ceil(d - u) * line(k, r - l, cyc, z, zw, read, width) for k in (N64, A3D)]
        elif 8 <= op <= 15:
            yl, ym, yh = s14(a), s14(b >> 16), s14(b)
            xl, dl, xh, dh, xm, dm = (fix(v) for v in c[2:8])
            t += [N64['triangle'], A3D['triangle']]
            y = np.arange(max(np.floor(yh), y0), min(np.ceil(yl), y1)) + .5
            y = y[(y >= yh) & (y < yl)]
            h = xh + dh * (y - np.floor(yh))
            o = np.where(y < ym, xm + dm * (y - np.floor(yh)), xl + dl * (y - ym))
            n = np.minimum(np.maximum(h, o), x1) - np.maximum(np.minimum(h, o), x0)
            n = n[n > 0]
            for i, k in enumerate((N64, A3D)):
                one = line(k, 0, cyc, z, zw, read, width)
                t[i] += len(n) * one + n.sum() * (line(k, 1, cyc, z, zw, read, width) - one)
        elif op == 0x30:
            t += [N64['palette'], A3D['palette']]
        elif op in (0x33, 0x34):
            n = 1 if op == 0x33 else (b >> 2 & 0x3FF) - (a >> 2 & 0x3FF) + 1
            size = ((b >> 12 & 0xFFF) - (a >> 12 & 0xFFF) + 1) * 2 if op == 0x33 else ((b >> 14 & 0x3FF) - (a >> 14 & 0x3FF) + 1) * n * (texel / 8)
            t += [k['load'][0] + (n if op == 0x34 else 0) * k['load'][1] + size * k['load'][2] for k in (N64, A3D)]
        elif op == 0x2D:
            x0, y0, x1, y1 = (a >> 12 & 0xFFF) / 4, (a & 0xFFF) / 4, (b >> 12 & 0xFFF) / 4, (b & 0xFFF) / 4
        elif op == 0x2F:
            cyc, z, zw, read = a >> 20 & 3, b >> 4 & 1, b >> 5 & 1, b >> 6 & 1
            if cyc >= 2:
                z = zw = read = 0
        elif op == 0x3F:
            width = (a & 0x3FF) + 1
        elif op == 0x3D:
            texel = 4 << (a >> 19 & 3)
    return t / 1000


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('file')
    p.add_argument('--worst', type=int, default=5)
    a = p.parse_args()
    t = np.array([picture(w) for _, w, _ in lists(a.file) if len(w) > 40])
    for i, n in enumerate(('Nintendo 64', 'Analogue 3D, Unleashed')):
        print(f'{n:24} {len(t)} pictures: mean {t[:, i].mean():5.1f} ms, one in ten over {np.percentile(t[:, i], 90):5.1f}, worst {t[:, i].max():5.1f} '
              f'(number {", ".join(map(str, np.argsort(-t[:, i])[:a.worst]))}); over 16.7 ms: {(t[:, i] > 16.7).sum()}')
