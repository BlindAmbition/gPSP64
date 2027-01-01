#!/usr/bin/env python3
"""hot.py NAME FUNCTION [MIN]   a function's code with how often each instruction ran, per frame, in the last --profile run"""
import os, re, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
run = f'{ROOT}/build/cmp/{sys.argv[1]}.run'
least = float(sys.argv[3]) if len(sys.argv) > 3 else 1
prof = np.fromfile(run + '/prof.bin', dtype='<u4').reshape(4, -1)
m = np.fromfile(run + '/marks.bin', dtype='<u8').reshape(-1, 6)
a = [i for i in range(len(m)) if m[i, 0] == 1000]; b = [i for i in range(len(m)) if m[i, 0] == 1001]
n = (m[a[0]:b[0], 0] == 1).sum() if a and b else (m[:, 0] == 1).sum()
nm = subprocess.run(['llvm-nm', '-n', f'{ROOT}/build/player.elf'], capture_output=True, text=True).stdout.splitlines()
sym = [(int(l.split()[0], 16), l.split()[2]) for l in nm if len(l.split()) == 3 and not l.split()[2].startswith(('$', '.L'))]
k = next(i for i, s in enumerate(sym) if s[1] == sys.argv[2])
start = sym[k][0]; end = next(s[0] for s in sym[k + 1:] if s[0] > start)
dis = subprocess.run(['llvm-objdump', '-d', '--no-show-raw-insn', f'--start-address={start}', f'--stop-address={end}', f'{ROOT}/build/player.elf'], capture_output=True, text=True).stdout
for l in dis.splitlines():
    x = re.match(r'\s*([0-9a-f]{8}):\s*(.*)', l)
    if not x: continue
    i = (int(x[1], 16) & 0x7FFFFF) >> 2
    c, cy = prof[1][i] / n, prof[0][i] / n
    if c >= least: print(f'{x[1]} {c:8.1f} {cy:8.1f}  {x[2]}')
