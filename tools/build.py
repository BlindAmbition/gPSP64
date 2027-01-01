#!/usr/bin/env python3
"""build.py menu MENU.elf PLAYER.elf PANEL.elf ipl3.z64 gPSP64.z64   the whole thing: list of games, settings, player
   build.py player PLAYER.elf ipl3.z64 player.z64          the player alone (no game inside), for tests
   build.py game   player.z64 GAME.gba OUT.z64 [options]   put a GBA game in it"""
import argparse
import array
import operator
import struct
import sys
from words import words

LOAD = 0x80000400
INFO_AT, GAME_AT = 0x0FFF00, 0x100000
SAVES = {'none': 0, 'sram': 1, 'eeprom': 2, 'flash64': 3, 'flash128': 4}


def symbol(elf, name):
    """the address of a global symbol"""
    shoff, = struct.unpack('>I', elf[0x20:0x24])
    size, n, _ = struct.unpack('>3H', elf[0x2E:0x34])
    sections = [struct.unpack('>10I', elf[shoff + i * size:shoff + i * size + 40]) for i in range(n)]
    for s in sections:
        if s[1] == 2:
            names = sections[s[6]][4]
            for at in range(s[4], s[4] + s[5], 16):
                where, value = struct.unpack('>II', elf[at:at + 8])
                if elf[names + where:elf.index(b'\0', names + where)] == name.encode():
                    return value
    raise SystemExit(f'no {name} in this program')


def program(elf, at=LOAD, highest=0x80600000):
    """what is in the ELF file, as it lies in memory from `at` on"""
    assert elf[:6] == b'\x7fELF\x01\x02', 'need a 32-bit big-endian ELF'
    entry, phoff = struct.unpack('>II', elf[0x18:0x20])
    phnum = struct.unpack('>H', elf[0x2C:0x2E])[0]
    image, memend = bytearray(), 0
    for i in range(phnum):
        typ, off, va, _, fsz, msz, _, _ = struct.unpack('>8I', elf[phoff + i * 32:phoff + i * 32 + 32])
        if typ != 1 or not msz or va < at:
            continue
        memend = max(memend, va + msz)
        if fsz:
            image += bytes(max(0, va - at + fsz - len(image)))
            image[va - at:va - at + fsz] = elf[off:off + fsz]
    assert at <= entry < at + len(image)
    assert memend <= highest, f'program too big: ends at {memend:08x}'
    image += bytes(-len(image) % 16)
    return image, entry, memend


def bootable(ipl3, image, entry):
    # one PT_LOAD segment, nothing else: exactly what the boot code reads
    # (the zeroed memory after it is left to the start-up code, so the segment ends with the file data)
    head = 0x100
    out = bytearray(head) + image
    out[0:0x34] = (b'\x7fELF\x01\x02\x01' + bytes(9)
                   + struct.pack('>HHIIIIIHHHHHH', 2, 8, 1, entry, 0x34, 0, 0x10001001, 0x34, 0x20, 1, 0, 0, 0))
    out[0x34:0x54] = struct.pack('>8I', 1, head, LOAD, LOAD, len(image), len(image), 7, 16)

    rom = bytearray(ipl3)
    rom += bytes(-len(rom) % 256)
    rom += out
    assert len(rom) <= INFO_AT, f'program runs into the game area: {len(rom) >> 10} of {INFO_AT >> 10} KB'
    return rom + bytes(GAME_AT - len(rom))


def make_player(elf, ipl3):
    image, entry, memend = program(elf)
    rom = bootable(ipl3, image, entry)
    header(rom, 'GBA PLAYER')
    print(f'player: program {len(image) >> 10} KB, entry {entry:08x}, memory used up to {memend:08x}')
    return bytes(rom)


def make_menu(menu, elf, panel, ipl3, version):
    """The list of games first, the player at 1 MB. Where a game goes, at 2 MB, the file ends. See menu/menu.c."""
    image, entry, _ = program(menu)
    rom = bootable(ipl3, image, entry)
    player, player_entry, _ = program(elf)
    at = (len(ipl3) + 255 & ~255) + 0x100   # see bootable()
    assert rom[at:at + len(image)] == image
    settings, _, _ = program(panel, at=symbol(elf, 'gfx_list'), highest=0x80800000)
    settings_at = (at + len(image) + 511) & ~511                        # behind the menu
    assert settings_at + len(settings) <= INFO_AT
    rom[settings_at:settings_at + len(settings)] = settings
    rom[INFO_AT:INFO_AT + 60] = struct.pack('>9I24s', 0x4742414C, 0, GAME_AT, len(player), player_entry, at, len(image), settings_at, len(settings), version.encode()[:23])
    header(rom, 'gPSP64')
    rom += player
    print(f'menu: {len(image) >> 10} KB, settings {len(settings) >> 10} KB, player {len(player) >> 10} KB')
    return bytes(rom + bytes(0x200000 - len(rom)))


def header(rom, title):
    rom[0x20:0x34] = title.encode('ascii', 'replace')[:20].ljust(20)
    rom[0x34:0x38] = bytes(4)               # plain N64 controllers
    rom[0x3B] = ord('N')
    rom[0x3C:0x3E] = b'ED'                  # "advanced homebrew header": the cart reads the next two bytes
    rom[0x3E] = 0                           # no region, so the console's own TV type is kept
    rom[0x3F] = 5 << 4 | 1 << 1 | 1         # FlashRAM save (128 KB), region free, clock wanted


