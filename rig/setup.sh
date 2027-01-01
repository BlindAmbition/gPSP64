#!/bin/bash
# Builds what the tests need. Two or three minutes, no window, no graphics card.
#   rig/parallel-n64/   an N64 emulator core with these additions (emulator.patch):
#                         - the VR4300's caches with their contents, so that a missing flush shows, and a rough cost for
#                           every instruction, miss and write-back (prof.bin, marks.bin)
#                         - LATE_RCP=n: the RSP and the RDP finish only when the CPU has asked n times
#                         - LRHOST_SRAM=file: the save chip's contents, kept from run to run
#                         - CM_COST=code,data,write,uncached: other costs than 48,44,20,32 cycles
#                         - CM_CLOCK=1: the CPU's counter follows these costs, and the cartridge takes its time. So a
#                           normal build runs as fast as it would (if the costs are right), and film.py --audio records
#                           what the sound would be like
#                         - CM_RUNS=file: what ran after what, for tests/order.py
#                         - CM_SHOTS, CM_STOP: used by compare.py
#                         - "ODD: ..." once for every kind of address or length that a console may not accept as it is:
#                           pictures not on a multiple of 64, palettes not on a multiple of 16, cartridge and sound
#                           transfers not on 8, RSP transfers over the end of its memory (the boot code does that once),
#                           cached accesses of the CPU to anything but the 8 MB of memory (a console would hang)
#                         - RCP_US=a,b: the RSP is finished a microseconds after it was started, the RDP b after that, and
#                           their work is done as late as possible (with CM_CLOCK=1). RCP_US=auto: as long as a Nintendo 64's chips would take
#                           for these commands, by the rules of tests/rdptime.py and the clocks of RSP_LATE=100. RDP_STOP=n, RSP_STOP=n: after n
#                           lists or starts they do nothing any more
#                         - RSP_LATE=n: transfers of the RSP take as long as on a console (100) or longer, and happen when the
#                           program looks; what the RDP gets is drawn only when somebody waits for it. RSP_STAT=1: clocks,
#                           instructions and transfers of every run
#                         - CM_DPLOG=1, CM_DPDUMP=file, CM_JOBS=1, CM_PILOG=1: what the RDP gets, the RSP's jobs, reads from
#                           the cartridge. CM_PROF=1: how often each instruction ran, also for normal builds (prof.bin);
#                           CM_PROF_AT=a-b: only from second a to second b of the program's time
#                         - CM_RULES=1: "RULE: ..." once for every instruction that breaks a rule of the VR4300: jumps in delay slots,
#                           mult too soon after mflo, too little time around mtc0, tlbwr, tlbp and eret, operands with more than 32 bits
#                           (words_differ and n64/turn.S are meant that way), two entries of the TLB for one address
#                         - REAL_SLOTS=1: a jump in the delay slot of a branch that is taken does what the real CPU does
#                         - PI_LATE=n: data from the cartridge arrive when the transfer is over, which takes n % of the real time;
#                           until then there is garbage in their place
#                         The RDP must run without threads (parallel-n64-angrylion-multithread=off, as compare.py and film.py do),
#                         else it reads its textures too late
#   build/host/         the same GBA core as a PC program, to compare with (tests/hostbuild.sh)
#                         - SDCARD=image SDCART=x7|sc64: a flashcart with an SD card, see device/cart/sdcart.c
#                         - VI_LOG=file: four numbers for every field: the picture's address, the half line of the last change to another
#                           picture (-1: none), samples that the sound chip still has, the counter
#   rig/mgba-shots      only if MGBA is set to a checkout of mGBA with a finished build: pictures from it
#   rig/mgba-rec        the same, for sound, also of single channels (tests/channels.py)
set -e
cd "$(dirname "$0")"; RIG=$PWD
if [ ! -f parallel-n64/Makefile ]; then
  git clone "${PN64:-https://github.com/libretro/parallel-n64}" parallel-n64
  git -C parallel-n64 checkout -q a0b3e9a8fde2b2b4e5bd7b035441d42ed0d32cd1
  git -C parallel-n64 apply "$RIG/emulator.patch"
fi
( cd parallel-n64
  CPATH=$RIG make -j"$(nproc)" platform=unix WITH_DYNAREC= HAVE_OPENGL=0 HAVE_PARALLEL=0 HAVE_PARALLEL_RSP=0 HAVE_THR_AL=1
  make platform=unix lrhost )
"$RIG/../tests/hostbuild.sh"
if [ -n "$MGBA" ]; then             # built with: cmake .. -DBUILD_QT=OFF -DBUILD_SDL=OFF -DBUILD_SHARED=ON ... (see docs/building.md)
  D=$(grep -m1 -o "DEFINES = .*" "$MGBA/build/build.ninja" | sed 's/DEFINES = //; s/-Dmgba_EXPORTS//')
  gcc -O1 $D mgba-shots.c -I "$MGBA/include" -I "$MGBA/build/include" -L "$MGBA/build" -lmgba -Wl,-rpath,"$MGBA/build" -o mgba-shots
  gcc -O1 $D mgba-rec.c -I "$MGBA/include" -I "$MGBA/build/include" -L "$MGBA/build" -lmgba -Wl,-rpath,"$MGBA/build" -o mgba-rec
fi
