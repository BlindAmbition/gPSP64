#!/usr/bin/env python3
"""sidebyside.py OUT.png KEYS GAME...   mGBA next to the emulated N64 for homebrew games (numbers from build/hb/list.txt or .gba files):
some moments of each. Frame numbers are GBA frames; the N64 run is a compare.py run with its pictures taken from memory."""
import os, subprocess, sys
import where
from PIL import Image, ImageDraw
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out, keys, games = sys.argv[1], sys.argv[2], sys.argv[3:]
names = {l[:3]: l[25:].strip() for l in open(f'{ROOT}/build/hb/list.txt')} if os.path.exists(f'{ROOT}/build/hb/list.txt') else {}
frames = [int(x) for x in os.environ.get('FRAMES', '150,299').split(',')]
extra = os.environ.get('OPTS', '').split()
sheet = Image.new('RGB', (len(frames) * 2 * 162, len(games) * 122), (70, 70, 70))
d = ImageDraw.Draw(sheet)
for gi, g in enumerate(games):
    rom = f'{where.GAMES}/{names[g]}' if g in names else g
    n = 'sb' + g[-12:].replace('/', '_').replace('.', '_')
    subprocess.run([where.MGBA, rom, keys, f'/tmp/{n}_mg_'] + [str(f) for f in frames], capture_output=True)
    for fi, f in enumerate(frames):
        subprocess.run([sys.executable, f'{ROOT}/tests/compare.py', rom, str(f + 1), '--dynarec', '--script', keys, '--name', n, '--stop', '--scale', os.environ.get('SCALE', '12')] + extra,
                       capture_output=True)
        subprocess.run([sys.executable, f'{ROOT}/tests/screens.py', f'/tmp/{n}.png', n], capture_output=True)
        x, y = fi * 324, gi * 122
        for k, p in enumerate((f'/tmp/{n}_mg_{f:05d}.ppm', f'/tmp/{n}.png')):
            if not os.path.exists(p): continue
            im = Image.open(p).convert('RGB')
            if k: im = im.crop((0, 12, 240, 172))
            sheet.paste(im.resize((160, 107)), (x + k * 162, y + 13))
        d.text((x + 2, y + 1), f'{g} frame {f}: mGBA | N64', fill=(255, 255, 0))
sheet.save(out)
