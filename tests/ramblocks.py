#!/usr/bin/env python3
"""ramblocks.py NAME [N] [KEYHEX]   the same as blocks.py for code the game keeps in RAM"""
import os, re, subprocess, sys, tempfile
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
name = sys.argv[1]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 5
only = int(sys.argv[3], 16) if len(sys.argv) > 3 else None
run = f'{ROOT}/build/cmp/{name}.run'
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout
sym = {m[2]: int(m[1], 16) for m in re.finditer(r'^([0-9a-f]+) \w (\S+)$', nm, re.M)}
ram = np.fromfile(run + '/ram.bin', dtype='<u4')
prof = np.fromfile(run + '/prof.bin', dtype='<u4').reshape(4, -1)
m = np.fromfile(run + '/marks.bin', dtype='<u8').reshape(-1, 6)
lo, hi = [int(np.nonzero(m[:, 0] == k)[0][0]) for k in (1000, 1001)]
frames = int((m[lo:hi, 0] == 1).sum())
w = lambda a: int(ram[(a & 0x7FFFFF) >> 2])
def data(a, n): return np.array([w(a + i * 4) for i in range(n)], dtype='>u4').tobytes()
def dis(triple, code, addr, extra=()):
    with tempfile.NamedTemporaryFile(suffix='.bin') as f, tempfile.NamedTemporaryFile(suffix='.o') as o:
        f.write(code); f.flush()
        arch = 'elf32-littlearm' if 'arm' in triple or 'thumb' in triple else 'elf32-tradbigmips'
        subprocess.run(['llvm-objcopy', '-I', 'binary', '-O', arch, f.name, o.name], check=True)
        t = subprocess.run(['llvm-objdump', '-D', f'--triple={triple}', f'--adjust-vma={addr:#x}', '-z', *extra, o.name], capture_output=True, text=True).stdout
    return {int(k[1], 16) & 0xFFFFFFFF: re.sub(r'\s*<.*?>|\t', lambda q: ' ' if q[0] == '\t' else '', k[2]).strip()
            for k in re.finditer(r'^\s*([0-9a-f]+): (?:[0-9a-f]{2,8} )+\s*(.*)$', t, re.M)}
HEAD = 40                                           # ram_head: 6 words and a block_head of 4
at, end = sym['ram_translation_cache'], w(sym['ram_translation_ptr'])
blocks = []
while at < end:
    nxt, place, source, copy, words, _, key, _, total, x = [w(at + i * 4) for i in range(10)]
    if not total: break
    if key != 0xFFFFFFFF:
        a, b = ((at + HEAD) & 0x7FFFFF) >> 2, ((at + total) & 0x7FFFFF) >> 2
        blocks.append((int(prof[0][a:b].sum()), int(prof[1][a:b].sum()), key, at, total, x >> 16, x >> 8 & 0xFF, copy, words, int(prof[2][a:b].sum()), int(prof[3][a:b].sum())))
    at += total
blocks.sort(reverse=True)
print(f'{len(blocks)} blocks, {(end - sym["ram_translation_cache"]) >> 10} KB; {sum(b[0] for b in blocks) / frames / 1000:.1f}K cycles and {sum(b[1] for b in blocks) / frames / 1000:.1f}K instructions a frame')
for cyc, ins, key, at, total, n, first, copy, words, cw, dw in blocks if only is not None else blocks[:count]:
    if only is not None and key != only: continue
    pc, thumb = key & ~1, key & 1
    width = 2 if thumb else 4
    print(f'\n=== {key:08x}: a frame {cyc / frames / 1000:.1f}K cycles ({cw / frames / 1000:.1f}K waiting for code, {dw / frames / 1000:.1f}K for data), {ins / frames / 1000:.1f}K instructions; {n} GBA instructions')
    if only is None and count > 12: continue
    list_at = (copy & ~7) - ((n + 7) & ~7)
    lens = data(list_at, (n + 7) // 4 + 1)[:n]
    g = dis('thumbv4t-none-eabi' if thumb else 'armv4t-none-eabi', b''.join(np.frombuffer(data(copy, words), '>u4').astype('<u4').tobytes() for _ in (0,)), pc & ~3)
    m2 = dis('mips-unknown-elf', data(at + HEAD, (list_at - at - HEAD) // 4), at + HEAD, ('--mcpu=mips3',))
    pos = 0
    def show(k, label):
        global pos
        for i in range(k):
            a = at + HEAD + pos * 4
            print(f'  {label if i == 0 else "":52} {a:08x} {int(prof[1][(a & 0x7FFFFF) >> 2]) / frames:8.1f} {m2.get(a, "?")}')
            pos += 1
    show(first, '(entry)')
    for i in range(n): show(lens[i], f'{pc + i * width:08x} {g.get(pc + i * width, "?")}')
    show((list_at - at - HEAD) // 4 - pos, '(exits)')
