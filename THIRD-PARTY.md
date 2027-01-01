# Work by others

gPSP64 as a whole is under the [GNU General Public License](COPYING), version 2 or later, because gpSP is. The parts by others are listed here.

| What | Where | By | Licence |
|---|---|---|---|
| [gpSP](https://github.com/libretro/gpsp), commit `6d362f6` of 14 December 2026 | `core/`, with many changes | Exophase (2006), notaz, David Guillen Fandos and the libretro contributors | GPL 2 or later |
| Free GBA BIOS, from [ReGBA](https://github.com/Nebuleon/ReGBA/tree/master/bios) by way of gpSP | `core/open_gba_bios.bin`; its source is in `core/bios-source`, with a change of our own in `copy.s` | Normmatt, the VBA and VBA-M teams | GPL 2 or later |
| [libdragon](https://github.com/DragonMinded/libdragon) | `boot/ipl3_prod.z64` (the boot code) and `n64/font8x8.h` | DragonMinded and contributors | [Unlicense](boot/LICENSE-libdragon.md) (public domain) |
| [libcart](https://github.com/devwizard64/libcart), as it is in libdragon | `menu/libcart`, with a small addition | devwizard64 | [Unlicense](menu/libcart/LICENSE.md) (public domain) |
| [FatFs](http://elm-chan.org/fsw/ff/) | `menu/fatfs` | ChaN | its own, BSD-like: see the top of `ff.c` |
| [Inter](https://rsms.me/inter/) | `menu/font.c`, made from it by `tools/font.py` | The Inter Project Authors | [SIL Open Font License 1.1](menu/font-LICENSE.txt) |

Everything else is Copyright (C) 2026-2027 BlindAmbition, GPL 2 or later.

What was changed in gpSP, in December 2026 and January 2027: [docs/how-it-works.md](docs/how-it-works.md) has it, and each changed file says so at its top. New files in `core/` are `dry_run.c`, `events.c`, `platform.h`, `rom_units.c`, `stubs.c`,
`hot.prof` and, in `core/mips`, `arm_n64.c`, `thumb_n64.c`, `fastmem.c` and `mips_fast.h`.

Only for the tests, and not part of this repository: [parallel-n64](https://github.com/libretro/parallel-n64) (GPL 2), which `rig/setup.sh` fetches and changes with `rig/emulator.patch`, and [mGBA](https://github.com/mgba-emu/mgba) (MPL 2.0).
