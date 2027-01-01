#!/usr/bin/env python3
"""hostcmp.py FRAMES [STEP]: gpSP's own timing against the port's event scheduling, on this PC, over all games"""
import os, subprocess, sys
import numpy as np
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT + '/tools')
import build
import where
names = {l[:3]: l[25:].strip() for l in open(f'{ROOT}/build/hb/list.txt')}
frames, step = int(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 1
only = sys.argv[3].split(',') if len(sys.argv) > 3 else None
os.makedirs(ROOT + '/build/hc', exist_ok=True)
def one(n):
    f = where.GAMES + '/' + names[n]
    g = open(f, 'rb').read()
    code, save, rtc = build.look_at(g)
    logs = []
    for h in ('host', 'host_lazy'):
        out = f'{ROOT}/build/hc/{n}.{h}'
        try:
            r = subprocess.run([f'{ROOT}/build/host/{h}', f, str(frames), out, f'save={build.SAVES[save]}', f'rtc={int(rtc)}',
                                f'script={ROOT}/tests/keys.txt'], timeout=120)
        except subprocess.TimeoutExpired:
            return n, f'{h} timed out'
        logs.append(np.fromfile(out, dtype='<u4').reshape(-1, 5))
        os.remove(out)
    a, b = logs
    m = min(len(a), len(b))
    if m < frames: return n, f'only {len(a)} / {len(b)} frames'
    p = (a[:, 0] != b[:, 0])
    near = sum(b[i, 0] in a[max(0, i - 3):i + 4, 0] for i in range(m)) * 100 // m
    s = (a[:, 1] != b[:, 1]).sum()
    return n, (p.sum(), near, s)
with ThreadPoolExecutor(2) as ex: res = list(ex.map(one, only or sorted(names)[::step]))
exact = sum(isinstance(r, tuple) and r[0] == 0 for _, r in res)
snd = sum(isinstance(r, tuple) and r[2] == 0 for _, r in res)
print(f'{len(res)} games, {frames} frames: every picture the same in {exact}, sound the same in {snd}')
for n, r in res:
    if not isinstance(r, tuple): print(n, r, names[n][:50])
    elif r[1] < 97: print(n, f'{r[0]} pictures differ, {r[1]}% appear within 3 frames, sound differs in {r[2]} frames', names[n][:50])
