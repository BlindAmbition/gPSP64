#!/bin/bash
# mk.sh OUT.gba     builds the test program with stock clang and lld
set -e
cd "$(dirname "$0")"; T="--target=armv4t-none-eabi -mcpu=arm7tdmi"; D=$(mktemp -d)
clang $T -mthumb -Os -ffreestanding -fno-builtin -fomit-frame-pointer -mno-unaligned-access -Wno-parentheses -c main.c -o "$D/main.o"
clang $T -c start.s -o "$D/start.o"
ld.lld -T link.ld -o "$D/t.elf" "$D/start.o" "$D/main.o"
llvm-objcopy -O binary -j .text "$D/t.elf" "$D/t.bin"
python3 - "$D/t.bin" "$1" <<'PY'
import sys
rom = bytearray(open(sys.argv[1], 'rb').read())
rom += bytes(-len(rom) % 0x10000)
rom[0xBD] = -(0x19 + sum(rom[0xA0:0xBD])) & 0xFF
open(sys.argv[2], 'wb').write(rom)
PY
rm -r "$D"
