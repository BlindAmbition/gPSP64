#!/usr/bin/env python3
"""batch.py LIST FRAMES [compare.py options]: compare several games, two at a time. LIST: numbers of build/hb/list.txt"""
import subprocess
import sys
import os
from concurrent.futures import ThreadPoolExecutor
import where
HERE = os.path.dirname(os.path.abspath(__file__))
names = {l[:3]: l[25:].strip() for l in open(f'{HERE}/../build/hb/list.txt')}
def one(n):
    n = f'{int(n):03d}'
    r = subprocess.run([sys.executable, f'{HERE}/compare.py', where.GAMES + '/' + names[n], sys.argv[2],
                        '--script', f'{HERE}/keys.txt', '--name', n] + sys.argv[3:], capture_output=True, text=True)
    print((r.stdout + r.stderr).strip().split('\n')[-1], '|', names[n].split('/')[0][:40], flush=True)
    return r.returncode
with ThreadPoolExecutor(2) as ex:
    bad = sum(bool(r) for r in ex.map(one, sys.argv[1].split(',')))
print(f'{bad} with differences')
