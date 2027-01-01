#!/bin/sh
# The PC reference: the same core with natural byte order and the plain interpreter.
#   build/host/host        gpSP's own timing, stopping at every line
#   build/host/host_lazy   the N64 port's event scheduling (core/events.c)
#   build/host/host_count  prints how many GBA instructions a frame takes
#   build/host/host_sound  host_lazy with the N64's way of mixing: should give the same sound
cd "$(dirname "$0")/.." || exit 1
one() {     # name, extra flags
    D=build/host/$1.d; mkdir -p $D; CF="-O2 -g -fno-strict-aliasing -DUSE_RGBA5551_FORMAT -w $2"
    for f in main events gba_memory sound stubs; do gcc $CF -c core/$f.c -o $D/$f.o || exit 1; done
    for f in cpu video; do g++ $CF -fno-exceptions -fno-rtti -c core/$f.cc -o $D/$f.o || exit 1; done
    gcc $CF -DBIOS="\"$PWD/core/open_gba_bios.bin\"" -c tests/host.c -o $D/host.o && g++ $D/*.o -o build/host/$1
}
one host "" && one host_lazy "-DLAZY_EVENTS=1" && one host_count "-DLAZY_EVENTS=1 -DCOUNT_INSTRUCTIONS" && one host_sound "-DLAZY_EVENTS=1 -DFAST_SOUND=1"
