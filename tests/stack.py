#!/usr/bin/env python3
"""stack.py NAME SP [WORDS]   words on the N64's stack that point into the program, with their functions (after a crash)"""
import bisect, os, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm = subprocess.run(['llvm-nm', '-n', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout.splitlines()
sym = [(int(l.split()[0], 16), l.split()[2]) for l in nm if len(l.split()) == 3 and l.split()[1].lower() == 't' and not l.split()[2].startswith(('$', '.L'))]
keys = [s[0] for s in sym]
ram = np.fromfile(f'{ROOT}/build/cmp/{sys.argv[1]}.run/ram.bin', dtype='<u4')
sp = int(sys.argv[2], 16)
for i in range(int(sys.argv[3]) if len(sys.argv) > 3 else 200):
    v = int(ram[((sp & 0x7FFFFF) >> 2) + i])
    k = bisect.bisect_right(keys, v) - 1
    if 0x80000400 <= v < 0x800D0000 and k >= 0 and v & 3 == 0: print(f'sp+{i * 4:4x}: {v:08x} {sym[k][1]}+{v - sym[k][0]:x}')
