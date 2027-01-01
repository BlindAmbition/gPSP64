#!/usr/bin/env python3
"""hotlines.py OUT.prof ELF NAME...   how often each source line ran in compare.py --profile runs, for clang's -fprofile-sample-use

ELF has to be the program that ran, built with make ... LINES=1. The result only holds function names, line numbers and
counts. The Makefile uses core/hot.prof."""
import json
import os
import subprocess
import sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out, elf, names = sys.argv[1], sys.argv[2], sys.argv[3:]
counts = None
for n in names:
    c = np.fromfile(f'{ROOT}/build/cmp/{n}.run/prof.bin', dtype='<u4').reshape(4, -1)[1].astype(np.uint64)
    counts = c if counts is None else counts + c
text = [l.split() for l in subprocess.run(['llvm-nm', '-n', elf], capture_output=True, text=True).stdout.splitlines()]
code = [(int(l[0], 16), l[2]) for l in text if len(l) == 3 and l[1] in 'tTW']
hot = [int(s) for s in np.nonzero(counts)[0] if 0x400 <= s * 4 <= (code[-1][0] & 0x7FFFFF)]
ask = '\n'.join('0x%x' % (0x80000000 + s * 4) for s in hot)
got = subprocess.run(['llvm-symbolizer', '--obj=' + elf, '--output-style=JSON', '--no-demangle'], input=ask, capture_output=True, text=True).stdout.splitlines()


def field(d):
    if d & 1:
        return 0
    d >>= 1
    return (d >> 1 & 0xFE0) | (d & 0x1F) if d & 0x20 else d & 0x1F


def rest(d):
    return d >> (14 if d & 0x40 else 7) if d & 1 == 0 else d >> 1


class Fn:
    def __init__(self):
        self.lines, self.calls, self.head = {}, {}, 0

    def total(self):
        return sum(self.lines.values()) + sum(f.total() for f in self.calls.values())


tops = {}
seen = 0
for s, line in zip(hot, got):
    frames = json.loads(line)['Symbol']
    if not frames or not frames[-1]['FunctionName'] or not frames[-1].get('StartLine'):
        continue
    seen += 1
    f = tops.setdefault(frames[-1]['FunctionName'], Fn())
    for up, down in zip(frames[::-1], frames[-2::-1]):
        f = f.calls.setdefault(((up['Line'] - up['StartLine']) & 0xFFFF, field(up['Discriminator']), down['FunctionName']), Fn())
    leaf = frames[0]
    if not leaf['Line']:
        continue
    d = leaf['Discriminator']
    key = ((leaf['Line'] - leaf['StartLine']) & 0xFFFF, field(d))
    n = int(counts[s]) * max(1, field(rest(d)))
    f.lines[key] = max(f.lines.get(key, 0), n)
at = {}
for a, n in code:
    at.setdefault(n, a)
text = []


def write(f, depth):
    items = [(k, None, n) for k, n in f.lines.items()] + [((o, d), name, g) for (o, d, name), g in f.calls.items()]
    for (o, d), name, x in sorted(items, key=lambda i: (i[0], i[1] or '')):
        where = ' ' * depth + (f'{o}.{d}' if d else f'{o}')
        if name is None:
            text.append(f'{where}: {x}')
        else:
            text.append(f'{where}: {name}:{x.total()}')
            write(x, depth + 1)


tops.pop('main', None)                          # differs in test builds, and never matters
for name, f in sorted(tops.items(), key=lambda x: -x[1].total()):
    head = int(counts[(at[name] & 0x7FFFFF) >> 2]) if name in at else 0
    text.append(f'{name}:{f.total()}:{head}')
    write(f, 1)
open(out, 'w').write('\n'.join(text) + '\n')
print(f'{seen} of {len(hot)} instructions that ran have a source line; {len(tops)} functions, {len(text)} lines')
