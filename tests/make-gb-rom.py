#!/usr/bin/env python3
"""Writes a tiny Game Boy test ROM (32 KiB, no mapper) for the host tests.

It draws scrolling stripes and plays a square-wave tone, so the emulator test
can check that a picture with more than one colour and some sound come out.
Pass --color for a Game Boy Color ROM that also sets a colour palette.

  make-gb-rom.py OUT.gb [--color] [--title NAME]
"""
import sys


def assemble(color):
    code = bytearray()
    labels, fixups = {}, []

    def emit(*b):
        code.extend(b)

    def label(name):
        labels[name] = 0x150 + len(code)

    def jr(op, name):  # relative jump to a label
        emit(op, 0)
        fixups.append((len(code) - 1, name))

    emit(0xF3)                    # di
    emit(0x31, 0xFE, 0xFF)        # ld sp, $FFFE
    label('vbl0')
    emit(0xF0, 0x44)              # ldh a, (LY)
    emit(0xFE, 0x90)              # cp 144
    jr(0x20, 'vbl0')              # jr nz
    emit(0xAF)                    # xor a
    emit(0xE0, 0x40)              # ldh (LCDC), a: screen off
    # tiles 1 and 2 from the table at $0200
    emit(0x21, 0x10, 0x80)        # ld hl, $8010
    emit(0x11, 0x00, 0x02)        # ld de, $0200
    emit(0x0E, 0x20)              # ld c, 32
    label('copy')
    emit(0x1A, 0x22, 0x13, 0x0D)  # ld a,(de); ld (hl+),a; inc de; dec c
    jr(0x20, 'copy')
    # background map: tiles 1 and 2 in turn
    emit(0x21, 0x00, 0x98)        # ld hl, $9800
    emit(0x01, 0x00, 0x04)        # ld bc, $0400
    label('fill')
    emit(0x7D, 0xE6, 0x01, 0x3C, 0x22)  # ld a,l; and 1; inc a; ld (hl+),a
    emit(0x0B, 0x78, 0xB1)        # dec bc; ld a,b; or c
    jr(0x20, 'fill')
    if color:  # background palette 0: white, red, green, blue
        emit(0x3E, 0x80, 0xE0, 0x68)  # ld a,$80; ldh (BCPS),a (auto increment)
        for c in (0x7FFF, 0x001F, 0x03E0, 0x7C00):
            emit(0x3E, c & 0xFF, 0xE0, 0x69, 0x3E, c >> 8, 0xE0, 0x69)
    emit(0x3E, 0xE4, 0xE0, 0x47)  # BGP = 11 10 01 00
    # sound: channel 1, a steady tone
    for reg, val in ((0x26, 0x80), (0x24, 0x77), (0x25, 0xFF), (0x11, 0x80), (0x12, 0xF0), (0x13, 0x00),
                     (0x14, 0x87)):
        emit(0x3E, val, 0xE0, reg)
    emit(0x3E, 0x91, 0xE0, 0x40)  # LCDC: on, background on
    label('loop')
    emit(0xF0, 0x44, 0xFE, 0x90)  # wait for line 144
    jr(0x20, 'loop')
    emit(0xF0, 0x43, 0x3C, 0xE0, 0x43)  # SCX += 1
    label('wait')
    emit(0xF0, 0x44, 0xFE, 0x90)  # wait until line 144 is over
    jr(0x28, 'wait')
    jr(0x18, 'loop')
    for at, name in fixups:
        rel = labels[name] - (0x150 + at + 1)
        assert -128 <= rel < 128
        code[at] = rel & 0xFF
    return code


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    out, color, title = args[0], '--color' in args, 'BSPTEST'
    if '--title' in args:
        title = args[args.index('--title') + 1]
    rom = bytearray(0x8000)
    rom[0x100:0x104] = bytes((0x00, 0xC3, 0x50, 0x01))  # nop; jp $0150
    t = title.upper().encode('ascii')[:11]
    rom[0x134:0x134 + len(t)] = t
    rom[0x143] = 0x80 if color else 0x00
    rom[0x147] = rom[0x148] = rom[0x149] = 0x00         # no mapper, 32 KiB, no RAM
    chk = 0
    for b in rom[0x134:0x14D]:
        chk = (chk - b - 1) & 0xFF
    rom[0x14D] = chk
    code = assemble(color)
    rom[0x150:0x150 + len(code)] = code
    rom[0x200:0x210] = bytes((0xFF, 0x00) * 8)          # tile 1: colour 1
    rom[0x210:0x220] = bytes((0xFF, 0xFF) * 8)          # tile 2: colour 3
    with open(out, 'wb') as f:
        f.write(rom)


if __name__ == '__main__':
    main()
