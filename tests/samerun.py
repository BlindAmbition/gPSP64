#!/usr/bin/env python3
"""samerun.py GAME FRAMES KEYS "OPTIONS A" "OPTIONS B"   two compare.py runs that should give the same pictures, sound and memory"""
import os, subprocess, sys
import numpy as np
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
got = []
for i, o in enumerate(sys.argv[4:6]):
    n = f'same{i}_{os.getpid()}'
    env = dict(os.environ)
    r = subprocess.run([sys.executable, f'{R}/tests/compare.py', sys.argv[1], sys.argv[2], '--dynarec', '--memory', '--script', sys.argv[3], '--name', n, '--scale', os.environ.get('SCALE', '6')] + o.split(),
                       capture_output=True, text=True, env=env)
    p = f'{R}/build/cmp/{n}.got'
    got.append(np.fromfile(p, dtype='<u4').reshape(-1, 5) if os.path.exists(p) else np.zeros((0, 5), '<u4'))
    subprocess.run(['rm', '-rf', p, f'{R}/build/cmp/{n}.run', f'{R}/build/cmp/{n}.z64', f'{R}/build/cmp/{n}.log'])
a, b = got
n = min(len(a), len(b))
d = [np.nonzero(a[:n, c] != b[:n, c])[0] for c in range(3)]
print(f'{os.path.basename(sys.argv[1])[:40]}: {n} frames; ' + ', '.join(f'{w} differs in {len(x)}' + (f' from {x[0]}' if len(x) else '') for w, x in zip(('picture', 'sound', 'memory'), d)))
