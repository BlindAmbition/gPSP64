#!/usr/bin/env python3
"""ramdis.py NAME ADDRESS WORDS   disassembles memory left by a compare.py run (translated code, detours)"""
import os, re, subprocess, sys, tempfile
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
at, n = int(sys.argv[2], 16), int(sys.argv[3])
ram = np.fromfile(f'{ROOT}/build/cmp/{sys.argv[1]}.run/ram.bin', dtype='<u4')
with tempfile.NamedTemporaryFile(suffix='.bin') as f, tempfile.NamedTemporaryFile(suffix='.o') as o:
    f.write(ram[(at & 0x7FFFFF) // 4:][:n].astype('>u4').tobytes()); f.flush()
    subprocess.run(['llvm-objcopy', '-I', 'binary', '-O', 'elf32-tradbigmips', f.name, o.name], check=True)
    t = subprocess.run(['llvm-objdump', '-D', '--triple=mips-unknown-elf', '--mcpu=mips3', f'--adjust-vma={at:#x}', '-z', o.name], capture_output=True, text=True).stdout
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout
sym = {int(m[1], 16): m[2] for m in re.finditer(r'^(8[0-9a-f]{7}) \w (\S+)$', nm, re.M)}
for l in t.split('\n'):
    m = re.match(r'\s*([0-9a-f]{8}): (?:[0-9a-f]{2} ){4}\s*(.*)', l)
    if m:
        x = re.sub(r'\s*<.*?>', '', m[2])
        k = re.search(r'\bj(?:al)?\s+0x([0-9a-f]+)', x)
        print(m[1], x, ('-> ' + sym.get(int(k[1], 16) | 0x80000000, '')) if k else '')
