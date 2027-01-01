#!/usr/bin/env python3
"""Turn a little-endian GBA binary into native N64 words (each group of 4 bytes reversed)."""
import sys

def words(data):
    data += bytes(-len(data) % 4)
    out = bytearray(len(data))
    for i in range(4):
        out[i::4] = data[3 - i::4]
    return bytes(out)

if __name__ == '__main__':
    open(sys.argv[2], 'wb').write(words(open(sys.argv[1], 'rb').read()))