def sums(data):
    """one for every MB of the words in the file: a += word, b += a; then both together. See game_check() in n64/player.c"""
    out = []
    for at in range(0, len(data), 1 << 20):
        w = array.array('I', data[at:at + (1 << 20)])
        if sys.byteorder == 'little':
            w.byteswap()
        a = b = 0
        for part in range(0, len(w), 4096):         # (n - i) * word, summed up, is what adding a again and again gives
            p = w[part:part + 4096]
            b += a * len(p) + sum(map(operator.mul, range(len(p), 0, -1), p))
            a += sum(p)
        a, b = a & 0xFFFFFFFF, b & 0xFFFFFFFF
        out.append(b ^ (a << 16 & 0xFFFF0000 | a >> 16))
    return out


def look_at(game):
    """Save type and clock, from the library names Nintendo's tools leave in every ROM."""
    code = game[0xAC:0xB0].decode('ascii', 'replace')
    save = 'none'
    for tag, kind in ((b'EEPROM_V', 'eeprom'), (b'SRAM_V', 'sram'), (b'SRAM_F_V', 'sram'), (b'FLASH_V', 'flash64'),
                      (b'FLASH512_V', 'flash64'), (b'FLASH1M_V', 'flash128')):
        if tag in game:
            save = kind
    rtc = b'SIIRTC_V' in game
    if code[:3] in ('BPR', 'BPG', 'BPE', 'AXV', 'AXP') and (len(game) > 0x1000000 or save == 'none'):
        save, rtc = 'flash128', True        # expanded Pokemon hacks bring their own clock and save code
    return code, save, rtc


def add_game(player, game, save=None, rtc=None, flags=0, script=(), profile=(0xFFFFFFFF, 0xFFFFFFFF), clock=(0, 0)):
    code, found_save, found_rtc = look_at(game)
    save = save or found_save
    rtc = found_rtc if rtc is None else rtc
    end = len(game)
    while end > 0x8000 and game[end - 0x8000:end] == b'\xff' * 0x8000:
        end -= 0x8000                       # empty space at the end needs no room in the file, the player fills it in
    data = game[:end] + b'\xff' * (-end % 0x8000)
    title = game[0xA0:0xAC].split(b'\0')[0].decode('ascii', 'replace').strip()
    rom = bytearray(player[:GAME_AT])
    header(rom, title or 'GBA GAME')
    ident = code.encode('ascii', 'replace')[:4].ljust(8, b'\0')
    rom[INFO_AT:INFO_AT + 48] = (struct.pack('>6I', 0x47424136, GAME_AT, len(game), len(data), SAVES[save], flags | bool(rtc))
                                 + ident + title.encode('ascii', 'replace')[:15].ljust(16, b'\0'))
    struct.pack_into('>II', rom, INFO_AT + 48, *profile)
    assert len(script) < 1024, 'test script too long'
    if not flags & 8192:                    # 8192, for tests: the game stays as it is, like one that comes from an SD card
        data = words(data)
    struct.pack_into('>32I', rom, INFO_AT + 64, *(sums(data) + [0] * 32)[:32])
    rom += data
    if script or clock[1]:                  # for test runs, behind the game: which buttons are down in which frames, and the time at power-on
        for first, last, buttons, *every in [*script, (clock[0], 0, clock[1])]:
            rom += struct.pack('>HHHH', first, last, buttons, *(every or [0]))
        rom += bytes(0x2000 - (len(script) + 1) * 8)
    print(f'{title} ({code}): {len(game) >> 10} KB, {len(data) >> 10} KB of it used, save {save}, clock {"on" if rtc else "off"}')
    return bytes(rom)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='what', required=True)
    a = sub.add_parser('player')
    a.add_argument('elf'); a.add_argument('ipl3'); a.add_argument('out')
    a = sub.add_parser('menu')
    a.add_argument('menu'); a.add_argument('elf'); a.add_argument('panel'); a.add_argument('ipl3'); a.add_argument('out')
    a.add_argument('--version', default='test')
    a = sub.add_parser('game')
    a.add_argument('player'); a.add_argument('gba'); a.add_argument('out')
    a.add_argument('--save', choices=SAVES)
    a.add_argument('--rtc', type=int, choices=(0, 1))
    a.add_argument('--flags', type=lambda v: int(v, 0), default=0, help='added up: 16 = the CPU draws everything, 64 = no RSP, 256 = speed display on from the start, 4096 = check the game first; more in core/platform.h')
    a = p.parse_args()
    read = lambda f: open(f, 'rb').read()
    if a.what == 'player':
        out = make_player(read(a.elf), read(a.ipl3))
    elif a.what == 'menu':
        out = make_menu(read(a.menu), read(a.elf), read(a.panel), read(a.ipl3), a.version)
    else:
        out = add_game(read(a.player), read(a.gba), a.save, None if a.rtc is None else bool(a.rtc), a.flags)
    open(a.out, 'wb').write(out)
