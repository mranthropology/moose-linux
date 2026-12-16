#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""A small FAT16 card image for the storage boot test (no dosfstools here).

  fatimg.py make IMG PATH=TEXT...  16 MB: an MBR, one FAT16 partition at
                                   sector 2048, and the files (PATH may
                                   have folders; =@HOSTFILE for bytes)
  fatimg.py cat IMG PATH           print a file (8.3 names: moose/home/x.txt)
  fatimg.py ls IMG [DIR]           list the root directory, or DIR
  fatimg.py dirty IMG              "dirty" or "clean": the mark Linux sets
                                   while the volume is mounted read-write

The image has one sector more than the disk it describes: DeSmuME's
CompactFlash drops writes to an image's last sector.
"""
import struct
import sys

SEC = 512
TOTAL = 32768            # 16 MB
START = 2048             # partition start
PSIZE = TOTAL - START
SPC = 4                  # sectors per cluster
RESERVED = 4
ROOT_ENTRIES = 512
FATSZ = 30               # sectors per FAT: covers ~7680 clusters


def short(name):
    base, _, ext = name.upper().partition(".")
    return (base[:8].ljust(8) + ext[:3].ljust(3)).encode()


def make(path, files):
    """files: (PATH, VALUE) pairs. PATH may have folders (moose/opt/bin/net);
    VALUE is the text, or @HOSTFILE for a file's bytes."""
    img = bytearray(SEC * (TOTAL + 1))
    mbr = bytearray(SEC)
    struct.pack_into("<B3sB3sII", mbr, 0x1BE, 0x00, b"\xfe\xff\xff", 0x06,
                     b"\xfe\xff\xff", START, PSIZE)
    mbr[510:512] = b"\x55\xaa"
    img[:SEC] = mbr
    bs = bytearray(SEC)
    bs[0:3] = b"\xeb\x3c\x90"
    bs[3:11] = b"MOOSE   "
    struct.pack_into("<HBHBHHBHHHII", bs, 11, SEC, SPC, RESERVED, 2,
                     ROOT_ENTRIES, PSIZE, 0xF8, FATSZ, 63, 255, START, 0)
    struct.pack_into("<BBBI11s8s", bs, 36, 0x80, 0, 0x29, 0x4D4F4F53,
                     b"MOOSE SD   ", b"FAT16   ")
    bs[510:512] = b"\x55\xaa"
    p = START * SEC
    img[p:p + SEC] = bs
    fat = bytearray(FATSZ * SEC)
    struct.pack_into("<HH", fat, 0, 0xFFF8, 0xFFFF)
    root = bytearray(ROOT_ENTRIES * 32)
    root[0:11] = b"MOOSE SD   "
    root[11] = 0x08                      # volume label
    data = p + (RESERVED + 2 * FATSZ + ROOT_ENTRIES * 32 // SEC) * SEC
    csize = SPC * SEC
    nextc = [2]

    def store(body):                     # a cluster chain holding body
        n = max(1, -(-len(body) // csize))
        c = nextc[0]
        for k in range(n):
            struct.pack_into("<H", fat, 2 * (c + k), c + k + 1 if k < n - 1 else 0xFFFF)
        o = data + (c - 2) * csize
        img[o:o + len(body)] = body
        nextc[0] += n
        return c

    def entry(buf, i, name, attr, clus, size):
        e = 32 * i
        buf[e:e + 11] = name if isinstance(name, bytes) else short(name)
        buf[e + 11] = attr
        struct.pack_into("<HI", buf, e + 26, clus, size)

    tree = {}
    for name, val in files:
        body = open(val[1:], "rb").read() if val.startswith("@") else val.encode()
        parts = name.split("/")
        d = tree
        for part in parts[:-1]:
            d = d.setdefault(part, {})
        d[parts[-1]] = body

    def fill(d, buf, first, me, parent):
        i = first
        if me:                           # a subfolder: . and ..
            entry(buf, 0, b".          ", 0x10, me, 0)
            entry(buf, 1, b"..         ", 0x10, parent, 0)
            i = 2
        for name, v in d.items():
            if isinstance(v, dict):
                c = store(bytes(csize))  # one cluster: 64 entries
                sub = bytearray(csize)
                fill(v, sub, 0, c, me)
                o = data + (c - 2) * csize
                img[o:o + csize] = sub
                entry(buf, i, name, 0x10, c, 0)
            else:
                entry(buf, i, name, 0x20, store(v), len(v))
            i += 1

    fill(tree, root, 1, 0, 0)
    for f in range(2):
        o = p + (RESERVED + f * FATSZ) * SEC
        img[o:o + len(fat)] = fat
    o = p + (RESERVED + 2 * FATSZ) * SEC
    img[o:o + len(root)] = root
    open(path, "wb").write(img)


def volume(img):
    start = struct.unpack_from("<I", img, 0x1BE + 8)[0]
    p = start * SEC
    sec, spc, res, nfats, nroot, _, _, fatsz = struct.unpack_from("<HBHBHHBH", img, p + 11)
    fat = p + res * sec
    root = fat + nfats * fatsz * sec
    data = root + nroot * 32
    return fat, root, nroot, data, spc * sec


def entries(img, clus=0):
    """(name, first cluster, size) of each file and directory in the root
    directory, or in the directory starting at cluster clus."""
    _, root, nroot, _, _ = volume(img)
    d = read(img, clus, 1 << 30) if clus else img[root:root + 32 * nroot]
    for e in range(0, len(d) - 31, 32):
        if d[e] == 0:
            break
        if d[e] in (0xE5, 0x2E) or d[e + 11] & 0x0F == 0x0F or d[e + 11] & 0x08:
            continue                     # deleted, . and .., long names, label
        name = d[e:e + 8].decode().rstrip()
        ext = d[e + 8:e + 11].decode().rstrip()
        first, size = struct.unpack_from("<HI", d, e + 26)
        yield (name + "." + ext if ext else name), first, size


def read(img, clus, size):
    fat, _, _, data, csize = volume(img)
    out = bytearray()
    while 2 <= clus < 0xFFF8 and len(out) < size:
        o = data + (clus - 2) * csize
        out += img[o:o + csize]
        clus = struct.unpack_from("<H", img, fat + 2 * clus)[0]
    return bytes(out[:size])


def find(img, path):
    clus, size = 0, 0
    for part in path.upper().strip("/").split("/"):
        for name, c, n in entries(img, clus):
            if name == part:
                clus, size = c, n
                break
        else:
            sys.exit(f"{path}: not on the card")
    return clus, size


def main():
    cmd, path = sys.argv[1:3]
    if cmd == "make":
        make(path, [a.split("=", 1) for a in sys.argv[3:]])
        return
    img = open(path, "rb").read()
    if cmd == "dirty":
        p = struct.unpack_from("<I", img, 0x1BE + 8)[0] * SEC
        fat16 = struct.unpack_from("<H", img, p + 22)[0] != 0
        print("dirty" if img[p + (0x25 if fat16 else 0x41)] & 1 else "clean")
    elif cmd == "ls":
        clus = find(img, sys.argv[3])[0] if len(sys.argv) > 3 else 0
        for name, _, size in entries(img, clus):
            print(name, size)
    elif cmd == "cat":
        clus, size = find(img, sys.argv[3])
        sys.stdout.flush()
        sys.stdout.buffer.write(read(img, clus, size))


if __name__ == "__main__":
    main()
