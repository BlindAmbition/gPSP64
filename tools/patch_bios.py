#!/usr/bin/env python3
"""patch_bios.py core/open_gba_bios.bin   puts core/bios-source/copy.s into the free BIOS (needs clang; already done in the file here)"""
import os, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
rom = bytearray(open(sys.argv[1], 'rb').read())
places = {'.cpuset': (0x614, 0x720), '.fastset': (0x720, 0x7D8)}
first = {0x614: '0e0410e3', 0x720: '0e0410e3'}
with tempfile.TemporaryDirectory() as d:
    subprocess.run(['clang', '--target=armv4t-none-eabi', '-c', f'{here}/../core/bios-source/copy.s', '-o', d + '/o'], check=True)
    for name, (a, b) in places.items():
        subprocess.run(['llvm-objcopy', '-O', 'binary', '-j', name, d + '/o', d + '/b'], check=True)
        code = open(d + '/b', 'rb').read()
        assert len(code) <= b - a, f'{name}: {len(code)} bytes, room for {b - a}'
        assert rom[a:a + 4].hex() == first[a], 'not the BIOS this was made for'
        rom[a:b] = code.ljust(b - a, b'\0')
        print(f'{name}: {len(code)} of {b - a} bytes at {a:#x}')
open(sys.argv[1], 'wb').write(rom)
