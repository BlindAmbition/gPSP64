#!/usr/bin/env python3
"""compare.py GAME.gba FRAMES [--save X] [--rtc N] [--script FILE] [--dynarec] [--shot OUT.png]
Runs the same core on this PC and on the emulated N64, and compares picture, sound and memory frame by frame."""
import argparse
import datetime
import os
import re
import struct
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import build  # noqa: E402
import where  # noqa: E402

p = argparse.ArgumentParser()
p.add_argument('gba')
p.add_argument('frames', type=int)
p.add_argument('--save', choices=build.SAVES)
p.add_argument('--rtc', type=int)
p.add_argument('--script', help='lines "from to buttons [every]": GBA buttons (hex mask) held, or tapped once in EVERY frames')
p.add_argument('--sav', help='a .sav file: what the save chip holds at the start')
p.add_argument('--clock', help='"YYYY-MM-DD HH:MM": the time at power-on, otherwise 1 Jan 2026, noon')
p.add_argument('--shots', help='pictures to keep, as FROM-TO/EVERY,...: NAME.run/shot_00123.png')
p.add_argument('--dynarec', action='store_true')
p.add_argument('--soft', action='store_true', help="gpSP's own renderer")
p.add_argument('--no-rsp', action='store_true', help='the CPU does the work of the RSP')
p.add_argument('--raw', action='store_true', help='the game as a plain .gba file')
p.add_argument('--empty', action='store_true', help='throw away all translated code every few frames')
p.add_argument('--skip', action='store_true', help='draw only every second frame')
p.add_argument('--late', action='store_true', help='the RSP and the RDP finish as late as they can')
p.add_argument('--stop', action='store_true', help='stop after FRAMES, so that the memory left behind can be compared')
p.add_argument('--memory', action='store_true', help='with --dynarec: also a number for all of the memory in every frame (slower), to compare two runs')
p.add_argument('--check', action='store_true', help='draw every frame both ways and compare')
p.add_argument('--only', default='psm', help='p picture, s sound, m memory')
p.add_argument('--host', default=where.HOST)
p.add_argument('--emulator', default=where.EMULATOR)
p.add_argument('--core', default='pure_interpreter')
p.add_argument('--extra', type=int, default=30, help='N64 frames beyond the GBA frames')
p.add_argument('--scale', type=float, help='N64 frames per GBA frame')
p.add_argument('--name')
p.add_argument('--ref', default='host_lazy', help='PC program to compare with: host (gpSP\'s own timing) or host_lazy')
p.add_argument('--build', default=f'{ROOT}/build', help='where player.z64 and player.elf are')
p.add_argument('--state', action='store_true', help='with --profile A-B: a save state at frame A, back to it at B. From then on everything should be as from A on')
p.add_argument('--profile', help='FROM-TO: frames to profile (tests/profile.py shows the result)')
a = p.parse_args()
a.scale = a.scale or (6.0 if a.dynarec else 14.0)

name = a.name or os.path.basename(a.gba).rsplit('.', 1)[0]
work = os.path.join(ROOT, 'build', 'cmp')
os.makedirs(work, exist_ok=True)
game = open(a.gba, 'rb').read()
code, save, rtc = build.look_at(game)
save = a.save or save
rtc = rtc if a.rtc is None else bool(a.rtc)
script = [(int(x[0]), int(x[1]), int(x[2], 16), *map(int, x[3:4])) for x in (line.split('#')[0].split() for line in open(a.script)) if x] if a.script else []

