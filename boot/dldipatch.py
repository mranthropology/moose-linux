#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Patch a DLDI driver into a .nds file's DLDI stub, as flashcart loaders and
devkitPro's dlditool do (same algorithm as dlditool.c v1.25).

usage: dldipatch.py DRIVER.dldi IN.nds OUT.nds

Finds the stub (magic + " Chishm\\0", 4-byte aligned), copies the driver
over it, and moves it from its link address to the stub's run address
(the stub's "text start" field): every header address, and with FIX_ALL /
FIX_GLUE / FIX_GOT every word in those ranges that points into the driver.
"""
import struct
import sys

SIG = b"\xed\xa5\x8d\xbf Chishm\0"
FIX_ALL, FIX_GLUE, FIX_GOT, FIX_BSS = 1, 2, 4, 8
O_VERSION, O_SIZE, O_FIX, O_SPACE = 0x0C, 0x0D, 0x0E, 0x0F
O_TEXT, O_DATA_END, O_GLUE, O_GLUE_END = 0x40, 0x44, 0x48, 0x4C
O_GOT, O_GOT_END, O_BSS, O_BSS_END = 0x50, 0x54, 0x58, 0x5C
O_STARTUP = 0x68
RELOCATED = [O_TEXT, O_DATA_END, O_GLUE, O_GLUE_END, O_GOT, O_GOT_END,
             O_BSS, O_BSS_END] + [O_STARTUP + 4 * i for i in range(6)]


def rd(b, o):
    return struct.unpack_from("<I", b, o)[0]


def main():
    drv = bytearray(open(sys.argv[1], "rb").read())
    app = bytearray(open(sys.argv[2], "rb").read())
    if drv[:12] != SIG or drv[O_VERSION] != 1:
        sys.exit("not a DLDI driver")
    stub = next((o for o in range(0, len(app) - 12, 4) if app[o:o + 12] == SIG), None)
    if stub is None:
        sys.exit("no DLDI stub in " + sys.argv[2])
    if drv[O_SIZE] > app[stub + O_SPACE]:
        sys.exit(f"driver needs {1 << drv[O_SIZE]} bytes; the stub has {1 << app[stub + O_SPACE]}")
    mem = rd(app, stub + O_TEXT) or rd(app, stub + O_STARTUP) - 0x80
    start = rd(drv, O_TEXT)
    size = 1 << drv[O_SIZE]
    end = start + size
    off = (mem - start) & 0xFFFFFFFF
    drv += b"\0" * (size - len(drv))
    drv = drv[:size]
    drv[O_SPACE] = app[stub + O_SPACE]
    for o in RELOCATED:
        struct.pack_into("<I", drv, o, (rd(drv, o) + off) & 0xFFFFFFFF)

    def fix(lo, hi):        # byte-stepped, as dlditool does
        for a in range(lo - mem, hi - mem):
            if 0 <= a <= size - 4:
                v = rd(drv, a)
                if start <= v < end:
                    struct.pack_into("<I", drv, a, (v + off) & 0xFFFFFFFF)

    fl = drv[O_FIX]
    if fl & FIX_ALL:
        fix(rd(drv, O_TEXT), rd(drv, O_DATA_END))
    if fl & FIX_GLUE:
        fix(rd(drv, O_GLUE), rd(drv, O_GLUE_END))
    if fl & FIX_GOT:
        fix(rd(drv, O_GOT), rd(drv, O_GOT_END))
    if fl & FIX_BSS:
        b0, b1 = rd(drv, O_BSS) - mem, rd(drv, O_BSS_END) - mem
        drv[b0:b1] = b"\0" * (b1 - b0)
    app[stub:stub + size] = drv
    open(sys.argv[3], "wb").write(app)
    name = drv[0x10:0x40].split(b"\0")[0].decode()
    print(f"dldi: patched \"{name}\" ({size} bytes) at {mem:#x}, file offset {stub:#x}")


if __name__ == "__main__":
    main()
