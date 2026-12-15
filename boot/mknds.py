#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Pack the ARM9 stub, kernel Image, DTB and ROMfs into a direct-boot .nds.

usage: mknds.py stub9.bin stub7.bin Image nds.dtb rootfs.romfs out.nds
Layout must match kernel/dts/nds-ds.dts.
"""
import struct
import sys

ARM9_RAM = 0x02000000
KERNEL = 0x02008000
DTB = 0x02240000
ROMFS = 0x02280000
ROMFS_MAX = 0x00100000   # 1 MiB cap; RAM is given up only for what is used
ARM7_RAM = 0x037F8000
ARM9_ROM_OFF = 0x4000


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def place(buf, addr, blob, name):
    off = addr - ARM9_RAM
    if len(buf) > off:
        sys.exit(f"{name} at {addr:#x} overlaps the previous part (ends {ARM9_RAM + len(buf):#x})")
    buf += b"\0" * (off - len(buf)) + blob
    return buf


def main():
    stub9, stub7, image, dtb, romfs, out = sys.argv[1:7]
    stub9, stub7, image, dtb, romfs = (open(p, "rb").read() for p in (stub9, stub7, image, dtb, romfs))
    if len(romfs) > ROMFS_MAX:
        sys.exit(f"ROMfs is {len(romfs)} bytes; the cap is {ROMFS_MAX}")
    arm9 = bytearray()
    arm9 = place(arm9, ARM9_RAM, stub9, "stub")
    arm9 = place(arm9, KERNEL, image, "kernel")
    arm9 = place(arm9, DTB, dtb, "dtb")
    arm9 = place(arm9, ROMFS, romfs, "romfs")
    arm9 += b"\0" * (-len(arm9) % 0x200)
    stub7 = stub7 + b"\0" * (-len(stub7) % 0x200)

    arm7_off = ARM9_ROM_OFF + len(arm9)
    total = arm7_off + len(stub7)
    hdr = bytearray(0x4000)
    hdr[0x00:0x0C] = b"DSLINUX\0\0\0\0\0"
    hdr[0x0C:0x10] = b"####"
    hdr[0x10:0x12] = b"00"
    struct.pack_into("<IIII", hdr, 0x20, ARM9_ROM_OFF, ARM9_RAM, ARM9_RAM, len(arm9))
    struct.pack_into("<IIII", hdr, 0x30, arm7_off, ARM7_RAM, ARM7_RAM, len(stub7))
    # Fields ndstool fills in and some flashcart loaders read: device capacity
    # (128 KiB << n covers the file), normal/KEY1 ROM transfer settings, and
    # the secure-area delay. No Nintendo logo: loaders for homebrew skip it.
    cap = 0
    while (0x20000 << cap) < total:
        cap += 1
    hdr[0x14] = cap
    struct.pack_into("<II", hdr, 0x60, 0x00586000, 0x001808F8)
    struct.pack_into("<H", hdr, 0x6E, 0x051E)
    struct.pack_into("<I", hdr, 0x80, total)
    struct.pack_into("<I", hdr, 0x84, 0x4000)
    struct.pack_into("<H", hdr, 0x15E, crc16(hdr[:0x15E]))
    with open(out, "wb") as f:
        f.write(hdr + arm9 + stub7)
    print(f"{out}: {total} bytes; ARM9 {len(arm9)} bytes at {ARM9_RAM:#x} "
          f"(kernel {len(image)}, dtb {len(dtb)}, romfs {len(romfs)}); ARM7 {len(stub7)} at {ARM7_RAM:#x}")


if __name__ == "__main__":
    main()
