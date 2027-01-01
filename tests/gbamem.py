#!/usr/bin/env python3
"""gbamem.py NAME iwram|ewram|vram OUT.bin   GBA memory left by a compare.py --stop run, in the GBA's byte order (for gbadis.py)"""
import os, re, subprocess, sys
import numpy as np
from where import ROOT
nm = subprocess.run(['llvm-nm', os.environ.get('ELF', f'{ROOT}/build/player.elf')], capture_output=True, text=True).stdout
what = {'iwram': ('iwram_data', 0x8000), 'ewram': ('ewram', 0x40000), 'vram': ('vram', 0x18000)}[sys.argv[2]]
at = int(re.search(rf'^([0-9a-f]+) \w {what[0]}$', nm, re.M)[1], 16) & 0x7FFFFF
np.fromfile(f'{ROOT}/build/cmp/{sys.argv[1]}.run/ram.bin', dtype='<u4')[at // 4:][:what[1] // 4].astype('<u4').tofile(sys.argv[3])
