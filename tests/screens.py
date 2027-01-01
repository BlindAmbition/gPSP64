#!/usr/bin/env python3
"""screens.py OUT.png NAME...   the last GBA picture left in memory by compare.py runs"""
import os
import re
import subprocess
import sys
import numpy as np
from PIL import Image, ImageDraw
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm = subprocess.run(['llvm-nm', f'{ROOT}/build/player.elf'], capture_output=True, text=True).stdout
sym = lambda n: int(re.search(rf'^([0-9a-f]+) \w {n}$', nm, re.M)[1], 16) & 0x7FFFFF
at = sym('frames')
size = (240 * 161 * 2 + 63) & ~63
names = sys.argv[2:]
W = 2
s = Image.new('RGB', (W * 244 * 1, -(-len(names) // W) * 176), (60, 60, 60))
d = ImageDraw.Draw(s)
for i, n in enumerate(names):
    ram = np.fromfile(f'{ROOT}/build/cmp/{n}.run/ram.bin', dtype='<u4').byteswap().tobytes()
    word = lambda n: int.from_bytes(ram[sym(n):sym(n) + 4], 'big', signed=True)
    which = word('video_waiting') if 0 <= word('video_waiting') < 3 else word('front')
    a = np.frombuffer(ram, dtype='>u2', count=240 * 160, offset=at + size * (which if 0 <= which < 3 else 1)).reshape(160, 240).astype(np.uint32)
    c = lambda v: (v << 3 | v >> 2).astype(np.uint8)
    rgb = np.dstack([c(a >> 11), c(a >> 6 & 31), c(a >> 1 & 31)])
    x, y = i % W * 244, i // W * 176
    s.paste(Image.fromarray(rgb), (x, y + 12))
    d.text((x + 2, y), n, fill=(255, 255, 0))
s.save(sys.argv[1])
