# Building from the source

Needed: `clang`, `lld` and the `llvm` tools, version 18, `python3` and `make`. No N64 toolchain, and no game. On Debian, Ubuntu or WSL:

```sh
sudo apt install clang lld llvm make python3
make                                   # build/gPSP64.z64
```

That is the file for the SD card. Other things to build:

```sh
make OUT=/tmp/x VERSION=1.1            # somewhere else; the version that the list of games shows
make DEBUG=1                           # with messages on the emulator's IS-Viewer port
make TEST=1 DEBUG=1                    # build/player.z64 for the tests: a log of every frame, no speed limit
python3 testrom/mkrom.py "gPSP64 self-test.gba" 6      # the GBA test program
```

The result is the same, byte for byte, with the same compiler. Another version than 18 may make functions that no longer fit where `n64/link.ld` puts them; then use `UNORDERED=1`.

`make clean` empties `build/`, where the tests keep things too.

## Two files that only make it faster

`core/hot.prof` tells clang which paths are taken most, and `n64/link.ld` gives the busy functions places where they do not push each other out of the processor's
instruction cache. After larger changes to the code they no longer fit ("program runs into the game area" is one way to notice). `UNORDERED=1` builds without the second,
`PLAIN=1` without the first. To make new ones:

```sh
python3 tests/order.py BUILD                                       # when only sizes have changed: the same places, packed again. BUILD: made with UNORDERED=1 TEST=1 DEBUG=1
make DEBUG=1 TEST=1 LINES=1 PLAIN=1 UNORDERED=1 OUT=/tmp/p         # then compare.py --build /tmp/p --profile for some scenes, and tests/hotlines.py
make DEBUG=1 TEST=1 UNORDERED=1 OUT=/tmp/u                         # then a few frames of each scene with CM_RUNS=file, and tests/order.py
```

## The player with one game inside

The tests put a player and one game into one file. `tools/build.py game` does that:

```sh
python3 tools/build.py game build/player.z64 GAME.gba OUT.z64
```

Options: `--save none|sram|eeprom|flash64|flash128`, `--rtc 0|1`, `--flags N`, added up from 16 all drawing by the CPU, 64 no RSP, 256 debug row on from the start, 2048 with the
details, 4096 check the game first. The rest are for tests, see `core/platform.h`. Such a file contains the game: it is for you alone.

## Tests

`rig/setup.sh` builds a changed [parallel-n64](https://github.com/libretro/parallel-n64), which models the caches and the costs of the Nintendo 64's processor and reports what a
real console would not accept. It takes some minutes, once. Then for example

    python3 tests/compare.py build/selftest.gba 420 --script tests/scene-battle.txt             interpreter against the PC, frame by frame
    python3 tests/compare.py GAME.gba 300 --dynarec --script tests/keys.txt --check             both renderers on every frame
    python3 tests/compare.py GAME.gba 300 --dynarec --memory --build DIR --name x               picture, sound and memory of two builds, frame by frame (.got)
    python3 tests/compare.py GAME.gba 620 --dynarec --memory --state --profile 500-560          a save state at frame 500, back to it at 560
    python3 tests/samerun.py GAME.gba 200 tests/keys.txt "" "--late"                            RSP and RDP as late as possible
    python3 tests/samerun.py GAME.gba 200 tests/keys.txt "" "--empty"                           code cache thrown away all the time
    python3 tests/compare.py ... --profile 360-420 --name x; python3 tests/profile.py x         estimated cycles by function
    python3 tests/compare.py ... --stop --name x; python3 tests/rdpcheck.py x                   missing RDP syncs, alignment
    python3 tests/load.py x --every 10                                                          load in percent of a stock N64, by frame
    python3 tests/scene.py out.png GAME.gba keys.txt 560,700 --sav GAME.sav                     mGBA, N64 and gpSP next to each other
    python3 tests/film.py GAME.z64 900 60 out.png --keys "300-310:3" --sram save.bin            screens of any .z64, normal builds too
    RSP_LATE=100 RSP_STAT=1 python3 tests/compare.py ...                                        the RSP's transfers take their time; its clocks
    RSP_LATE=100 RCP_US=3000,9000 CM_CLOCK=1 python3 tests/compare.py ...                       RSP and RDP finish after so many microseconds
    python3 tests/vsmgba.py selftest.gba tests/scene-effects.txt 340,540,800,1440 --build DIR            dots that differ from mGBA, every effect takes 64 frames from 312 on
    bash testrom/turned/mk.sh turned.gba; python3 tests/compare.py turned.gba 400 --dynarec --check       turned and scaled sprites, many beyond the edges
    CM_DPDUMP=/tmp/dp python3 tests/compare.py ...; python3 tests/dplist.py /tmp/dp                       what the RDP got
    python3 tests/rdptime.py /tmp/dp                                                            how long a Nintendo 64's and an overclocked Analogue 3D's RDP take
    python3 tests/dplist.py --narrow /tmp/dp                                                    strips that the Analogue 3D's RDP may stop at
    CM_CLOCK=1 python3 tests/film.py ... --audio sound.raw                                      the same in real time, as far as the cost model goes
    VI_LOG=f CM_CLOCK=1 PI_LATE=100 RSP_LATE=100 RCP_US=4300,2600 python3 tests/film.py ...     and f says when which picture was shown, and how much sound was left
    python3 tests/channels.py                                                                   the GBA's four old sound channels against mGBA, 39 settings (PC build)

The menu: `sh tests/card.sh` builds `build/card`, which makes card images and puts files on them. The emulator plays a flashcart with

    SDCARD=image SDCART=x7 SDCARD_LOG=1 ... HOST EMULATOR gPSP64.z64 ...    or SDCART=sc64; SDCARD_FRESH=1 card not set up yet; SDCARD_FAIL=n no more
                                                                            writes from the n-th on; SDCARD_FLAKY=n every n-th transfer goes wrong once

In `--keys` and `LRHOST_INPUT` the N64's C buttons are 8 (right), 9 (up), 14 (down) and 2 (left): "300-304:8" opens the settings.

`tests/compare.py --raw` runs a game as a plain file. With `--dynarec`, "pictures also in the PC run" is only a hint: the two do not count cycles alike, so moving things drift apart.
Other tools are described at the top of each file. `tests/sweep.py` and friends need a folder of GBA games and a list, `build/hb/list.txt`.

