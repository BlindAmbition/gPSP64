#!/usr/bin/env python3
"""blocks.py NAME GAME.gba [N] [KEYHEX]   the N translated blocks that cost most in the last --profile run, GBA code next to N64 code"""
import os, re, subprocess, sys, tempfile
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
name, gba = sys.argv[1:3]
count = int(sys.argv[3]) if len(sys.argv) > 3 else 5
only = int(sys.argv[4], 16) if len(sys.argv) > 4 else None
run = f'{ROOT}/build/cmp/{name}.run'
elf = os.environ.get('ELF', f'{ROOT}/build/player.elf')
nm = subprocess.run(['llvm-nm', elf], capture_output=True, text=True).stdout
sym = {m[2]: int(m[1], 16) for m in re.finditer(r'^([0-9a-f]+) \w (\S+)$', nm, re.M)}
ram = np.fromfile(run + '/ram.bin', dtype='<u4')
prof = np.fromfile(run + '/prof.bin', dtype='<u4').reshape(4, -1)
w = lambda a: int(ram[(a & 0x7FFFFF) >> 2])
base = sym['rom_translation_cache']
now = w(sym['rom_part'])
size = (sym['ram_translation_cache'] - base) & ~0x3FFF
blocks = []
for p in range(16):
    at = base + (p * size // 16 if p else w(sym['rom_first_block']))
    end = w(sym['rom_translation_ptr']) if p == now else base + w(sym['rom_part_used'] + p * 4)
    while at < end:
        key, nxt, total, x = w(at), w(at + 4), w(at + 8), w(at + 12)
        if not total: break
        if key != 0xFFFFFFFF:
            a = ((at + 16) & 0x7FFFFF) >> 2
            b = ((at + total) & 0x7FFFFF) >> 2
            blocks.append((int(prof[0][a:b].sum()), int(prof[1][a:b].sum()), key, at, total, x >> 16, x >> 8 & 0xFF))
        at += total
print(f'{len(blocks)} blocks, {sum(b[4] for b in blocks) >> 10} KB; GBA instructions {sum(b[5] for b in blocks)}, N64 words {sum((b[4] - 16) // 4 for b in blocks)}')
rom = open(gba, 'rb').read()
def dis(triple, data, addr, extra=()):
    with tempfile.NamedTemporaryFile(suffix='.bin') as f, tempfile.NamedTemporaryFile(suffix='.o') as o:
        f.write(data); f.flush()
        arch = 'elf32-littlearm' if 'arm' in triple or 'thumb' in triple else 'elf32-tradbigmips'
        subprocess.run(['llvm-objcopy', '-I', 'binary', '-O', arch, f.name, o.name], check=True)
        t = subprocess.run(['llvm-objdump', '-D', f'--triple={triple}', f'--adjust-vma={addr:#x}', '-z', *extra, o.name], capture_output=True, text=True).stdout
    out = {}
    for l in t.split('\n'):
        m = re.match(r'\s*([0-9a-f]+): ((?:[0-9a-f]{2,8} )+)\s*(.*)', l)
        if m: out[int(m[1], 16) & 0xFFFFFFFF] = re.sub(r'\s*<.*?>|\t', lambda k: ' ' if k[0] == '\t' else '', m[3]).strip()
    return out
blocks.sort(reverse=True)
for cyc, ins, key, at, total, n, first in blocks if only is not None else blocks[:count]:
    if only is not None and key != only: continue
    pc, thumb = key & ~1, key & 1
    width = 2 if thumb else 4
    print(f'\n=== {key:08x}: {cyc} cycles, {ins} instructions run, {n} GBA -> {(total - 16) // 4} words')
    lens = np.array([w(at + total - ((n + 7) & ~7) + i) for i in range(0, (n + 7) & ~7, 4)], dtype='>u4').tobytes()[:n]
    g = dis('thumbv4t-none-eabi' if thumb else 'armv4t-none-eabi', rom[pc & 0x1FFFFFF:(pc & 0x1FFFFFF) + n * width + 4], pc)
    code = np.array([w(at + 16 + i) for i in range(0, total - 16, 4)], dtype='>u4').tobytes()
    m = dis('mips-unknown-elf', code, at + 16, ('--mcpu=mips3',))
    pos = 0
    def show(k, label):
        global pos
        for i in range(k):
            a = at + 16 + pos * 4
            c = int(prof[1][(a & 0x7FFFFF) >> 2])
            print(f'  {label if i == 0 else "":42} {a:08x} {c:7} {m.get(a, "?")}')
            pos += 1
    show(first, '(entry)')
    for i in range(n): show(lens[i], f'{pc + i * width:08x} {g.get(pc + i * width, "?")}')
    rest = (total - 16 - ((n + 7) & ~7)) // 4 - pos
    show(rest, '(exits)')
