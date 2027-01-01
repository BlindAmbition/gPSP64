#!/usr/bin/env python3
"""gbadis.py GAME.gba ADDRESS WORDS [arm]   disassembles GBA code"""
import re, subprocess, sys, tempfile
rom = open(sys.argv[1], 'rb').read(); at = int(sys.argv[2], 16); n = int(sys.argv[3]); arm = len(sys.argv) > 4
with tempfile.NamedTemporaryFile(suffix='.bin') as f, tempfile.NamedTemporaryFile(suffix='.o') as o:
    f.write(rom[at & 0x1FFFFFF:][:n * (4 if arm else 2)]); f.flush()
    subprocess.run(['llvm-objcopy', '-I', 'binary', '-O', 'elf32-littlearm', f.name, o.name], check=True)
    t = subprocess.run(['llvm-objdump', '-D', '-j', '.data', '--triple=' + ('arm' if arm else 'thumb') + 'v4t-none-eabi', f'--adjust-vma={at:#x}', '-z', o.name], capture_output=True, text=True).stdout
for l in t.split('\n'):
    m = re.match(r'\s*([0-9a-f]+): ((?:[0-9a-f]{2,8} )+)\s*(.*)', l)
    if m: print(m[1], m[2], re.sub(r'\s*<.*?>', '', m[3]).replace('\t', ' '))
