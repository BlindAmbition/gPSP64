#!/usr/bin/env python3
"""film.py ROM.z64 FRAMES EVERY OUT.png [--from N] [--keys N64KEYS] [--sram FILE] [--audio FILE] [--opt k=v]
Runs an N64 ROM in the test emulator and puts its screen, every EVERY frames, on one sheet.
N64KEYS: "from-to:id,..." with RetroPad ids: 0 A, 1 (Y) B, 3 Start, 4-7 up down left right, 10 L, 11 R, 12 Z"""
import argparse, glob, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw
import where
p = argparse.ArgumentParser()
p.add_argument('rom'); p.add_argument('frames', type=int); p.add_argument('every', type=int); p.add_argument('out')
p.add_argument('--from', dest='first', type=int, default=0)
p.add_argument('--keys'); p.add_argument('--sram'); p.add_argument('--audio')
p.add_argument('--host', default=where.HOST)
p.add_argument('--emulator', default=where.EMULATOR)
p.add_argument('--opt', action='append', default=[])
p.add_argument('--log', action='store_true')
p.add_argument('--cols', type=int, default=4)
a = p.parse_args()
d = tempfile.mkdtemp(prefix='film')
os.makedirs(d + '/lrhost-system')
env = dict(os.environ, LRHOST_VERBOSE='1', LRHOST_DUMPDIR=d, LRHOST_DUMP_FROM=str(a.first), LRHOST_DUMP_TO=str(a.frames), LRHOST_DUMP_EVERY=str(a.every))
if a.keys: env['LRHOST_INPUT'] = a.keys
if a.sram: env['LRHOST_SRAM'] = os.path.abspath(a.sram)
if a.audio: env['LRHOST_AUDIODUMP'] = os.path.abspath(a.audio)
r = subprocess.run([a.host, a.emulator, os.path.abspath(a.rom), str(a.frames), 'parallel-n64-gfxplugin=angrylion', 'parallel-n64-rspplugin=cxd4', 'parallel-n64-angrylion-sync=High', 'parallel-n64-angrylion-multithread=off',
                    'parallel-n64-cpucore=pure_interpreter'] + a.opt, cwd=d, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
if a.log: print(r.stdout[-9000000:])
fs = sorted(glob.glob(d + '/*.raw'))
s = Image.new('RGB', (a.cols * 324, -(-len(fs) // a.cols) * 256), (60, 60, 60))
dr = ImageDraw.Draw(s)
for i, f in enumerate(fs):
    w, h = map(int, open(f + '.size').read().split()[:2])
    raw = open(f, 'rb').read()
    if len(raw) == w * h * 4:
        v = np.frombuffer(raw, np.uint32).reshape(h, w)
        rgb = np.dstack([(v >> 16) & 255, (v >> 8) & 255, v & 255]).astype(np.uint8)
    else:
        v = np.frombuffer(raw, np.uint16).reshape(h, w)
        rgb = np.dstack([(v >> 11) * 8, ((v >> 5) & 63) * 4, (v & 31) * 8]).astype(np.uint8)
    x, y = i % a.cols * 324, i // a.cols * 256
    s.paste(Image.fromarray(rgb).resize((320, 240)), (x, y + 14))
    dr.text((x + 2, y + 1), os.path.basename(f)[:-4], fill=(255, 255, 0))
s.save(a.out)
print(len(fs), 'pictures', a.out, '| exit code', r.returncode)
shutil.rmtree(d)
