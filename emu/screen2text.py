#!/usr/bin/env python3
"""Read the DS top screen as text.

The kernel console (fbcon) draws the 4x6 "mini" font on a fixed 64x32 grid,
so each cell of a 256x192 screenshot can be matched exactly against the
font's glyphs (emu/font4x6.txt). Each cell is split at
the midpoint of its darkest and lightest pixels, so any two colours read
(a highlighted row, say); a cell that doesn't match is tried inverted too,
for dark text on a light background (the web browser). Unknown cells (the cursor, colour changes)
come out as '?'. '0' and 'O' share a glyph and both read as '0'.

usage: screen2text.py FONT_TABLE GRAY_RAW
  GRAY_RAW: 256x192 bytes, 8-bit gray, e.g.
  convert shot.png -crop 256x192+0+0 +repage -depth 8 gray:shot.gray
"""
import sys

W, H, CW, CH = 256, 192, 4, 6
MIN_CONTRAST = 24  # a cell with less is blank


def load_font(path):
    glyphs = {}
    for line in open(path):
        if line.startswith("#") or not line.strip():
            continue
        key, code = line.split()[:2]
        glyphs.setdefault(key, chr(int(code)))  # first wins: '0' over 'O'
    return glyphs


def decode(glyphs, pix):
    rows = []
    for r in range(H // CH):
        out = []
        for c in range(W // CW):
            cell = [pix[(r * CH + y) * W + c * CW + x]
                    for y in range(CH) for x in range(CW)]
            lo, hi = min(cell), max(cell)
            if hi - lo < MIN_CONTRAST:
                out.append(" ")
                continue
            thr = (lo + hi) // 2
            key = ""
            for y in range(CH):
                nib = 0
                for x in range(CW):
                    if cell[y * CW + x] > thr:
                        nib |= 8 >> x
                key += "%x" % nib
            inv = "".join("%x" % (15 - int(k, 16)) for k in key)
            if key in ("000000", "ffffff"):
                out.append(" ")
            else:
                out.append(glyphs.get(key) or glyphs.get(inv) or "?")
        rows.append("".join(out).rstrip())
    while rows and not rows[-1]:
        rows.pop()
    return "\n".join(rows)


def main():
    glyphs = load_font(sys.argv[1])
    pix = open(sys.argv[2], "rb").read()
    if len(pix) != W * H:
        sys.exit("expected %d bytes, got %d" % (W * H, len(pix)))
    print(decode(glyphs, pix))


if __name__ == "__main__":
    main()
