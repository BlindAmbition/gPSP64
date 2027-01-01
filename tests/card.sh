#!/bin/sh
# builds build/card, see card.c
cd "$(dirname "$0")/.."; mkdir -p build/cardfs; cp menu/fatfs/*.[ch] build/cardfs/
sed -i 's/^#define FF_USE_MKFS.*/#define FF_USE_MKFS 1/' build/cardfs/ffconf.h
gcc -O2 -w -Ibuild/cardfs tests/card.c build/cardfs/ff.c build/cardfs/ffunicode.c -o build/card
