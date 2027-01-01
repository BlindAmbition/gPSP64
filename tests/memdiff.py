#!/usr/bin/env python3
"""memdiff.py GAME.gba FRAMES NAME [compare.py options]   first differences in work RAM after FRAMES, N64 against PC"""
import os, re, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT + '/tools')
import build
game, frames, name = sys.argv[1:4]
code, save, rtc = build.look_at(open(game, 'rb').read())
nm = subprocess.run(['llvm-nm', f'{ROOT}/build/player.elf'], capture_output=True, text=True).stdout
sym = lambda n: int(re.search(rf'^([0-9a-f]+) \w {n}$', nm, re.M)[1], 16) & 0x7FFFFF
pages = (0x800000 - ((sym('_end') + 0x7FFF) & ~0x7FFF)) >> 15
script = sys.argv[sys.argv.index('--script') + 1] if '--script' in sys.argv else None
subprocess.run([f'{ROOT}/build/host/host_lazy', game, frames, '/tmp/x.log', f'save={build.SAVES[save]}', f'rtc={int(rtc)}', 'dump=/tmp/pc.mem']
               + ([f'script={script}'] if script else []) + [f'pages={pages}'], check=True)
subprocess.run([sys.executable, f'{ROOT}/tests/compare.py', game, frames, '--name', name, '--stop'] + sys.argv[4:])
ram = np.fromfile(f'{ROOT}/build/cmp/{name}.run/ram.bin', dtype='<u4')
pc = np.fromfile('/tmp/pc.mem', dtype='<u4')
n = np.concatenate([ram[sym('ewram') // 4:][:0x10000], ram[sym('iwram_data') // 4:][:0x2000]])
d = np.nonzero(n != pc[:0x12000])[0]
print(len(d), 'words differ')
r = ram[sym('reg') // 4:][:64]
q = pc[0x12000:0x12040]
for k in range(0, 24, 8):
    print('n64', ' '.join(f'{v:08x}' for v in r[k:k + 8])); print('pc ', ' '.join(f'{v:08x}' for v in q[k:k + 8]))
print(f'ticks n64 {ram[sym("cpu_ticks") // 4]:08x} pc {pc[0x12040]:08x}  cycles left n64 {r[33]:08x} pc {q[33]:08x}')
for k in d[:24]:
    a = 0x02000000 + k * 4 if k < 0x10000 else 0x03000000 + (k - 0x10000) * 4
    print(f'{a:08x} n64 {n[k]:08x} pc {pc[k]:08x}')
# with TRACE=frame in both builds: where the first event differs
if len(pc) > 0x12041:
    count = int(ram[sym('trace_count') // 4])
    a, b = ram[sym('trace_log') // 4:][:8192].reshape(-1, 2), pc[0x12042:0x12042 + 8192].reshape(-1, 2)
    m = min(count, int(pc[0x12041])) // 2
    bad = [i for i in range(m) if (a[i] != b[i]).any()]
    print(m, 'events traced,', len(bad), 'different' + (', first %d: n64 %08x %08x pc %08x %08x' % (bad[0], *a[bad[0]], *b[bad[0]]) if bad else ''))
