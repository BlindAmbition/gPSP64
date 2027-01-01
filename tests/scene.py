#!/usr/bin/env python3
"""scene.py OUT.png GAME.gba KEYS FRAME,FRAME,... [--sav FILE] [--no-n64] [--no-mgba] [--cols N] [compare.py options]
One run of a game with the buttons in KEYS, and these moments of it from mGBA, from gpSP on the PC and from the emulated N64."""
import argparse, datetime, os, shutil, subprocess, sys, tempfile
import where
from PIL import Image, ImageDraw
p = argparse.ArgumentParser()
p.add_argument('out'); p.add_argument('gba'); p.add_argument('keys'); p.add_argument('frames')
p.add_argument('--clock', default='2026-01-01 12:00'); p.add_argument('--sav'); p.add_argument('--no-n64', action='store_true'); p.add_argument('--no-mgba', action='store_true')
p.add_argument('--no-pc', action='store_true')
p.add_argument('--cols', type=int, default=2); p.add_argument('--name', default='scene'); p.add_argument('--scale', default='6')
a, extra = p.parse_known_args()
clock = datetime.datetime.fromisoformat(a.clock + '+00:00')
since = clock - datetime.datetime.fromisoformat('2000-01-01 00:00+00:00')
frames = sorted(int(x) for x in a.frames.split(','))
d = tempfile.mkdtemp(prefix='scene')
jobs, columns = [], []
if not a.no_mgba:
    sav = d + '/mg.sav'
    if a.sav:
        shutil.copy(a.sav, sav)
    jobs.append(subprocess.Popen([where.MGBA, a.gba, a.keys, d + '/mg_', *map(str, frames)], env=dict(os.environ, SAV=sav, CLOCK=str(int(clock.timestamp())))))
    columns.append(('mGBA', d + '/mg_%05d.ppm'))
if not a.no_n64:
    jobs.append(subprocess.Popen([sys.executable, f'{where.ROOT}/tests/compare.py', a.gba, str(frames[-1] + 1), '--dynarec', '--script', a.keys, '--name', a.name,
                                  '--shots', ','.join(map(str, frames)), '--scale', a.scale, '--clock', a.clock] + (['--sav', a.sav] if a.sav else []) + extra))
    columns.append(('N64', f'{where.ROOT}/build/cmp/{a.name}.run/shot_%05d.png'))
if not a.no_pc:
    jobs.append(subprocess.Popen([f'{where.ROOT}/build/host/host_lazy', a.gba, str(frames[-1] + 1), d + '/pc.log', 'save=4', 'rtc=1', 'pages=126', f'clock={since.days},{since.seconds // 60}', f'script={a.keys}',
                                  f'shots={d}/pc_', 'at=' + ','.join(map(str, frames))] + ([f'sav={a.sav}'] if a.sav else [])))
    columns.append(('gpSP on PC', d + '/pc_%05d.ppm'))
for j in jobs:
    j.wait()
W, H = len(columns) * 162 + 8, 121
s = Image.new('RGB', (a.cols * W, -(-len(frames) // a.cols) * H), (70, 70, 70))
t = ImageDraw.Draw(s)
for i, f in enumerate(frames):
    x, y = i % a.cols * W, i // a.cols * H
    for k, (name, path) in enumerate(columns):
        t.text((x + k * 162 + 2, y + 1), f'{f} {name}', fill=(255, 255, 0))
        if os.path.exists(path % f):
            s.paste(Image.open(path % f).convert('RGB').resize((160, 107), Image.BILINEAR), (x + k * 162, y + 13))
s.save(a.out)
shutil.rmtree(d)
print(a.out, s.size)
