#!/usr/bin/env python3
"""Keep clang's output safe on the N64's VR4300, and fill its delay slots (slots.py).

On MIPS III and older, the two instructions after mfhi/mflo must not write HI/LO
(mult, multu, div, divu, dmult..., mthi, mtlo). clang does not know that rule and
emulators do not show the fault, so it is fixed in the assembly and checked again
in the finished program. clang's own delay slot filler is off because it knows even
less.

  hilo.py fix  in.s out.s
  hilo.py check program.elf
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import slots

READS = re.compile(r'^\s*(mfhi|mflo)\b')
WRITES = re.compile(r'^(d?multu?|d?divu?|mthi|mtlo)$')
JUMPS = re.compile(r'^(j|jr|jal|jalr|b(?!reak)[a-z0-9]*)$')
SKIPS = re.compile(r'^b[a-z0-9]*l$')                    # "likely" branches: their slot may not run
INSN = re.compile(r'^\s+([a-z][a-z0-9.]*)\b')


def fix(src, dst):
    lines, counts = slots.fill(open(src).read().split('\n'))
    out, added = [], 0
    for i, line in enumerate(lines):
        out.append(line)
        if not READS.match(line):
            continue
        # The next two lines are the next two instructions to run, jump or not: a jump's slot is the second of them.
        seen, need = 0, 0
        for nxt in lines[i + 1:]:
            m = INSN.match(nxt)
            if not m:
                continue
            op = m.group(1)
            if WRITES.match(op):
                need = 2 - seen
            elif SKIPS.match(op) and seen == 0:
                need = 1
            seen += 1
            if need or seen == 2:
                break
        out += ['\tnop'] * need
        added += need
    open(dst, 'w').write('\n'.join(out) + '\n')
    print('%s: slots filled %d from in front, %d from the target, %d empty; %d nops for hi/lo' % ((dst,) + counts + (added,)))


def check(elf):
    text = subprocess.run(['llvm-objdump', '-d', '-z', '--no-show-raw-insn', elf], check=True, capture_output=True, text=True).stdout
    ops = []
    for line in text.split('\n'):
        m = re.match(r'^\s*([0-9a-f]+):\s+([a-z][a-z0-9.]*)', line)
        if m:
            ops.append((int(m.group(1), 16), m.group(2)))
    bad = []
    reads = 0
    for i, (addr, op) in enumerate(ops):
        if op not in ('mfhi', 'mflo'):
            continue
        reads += 1
        if i and JUMPS.match(ops[i - 1][1]):
            bad.append((addr, 'in a delay slot'))
        for a2, o2 in ops[i + 1:i + 3]:
            if WRITES.match(o2):
                bad.append((addr, f'{o2} at {a2:08x}'))
        if SKIPS.match(ops[i + 1][1]):
            bad.append((addr, 'likely branch'))
    print(f'hi/lo check: {len(ops)} instructions, {reads} mfhi/mflo, {len(bad)} problems')
    for addr, why in bad:
        print(f'  {addr:08x}: {why}')
    # also refuse anything the VR4300 does not have
    newer = re.compile(r'^(movz|movn|movf|movt|madd|maddu|msub|msubu|mul|clz|clo|ext|ins|seb|seh|rotr|rotrv|wsbh|synci|pref)$')
    alien = [(a, o) for a, o in ops if newer.match(o)]
    print(f'instructions newer than MIPS III: {len(alien)}')
    for a, o in alien[:10]:
        print(f'  {a:08x}: {o}')
    return not bad and not alien


if __name__ == '__main__':
    if sys.argv[1] == 'fix':
        fix(sys.argv[2], sys.argv[3])
    else:
        sys.exit(0 if check(sys.argv[2]) else 1)
