#!/usr/bin/env python3
"""sweep.py OUT FRAMES [compare.py options]: every game of build/hb/list.txt, two at a time, using a copy of the player"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
import where
HERE = os.path.dirname(os.path.abspath(__file__))
names = {l[:3]: l[25:].strip() for l in open(f'{HERE}/../build/hb/list.txt')}
step = int(os.environ.get('STEP', '1'))
def one(n):
    try:
        r = subprocess.run([sys.executable, f'{HERE}/compare.py', where.GAMES + '/' + names[n], sys.argv[2],
                            '--script', f'{HERE}/keys.txt', '--name', 's' + n] + sys.argv[3:], capture_output=True, text=True, timeout=300)
        t = (r.stdout + r.stderr).strip().split('\n')[-1]
    except subprocess.TimeoutExpired:
        t = f's{n}: timeout'
    with open(sys.argv[1], 'a') as f:
        f.write(f'{t} | {names[n].split("/")[0][:40]}\n')
    for x in ('ram.bin', 'prof.bin', 'marks.bin'):
        try: os.remove(f'{HERE}/../build/cmp/s{n}.run/{x}')
        except OSError: pass
    try: os.remove(f'{HERE}/../build/cmp/s{n}.z64')
    except OSError: pass
with ThreadPoolExecutor(int(os.environ.get('JOBS', '2'))) as ex:
    list(ex.map(one, sorted(names)[::step]))
