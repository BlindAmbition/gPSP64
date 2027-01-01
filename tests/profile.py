#!/usr/bin/env python3
"""profile.py NAME [rows]   where the time went in the last compare.py --profile run (estimated N64 CPU cycles)"""
import bisect
import os
import re
import subprocess
import sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
run = f'{ROOT}/build/cmp/{sys.argv[1]}.run'
rows = int(sys.argv[2]) if len(sys.argv) > 2 else 25
BUDGET = 93750000 / 59.7275
m = np.fromfile(run + '/marks.bin', dtype='<u8').reshape(-1, 6)
a = [i for i in range(len(m)) if m[i, 0] == 1000]
b = [i for i in range(len(m)) if m[i, 0] == 1001]
lo, hi = (a[0], b[0]) if a and b else (0, len(m))
sel = m[lo:hi]
start = sel[sel[:, 0] == 1]
stop = sel[sel[:, 0] == 3]
n = min(len(start), len(stop))
cyc = (stop[:n, 1] - start[:n, 1]).astype(float)
ins = (stop[:n, 2] - start[:n, 2]).astype(float)
dm, wb, im = [(stop[:n, k] - start[:n, k]).astype(float).mean() for k in (3, 4, 5)]
print(f'{n} frames: mean {cyc.mean() / 1000:.0f}K cycles a frame ({cyc.mean() / BUDGET * 100:.0f}% of a stock N64), '
      f'worst {cyc.max() / 1000:.0f}K ({cyc.max() / BUDGET * 100:.0f}%)')
print(f'  {ins.mean() / 1000:.0f}K instructions, {im:.0f} code misses, {dm:.0f} data misses, {wb:.0f} write-backs, {cyc.mean() / ins.mean():.2f} cycles per instruction')
prof = np.fromfile(run + '/prof.bin', dtype='<u4').reshape(4, -1)              # cycles, instructions, waiting for code, for data
sym = []
for line in subprocess.run(['llvm-nm', '-n', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout.splitlines():
    x = re.match(r'^([0-9a-f]+) (\w) (\S+)$', line)
    if x and x[2] in 'tTbBdDrR' and not x[3].startswith('$') and not x[3].startswith('.L'):
        sym.append((int(x[1], 16) & 0x7FFFFF, x[3]))
sym.sort()
at = [s[0] for s in sym]
tot = {}
for slot in np.nonzero(prof[0])[0]:
    i = bisect.bisect_right(at, slot * 4) - 1
    k = sym[i][1] if i >= 0 else '?'
    t = tot.setdefault(k, [0, 0, 0, 0])
    for j in range(4):
        t[j] += int(prof[j][slot])
total = sum(t[0] for t in tot.values())
for k, t in sorted(tot.items(), key=lambda x: -x[1][0])[:rows]:
    print(f'{t[0] / total * 100:5.1f}%  {t[0] / n / 1000:7.1f}K cycles  {t[1] / n / 1000:7.1f}K instr  {t[2] / n / 1000:6.1f}K code wait  {t[3] / n / 1000:6.1f}K data wait   {k}')
