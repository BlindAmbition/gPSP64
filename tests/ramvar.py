#!/usr/bin/env python3
"""ramvar.py NAME SYMBOL [WORDS]   words of a variable in the memory left by a compare.py run"""
import os, re, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout
name, sym = sys.argv[1:3]
n = int(sys.argv[3]) if len(sys.argv) > 3 else 1
ram = np.fromfile(f'{ROOT}/build/cmp/{name}.run/ram.bin', dtype='<u4')
at = int(sym, 16) if re.fullmatch('8[0-9a-f]{7}', sym) else int(re.search(rf'^([0-9a-f]+) \w {sym}$', nm, re.M)[1], 16)
for i in range(0, n, 8):
    print(f'{at + i * 4:08x}:', ' '.join(f'{v:08x}' for v in ram[(at & 0x7FFFFF) // 4 + i:][:min(8, n - i)]))
