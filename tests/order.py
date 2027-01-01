#!/usr/bin/env python3
"""order.py BUILD WEIGHT:FILE.runs ...   gives the program's busy functions places in memory where they do not push each other,
or the start of the translation caches, out of the CPU's 16 KB instruction cache. Writes n64/link.ld and core/mips/mips_stub.S.

BUILD is the folder with the program that the traces are from. A trace comes from running a few frames of a scene like this:
  CM_RUNS=/tmp/walk.runs python3 tests/compare.py GAME.gba 904 --dynarec ... --profile 900-904
WEIGHT says how much a scene matters. The search (order.cc) takes some minutes; ROUNDS=n (3) and SEED=n change how it goes.

order.py BUILD                          without traces: the same places as now, packed again because some functions have another size than before.
order.py BUILD,BUILD2 ...               with the larger one of two sizes: so that the program for players (made with only UNORDERED=1) fits as well"""
import os
import re
import subprocess
import sys
import tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
builds, traces = sys.argv[1].split(','), sys.argv[2:]
build = builds[0]
tmp = tempfile.mkdtemp()
PAGE, SLACK = 16384, 96

# the pieces of the program that can be moved, and the two translation caches
units = {}
for line in open(f'{build}/player.map'):
    m = re.match(r'^\s*([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(\d+)\s+(\S+):\((\.text\S*|\.boot)\)\s*$', line)
    if m and int(m[3], 16):
        units[m[5].split('/')[-1] + ':' + m[6]] = (int(m[1], 16), int(m[3], 16))
for other in builds[1:]:
    for line in open(f'{other}/player.map'):
        m = re.match(r'^\s*([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(\d+)\s+(\S+):\((\.text\S*|\.boot)\)\s*$', line)
        name = m and m[5].split('/')[-1] + ':' + m[6]
        if name in units and int(m[3], 16) > units[name][1]:
            units[name] = (units[name][0], int(m[3], 16))
symbols = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(['llvm-nm', f'{build}/player.elf'], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
rom, ram = symbols['rom_translation_cache'], symbols['ram_translation_cache']
units['jit:rom'], units['jit:ram'] = (rom, (ram - rom) & ~0x3FFF), (ram, 0x40000)
with open(f'{tmp}/units', 'w') as f:
    for n, (a, s) in units.items():
        f.write('%x %x 32 %s\n' % (a, s, n))

if traces:
    subprocess.run(['g++', '-O3', '-march=native', '-o', f'{tmp}/order', f'{ROOT}/tests/order.cc'], check=True)
    subprocess.run([f'{tmp}/order', f'{tmp}/units', f'{tmp}/places'] + traces, check=True, env=dict({'ROUNDS': '3'}, **os.environ))
else:
    now = open(f'{ROOT}/n64/link.ld').read()
    with open(f'{tmp}/places', 'w') as f:
        for place, file, part in re.findall(r'\+ 0x([0-9A-F]+); \*(\S+?)\((\S+)\)', now):
            n = f'{file}:{part}'
            if n in units:
                f.write(f'{int(place, 16) // 32} {units[n][1]} 1 {n}\n')
            else:
                print('no longer there:', n)
        jrom = int(re.search(r'\+ 0x([0-9A-F]+);\n        \*\(\.jit\)', now)[1], 16) // 32
        jram = jrom + int(re.search(r'  \.space (0x[0-9A-F]+)\s*# see link\.ld', open(f'{ROOT}/core/mips/mips_stub.S').read())[1], 16) // 32
        for n, place in (('jit:rom', jrom), ('jit:ram', jram)):
            f.write(f'{place % 512} {units[n][1]} 1 {n}\n')

# one after the other, always the one that leaves the smallest gap, and the gaps filled with functions that hardly ever run
places = [(n, int(c), int(s)) for c, s, _, n in (l.split() for l in open(f'{tmp}/places'))]
jit = {n: c for n, c, s in places if n.startswith('jit:')}
left = [p for p in places if not p[0].startswith('jit:') and p[0] != 'crt0.o:.boot']
busy = {p[0] for p in left}
rest = sorted(((s, n) for n, (a, s) in units.items() if n not in busy and ':.text.' in n), reverse=True)
section = lambda n: '*%s(%s)' % tuple(n.split(':'))
at, out, empty = 0x400 + units['crt0.o:.boot'][1], [], 0
while left:
    p = min(left, key=lambda p: (p[1] * 32 - at) % PAGE)
    left.remove(p)
    gap = (p[1] * 32 - at) % PAGE
    while True:
        fits = [r for r in rest if r[0] + 4 + SLACK <= gap]
        if not fits:
            break
        rest.remove(fits[0])
        out.append('        ' + section(fits[0][1]))
        size = fits[0][0] + -at % 4
        at += size
        gap -= size
    empty += gap
    at += gap + p[2]
    out.append('        . = ALIGN(. - 0x%X, 0x4000) + 0x%X; %s' % (p[1] * 32, p[1] * 32, section(p[0])))
print(f'{len(busy)} busy pieces, {sum(p[2] for p in places if p[0] in busy) >> 10} KB; {empty >> 10} KB stay empty')

script = open(f'{ROOT}/n64/link.ld').read()
a, b = script.index('        /* What runs in turns'), script.index('        *(.text .text.*)\n')
script = script[:a] + '''        /* What runs in turns with the game has its places so that it does not push itself, or the start of the translation
         * caches, out of the 16 KB of the instruction cache: tests/order.py. Other things fill the gaps. */
''' + '\n'.join(out) + '\n' + script[b:]
k = '0x%X' % (jit['jit:rom'] * 32)
script = re.sub(r'\. = ALIGN\(\. - 0x[0-9A-F]+, 0x4000\) \+ 0x[0-9A-F]+;\n        \*\(\.jit\)', f'. = ALIGN(. - {k}, 0x4000) + {k};\n        *(.jit)', script)
open(f'{ROOT}/n64/link.ld', 'w').write(script)
stub = open(f'{ROOT}/core/mips/mips_stub.S').read()
stub, n = re.subn(r'  \.space 0x[0-9A-F]+(\s*# see link\.ld)', '  .space 0x%X\\1' % ((jit['jit:ram'] - jit['jit:rom']) % 512 * 32), stub)
assert n == 1
open(f'{ROOT}/core/mips/mips_stub.S', 'w').write(stub)
