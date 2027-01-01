#!/usr/bin/env python3
"""channels.py [HOST]: tests/gba/sound.c on mGBA and on our core (the PC build), setting by setting: loudness left and right,
and how alike the spectra are. REC=mGBA recorder (see rig/mgba-rec.c)."""
import os, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
host = sys.argv[1] if len(sys.argv) > 1 else 'build/host/host_sound'
subprocess.run(['sh', 'tests/gba/make.sh', 'sound'], check=True, stdout=subprocess.DEVNULL)
open('build/none.txt', 'w').close()
frames = 40 * 42
subprocess.run(['rig/mgba-rec', 'build/sound.gba', 'build/none.txt', '-', str(frames), 'build/snd.mgba', '63'], check=True, stdout=subprocess.DEVNULL)
subprocess.run([host, 'build/sound.gba', str(frames), 'build/snd.log', 'save=0', 'rec=build/snd.ours'], check=True, stdout=subprocess.DEVNULL)
m = np.fromfile('build/snd.mgba', '<i2').reshape(-1, 2).astype(float); m = (m[0::2] + m[1::2][:len(m[0::2])]) / 2      # 65536 -> 32768 Hz
o = np.fromfile('build/snd.ours', '<i2').reshape(-1, 2).astype(float)
def start(x):                                                   # the first sound
    return np.argmax(np.abs(np.diff(x[:, 0])) > 50)
sm, so = start(m), start(o)
print('first sound at', sm, so)
step = 40 * 280896 / 16777216 * 32768
spec = lambda x: np.abs(np.fft.rfft((x - x.mean()) * np.hanning(len(x))))
bad = 0
for c in range(39):
    a, b = m[int(sm + c * step):int(sm + (c + .8) * step)], o[int(so + c * step):int(so + (c + .8) * step)]
    n = min(len(a), len(b)); a, b = a[:n], b[:n]
    out = []
    for s in (0, 1):
        ra, rb = a[:, s].std(), b[:, s].std()
        fa, fb = spec(a[:, s]), spec(b[:, s])
        k = 40; fa, fb = [np.convolve(f, np.ones(9), 'same')[:len(f) // 2] for f in (fa, fb)]
        out.append((ra, rb, rb / ra if ra > 1 else (0 if rb < 1 else 9), np.dot(fa, fb) / (np.linalg.norm(fa) * np.linalg.norm(fb) + 1e-9)))
    print(f'{c:2d} ' + '   '.join(f'{x[0]:6.0f} {x[1]:6.0f}  x{x[2]:4.2f} like {x[3]:4.2f}' for x in out))
