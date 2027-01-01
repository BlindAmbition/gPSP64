#!/usr/bin/env python3
"""load.py NAME [--every 30] [--from A --to B] [--top N] [--page MS]   how much of a stock N64's time each GBA frame of a compare.py run took
Cycles from the emulator's cost model (marks.bin) between the start of a frame and its finished sound, as a share of 1.57 million.
Loading a 32 KB page from the cartridge takes next to no time in the emulator, so MS (6) milliseconds are added for each,
and what comes in the background is waited for if it is needed before it can have arrived."""
import argparse, os
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FRAME = 93.75e6 / 59.727
def frames(name, ms=6.0):
    r = np.fromfile(f'{ROOT}/build/cmp/{name}.run/marks.bin', dtype='<u8').reshape(-1, 6)
    kb = ms * 93750 / 32                                        # cycles for a KB from the cartridge
    page, wait, late, until, base = [0.0] * len(r), [0.0] * len(r), 0.0, 0.0, 0.0
    for i, (kind, now) in enumerate(zip(r[:, 0].tolist(), r[:, 1].tolist())):
        now += late                                             # the time with everything the emulator did not wait for
        if kind >= 100000:
            n = kind - 100000
            if n < 1000:                                        # n KB: waits for what is on its way, then for these
                late += max(0.0, until - now) + n * kb
                base += n / 32
            elif n < 2000:                                      # these come in the background
                until = max(until, now) + (n - 1000) * kb
            elif n == 2000:                                     # and now somebody needs them
                late += max(0.0, until - now)
            else:                                               # between two frames
                until = 0.0
        page[i], wait[i] = base, late
    r = np.column_stack([r.astype(np.float64), page, wait])
    r = r[r[:, 0] < 1000]
    a = np.nonzero(r[:, 0] == 1)[0]
    a = a[a + 2 < len(r)]
    ok = (r[a + 1, 0] == 2) & (r[a + 2, 0] == 3)
    a = a[ok]
    d = (r[a + 2, 1:] - r[a, 1:]).astype(float)
    return (d[:, 0] + d[:, 6]) / FRAME * 100, d
if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('name'); p.add_argument('--every', type=int, default=30); p.add_argument('--from', dest='a', type=int, default=0)
    p.add_argument('--to', dest='b', type=int, default=10 ** 9); p.add_argument('--top', type=int, default=0)
    p.add_argument('--page', type=float, default=6.0)
    a = p.parse_args()
    load, d = frames(a.name, a.page)
    b = min(a.b, len(load))
    part = load[a.a:b]
    print(f'{a.name}: frames {a.a} to {b}: mean {part.mean():.0f}%, median {np.median(part):.0f}%, 95th {np.percentile(part, 95):.0f}%, worst {part.max():.0f}% (frame {a.a + part.argmax()}), '
          f'over 100%: {(part > 100).sum()} frames, {d[a.a:b, 5].sum():.0f} pages loaded')
    if a.top:
        for i in np.argsort(-part)[:a.top]:
            print(f'  frame {a.a + i}: {part[i]:.0f}%   instructions {d[a.a + i, 1] / 1e3:.0f}k, data misses {d[a.a + i, 2] / 1e3:.1f}k, code misses {d[a.a + i, 4] / 1e3:.1f}k, {d[a.a + i, 5]:.0f} pages')
    elif a.every:
        for i in range(a.a, b, a.every):
            w = load[i:min(i + a.every, b)]
            print(f'  {i:5d}  mean {w.mean():4.0f}%  worst {w.max():4.0f}%  {d[i:min(i + a.every, b), 5].sum():3.0f} pages  ' + '#' * int(w.mean() / 2) + '.' * int(max(0, (w.max() - w.mean()) / 2)))
