#!/usr/bin/env python3
"""checkview.py NAME OUT.png   after compare.py --check: the last frame drawn by the RDP, by gpSP's renderer, and the difference"""
import os, re, subprocess, sys
import numpy as np
from PIL import Image
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout
sym = lambda n: int(re.search(rf'^([0-9a-f]+) \w {re.escape(n)}$', nm, re.M)[1], 16) & 0x7FFFFF
ram = np.fromfile(f'{ROOT}/build/cmp/{sys.argv[1]}.run/ram.bin', dtype='<u4').byteswap().tobytes()
def pic(at):
    a = np.frombuffer(ram, dtype='>u2', count=240 * 160, offset=at).reshape(160, 240).astype(np.int32)
    return np.dstack([a >> 11, a >> 6 & 31, a >> 1 & 31])
soft = pic(sym('main.check'))
size = (240 * 161 * 2 + 63) & ~63
best = min((pic(sym('frames') + size * i) for i in range(3)), key=lambda p: (np.abs(p - soft).max(axis=2) > 0).sum())
d = np.abs(best - soft).max(axis=2)
print('pixels that differ', (d > 0).sum(), 'by more than one step', (d > 1).sum(), 'more than three', (d > 3).sum())
up = lambda p: Image.fromarray((p * 8 + (p >> 2)).astype(np.uint8)).resize((480, 320), 0)
s = Image.new('RGB', (1448, 320))
s.paste(up(best), (0, 0)); s.paste(up(soft), (484, 0))
s.paste(up(np.dstack([d, d, d])), (968, 0))
s.save(sys.argv[2])
