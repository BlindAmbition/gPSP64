#!/bin/sh
# make.sh NAME: tests/gba/NAME.c -> build/NAME.gba
cd "$(dirname "$0")/../.." || exit 1
F="--target=armv4t-none-eabi -mcpu=arm7tdmi"
clang $F -c tests/gba/start.s -o build/gba_start.o &&
clang $F -mthumb -O2 -ffreestanding -fno-builtin -nostdlib -mno-unaligned-access -c tests/gba/$1.c -o build/gba_$1.o &&
ld.lld -T tests/gba/link.ld build/gba_start.o build/gba_$1.o $(clang $F -print-libgcc-file-name 2>/dev/null | xargs ls 2>/dev/null) -o build/$1.elf &&
llvm-objcopy -O binary build/$1.elf build/$1.gba && ls -la build/$1.gba