log = f'{work}/{name}.log'
clock = (26 * 365 + 7, 720)
if a.clock:
    t = datetime.datetime.fromisoformat(a.clock) - datetime.datetime(2000, 1, 1)
    clock = (t.days, t.seconds // 60)
nm = subprocess.run(['llvm-nm', f'{a.build}/player.elf'], capture_output=True, text=True).stdout
end = int(re.search(r'^([0-9a-f]+) \w _end$', nm, re.M)[1], 16)
pages = (0x80800000 - ((end + 0x7FFF) & ~0x7FFF)) >> 15          # gpSP's timing depends on what has to be loaded
cmd = [f'{ROOT}/build/host/{a.ref}', a.gba, str(a.frames), log, f'save={build.SAVES[save]}', f'rtc={int(rtc)}', f'pages={pages}', 'clock=%d,%d' % clock]
if a.script:
    cmd.append(f'script={a.script}')
if a.sav:
    cmd.append(f'sav={a.sav}')
subprocess.run(cmd, check=True)
ref = np.fromfile(log, dtype='<u4').reshape(-1, 5)

player = open(f'{a.build}/player.z64', 'rb').read()
rom = f'{work}/{name}.z64'
sys.stdout.flush()
open(rom, 'wb').write(build.add_game(player, game, save, rtc, 4 | (0 if a.dynarec and a.memory else 8 if a.dynarec else 2) | 16 * a.soft | 32 * a.check | 64 * a.no_rsp | 128 * a.stop | 512 * a.skip | 1024 * a.empty | 8192 * a.raw | 16384 * a.state, script,
                                    tuple(map(int, a.profile.split('-'))) if a.profile else (0xFFFFFFFF, a.frames if a.stop else 0xFFFFFFFF), clock))
total = int(a.frames * a.scale) + a.extra
run_dir = f'{work}/{name}.run'
os.makedirs(run_dir + '/lrhost-system', exist_ok=True)
env = dict(os.environ, LRHOST_VERBOSE='1', LRHOST_RAMDUMP=run_dir + '/ram.bin')
env['CM_STOP'] = str(a.frames + 1)
if os.path.exists(run_dir + '/stop'):
    os.remove(run_dir + '/stop')
if a.late:
    env['LATE_RCP'] = '4'
    env.setdefault('RSP_LATE', '100')           # else the RSP waits for ever for an RDP that waits for the CPU
if a.sav:                                       # the emulator keeps all save chips in one file, words the other way round
    sav = np.frombuffer(open(a.sav, 'rb').read()[:0x20000].ljust(0x20000, b'\xff'), '>u4').astype('<u4').tobytes()
    env['LRHOST_SRAM'] = run_dir + '/save.bin'
    open(env['LRHOST_SRAM'], 'wb').write(bytes(0x28800) + sav)
if a.shots:
    env['CM_SHOTS'] = a.shots
    if os.path.exists(run_dir + '/shots.bin'):
        os.remove(run_dir + '/shots.bin')
subprocess.run([a.host, a.emulator, rom, str(total), 'parallel-n64-gfxplugin=angrylion', 'parallel-n64-rspplugin=cxd4', 'parallel-n64-angrylion-sync=High', 'parallel-n64-angrylion-multithread=off',
                f'parallel-n64-cpucore={a.core}'], cwd=run_dir, check=True, stdout=open(run_dir + '/log', 'w'), stderr=subprocess.STDOUT,
               env=env)
if a.shots and os.path.exists(run_dir + '/shots.bin'):
    from PIL import Image
    for r in np.fromfile(run_dir + '/shots.bin', dtype=[('n', '<u4'), ('p', '<u4', (160, 120))]):
        v = np.dstack([r['p'] >> 16, r['p'] & 0xFFFF]).reshape(160, 240)
        c = [(v >> k & 31) for k in (11, 6, 1)]
        Image.fromarray(np.dstack([(x << 3 | x >> 2).astype(np.uint8) for x in c])).save(f"{run_dir}/shot_{r['n']:05d}.png")

at = int(re.search(r'^([0-9a-f]+) \w test_log$', nm, re.M)[1], 16) & 0x7FFFFF
ram = np.fromfile(run_dir + '/ram.bin', dtype='<u4')
magic, count = ram[at // 4], int(ram[at // 4 + 1])
if magic != 0x54455354:
    sys.exit(f'{name}: the player never got going (magic {magic:08x})')
got = ram[at // 4 + 2:at // 4 + 2 + count * 5].reshape(-1, 5)
n = min(len(got), len(ref))
got.tofile(f'{work}/{name}.got')
bad = []
for col, what in enumerate(('picture', 'sound', 'memory')):
    if what[0] not in a.only:
        continue
    diff = np.nonzero(got[:n, col] != ref[:n, col])[0]
    if len(diff):
        bad.append(f'{what} differs in {len(diff)} frames, first {diff[0]}')
if a.check:
    ch = got[:n, 3]
    soft = (got[:n, 4] & 255).sum() / max(n, 1) / 160 * 100
    why = np.bitwise_or.reduce(got[:n, 4] >> 8) if n else 0
    why = ', '.join(w for i, w in enumerate(('bitmap', 'rotated layer', 'mosaic', 'special sprite', 'mixed blend', 'double blend')) if why >> i & 1)
    bad = np.nonzero(ch)[0]
    big = np.nonzero((ch & 255) > 1)[0]
    print(f'{name}: {n} frames, {soft:.0f}% of the lines in software{" (" + why + ")" if why else ""}; {len(bad)} frames differ from the reference renderer'
          + (f' (at most {(ch >> 8).max()} pixels), {len(big)} by more than one step, first {big[0] if len(big) else "-"},'
             f' worst step {(ch & 255).max()}' if len(bad) else ''))
    sys.exit(len(big) > 0 or n < min(a.frames, 30))
near = 0
for i in range(n):
    near += got[i, 0] in ref[max(0, i - 15):i + 16, 0]
if a.dynarec:
    bad = [f'{near * 100 // max(n, 1)}% of the pictures also in the PC run']
    print(f'{name}: {n} frames (PC {len(ref)}, N64 {count}), {len(set(got[:n, 0]))} different pictures: {bad[0]}')
    sys.exit(near < n * 0.9 or n < min(a.frames, 30))
print(f'{name}: {n} frames (PC {len(ref)}, N64 {count}), {len(set(ref[:n, 0]))} different pictures: ' + ('; '.join(bad) or 'all the same'))
sys.exit(bool(bad) or n < min(a.frames, 30))
