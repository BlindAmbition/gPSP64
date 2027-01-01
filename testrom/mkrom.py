#!/usr/bin/env python3
"""mkrom.py OUT.gba [MB]     builds the GBA test program with stock clang and lld; MB > 1 adds data to read back"""
import os
import struct
import subprocess
import sys

here = os.path.dirname(os.path.abspath(__file__))
out, size = sys.argv[1], int(float(sys.argv[2]) * 0x100000) if len(sys.argv) > 2 else 0
tmp = out + '.tmp'
os.makedirs(tmp, exist_ok=True)
T = ['--target=armv4t-none-eabi', '-mcpu=arm7tdmi']
subprocess.run(['clang', *T, '-mthumb', '-Os', '-ffreestanding', '-fno-builtin', '-fomit-frame-pointer', '-mno-unaligned-access', '-Wall',
                '-Wno-parentheses', f'-I{here}/../n64', '-c', f'{here}/main.c', '-o', f'{tmp}/main.o'], check=True)
subprocess.run(['clang', *T, '-c', f'{here}/start.s', '-o', f'{tmp}/start.o'], check=True)
subprocess.run(['ld.lld', '-T', f'{here}/link.ld', '-o', f'{tmp}/t.elf', f'{tmp}/start.o', f'{tmp}/main.o'], check=True)
subprocess.run(['llvm-objcopy', '-O', 'binary', '-j', '.text', '-j', '.iwram', f'{tmp}/t.elf', f'{tmp}/t.bin'], check=True)
rom = bytearray(open(f'{tmp}/t.bin', 'rb').read())
print(f'program: {len(rom)} bytes')
rom += bytes(-len(rom) % 0x40000)
if size > len(rom):
    first = len(rom) // 4
    last = size // 4
    import array
    a = array.array('I', bytes(4 * (last - first)))
    for i in range(first, last):
        a[i - first] = (i * 0x9E3779B1 ^ i << 13) & 0xFFFFFFFF
    if sys.byteorder == 'big':
        a.byteswap()
    rom += a.tobytes()
    # small routines (r0 = r0 * 9 + 5, r0 ^= r0 >> 3) across page edges
    code, n = struct.pack('<6H', 0x00C1, 0x1840, 0x3005, 0x08C1, 0x4048, 0x4770), 0
    spots = []
    while ((n * 4 + 5) << 17) + 6 <= size:
        spots.append(((n * 4 + 5) << 17) - 6)
        n += 1
    keep = {at: bytes(rom[at:at + 12]) for at in spots}
    for at in spots:
        rom[at:at + 12] = code
    info = rom.index(struct.pack('<I', 0x46415231) + bytes(12))
    # the words under the routines cannot be checked as data: the test program never looks at those (see check_cartridge)
    rom[info + 4:info + 16] = struct.pack('<3I', first, last, n)
rom[0xBD] = -(0x19 + sum(rom[0xA0:0xBD])) & 0xFF
open(out, 'wb').write(rom)
print(f'{out}: {len(rom) / 0x100000:.2f} MB')
