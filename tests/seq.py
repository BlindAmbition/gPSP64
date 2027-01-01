#!/usr/bin/env python3
"""seq.py NAME: when each new picture first appears, PC and N64 side by side (after compare.py NAME)"""
import os, re, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
n = sys.argv[1]
ref = np.fromfile(f'{ROOT}/build/cmp/{n}.log', dtype='<u4').reshape(-1, 5)[:, 0]
nm = subprocess.run(['llvm-nm', f'{ROOT}/build/player.elf'], capture_output=True, text=True).stdout
at = int(re.search(r'^([0-9a-f]+) \w test_log$', nm, re.M)[1], 16) & 0x7FFFFF
ram = np.fromfile(f'{ROOT}/build/cmp/{n}.run/ram.bin', dtype='<u4')
got = ram[at // 4 + 2:at // 4 + 2 + int(ram[at // 4 + 1]) * 5].reshape(-1, 5)[:, 0]
def runs(a):
    out = []
    for i, v in enumerate(a):
        if not out or out[-1][1] != v: out.append([i, int(v), 1])
        else: out[-1][2] += 1
    return out
A, B = runs(ref), runs(got[:len(ref)])
known = {v for _, v, _ in A}
pc = {v: i for i, v, _ in reversed(A)}
for i, v, k in B[:int(sys.argv[2]) if len(sys.argv) > 2 else 60]:
    print(f'N64 frame {i:4d} for {k:3d}: ' + (f'PC frame {pc[v]}' if v in known else 'not in the PC run'))
