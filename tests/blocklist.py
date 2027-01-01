#!/usr/bin/env python3
"""blocklist.py NAME [FROM [COUNT]]   the ROM translation cache in the order it was filled: address, GBA address (bit 0: Thumb), size"""
import os, re, subprocess, sys
import numpy as np
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{R}/build/player.elf')], capture_output=True, text=True).stdout
sym = {m[2]: int(m[1], 16) for m in re.finditer(r'^([0-9a-f]+) \w (\S+)$', nm, re.M)}
ram = np.fromfile(f'{R}/build/cmp/{sys.argv[1]}.run/ram.bin', dtype='<u4')
w = lambda a: int(ram[(a & 0x7FFFFF) >> 2])
base = sym['rom_translation_cache']; now = w(sym['rom_part']); top = w(sym['rom_translation_ptr']) - base; size = (sym['ram_translation_cache'] - base) & ~0x3FFF
print(f'cache {base:08x}, part {now} filled up to {base + top:08x}, emptied {w(sym["rom_cache_flushes"])} times, {w(sym["rom_link_count"])} links')
L = []
for p in [(now + 1 + i) % 16 for i in range(16)]:
    at = base + (p * size // 16 if p else w(sym['rom_first_block'])); end = base + (top if p == now else w(sym['rom_part_used'] + p * 4))
    while at < end:
        k, n, t, x = w(at), w(at + 4), w(at + 8), w(at + 12)
        if not t or t > 0x10000: L.append((at, k, t, -1)); break
        L.append((at, k, t, x >> 16)); at += t
a = int(sys.argv[2]) if len(sys.argv) > 2 else 0
for x in L[a:][:int(sys.argv[3]) if len(sys.argv) > 3 else 40]: print(f'{x[0]:08x} key {x[1]:08x} total {x[2]:x} instructions {x[3]}')
