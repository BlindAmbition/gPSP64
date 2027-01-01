#!/usr/bin/env python3
"""vsmgba.py GAME.gba KEYS FRAME,FRAME,... [--build DIR] [--name N] [--out PREFIX] [compare.py options]
How many dots of these pictures differ between mGBA and the emulated N64, and between gpSP's own renderer and the N64. "By more than a step" leaves
out rounding. mGBA may be up to 3 frames off. --out writes pictures: mGBA, N64, gpSP, and where the first two differ."""
import argparse, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image
import where
p = argparse.ArgumentParser()
p.add_argument('gba'); p.add_argument('keys'); p.add_argument('frames')
p.add_argument('--build', default='build'); p.add_argument('--name', default='vsmgba'); p.add_argument('--out')
a, extra = p.parse_known_args()
frames = [int(x) for x in a.frames.split(',')]
d = tempfile.mkdtemp(prefix='vsmgba')
want = sorted({f + o for f in frames for o in range(-3, 4)})
jobs = [subprocess.Popen([where.MGBA, a.gba, a.keys, d + '/mg_', *map(str, want)], env=dict(os.environ, SAV=d + '/mg.sav', CLOCK='1767268800')),
        subprocess.Popen([sys.executable, where.ROOT + '/tests/compare.py', a.gba, str(max(frames) + 1), '--dynarec', '--script', a.keys, '--name', a.name, '--shots',
                          a.frames, '--scale', '12', '--clock', '2026-01-01 12:00', '--build', a.build] + extra, stdout=subprocess.DEVNULL),
        subprocess.Popen([where.ROOT + '/build/host/host_lazy', a.gba, str(max(frames) + 4), d + '/pc.log', 'save=4', 'rtc=1', 'pages=126', 'script=' + a.keys,
                          f'shots={d}/pc_', 'at=' + ','.join(map(str, want))], stdout=subprocess.DEVNULL)]
for j in jobs:
    j.wait()


def load(path):
    im = np.asarray(Image.open(path).convert('RGB')).astype(int)
    return im[::im.shape[0] // 160, ::im.shape[1] // 240] >> 3


def off(x, y):
    e = np.abs(x - y).max(axis=2)
    return int((e > 0).sum()), int((e > 1).sum()), int(e.max())


for f in frames:
    n = load(f'{where.ROOT}/build/cmp/{a.name}.run/shot_{f:05d}.png')
    line = [f'frame {f}:']
    best = {}
    for k, name in (('mg', 'mGBA'), ('pc', 'gpSP')):
        there = [o for o in range(-3, 4) if os.path.exists(f'{d}/{k}_{f + o:05d}.ppm')]
        o = min(there, key=lambda o: (off(load(f'{d}/{k}_{f + o:05d}.ppm'), n)[1::-1], abs(o)))
        best[k] = load(f'{d}/{k}_{f + o:05d}.ppm')
        x = off(best[k], n)
        line.append(f'{name} {x[0]} dots differ, {x[1]} by more than a step (worst {x[2]}{f", {o:+d} frames" if o else ""});')
    print(*line)
    if a.out:
        m = np.repeat(np.minimum(np.abs(best['mg'] - n).max(axis=2) * 32, 255)[:, :, None], 3, 2)
        Image.fromarray(np.concatenate([best['mg'] << 3, n << 3, best['pc'] << 3, m], axis=1).astype('u1')).save(f'{a.out}{f:05d}.png')
shutil.rmtree(d)
