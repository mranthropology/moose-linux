#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Draw desk's 24x24 one-bit launcher icons and write icons.h.

    python3 -I userland/apps/mkicons.py > userland/apps/icons.h

Each icon is drawn with a few shapes on a grid, then packed to bits.
Pass --show to print them instead.
"""
import math
import sys

N = 24


class Pic:
    def __init__(self):
        self.g = [['.'] * N for _ in range(N)]

    def px(self, x, y):
        if 0 <= x < N and 0 <= y < N:
            self.g[y][x] = 'X'

    def clear(self, x, y):
        if 0 <= x < N and 0 <= y < N:
            self.g[y][x] = '.'

    def box(self, x0, y0, x1, y1):          # outline, corners included
        for x in range(x0, x1 + 1):
            self.px(x, y0)
            self.px(x, y1)
        for y in range(y0, y1 + 1):
            self.px(x0, y)
            self.px(x1, y)

    def fill(self, x0, y0, x1, y1, ink=True):
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                (self.px if ink else self.clear)(x, y)

    def line(self, x0, y0, x1, y1):
        n = max(abs(x1 - x0), abs(y1 - y0), 1)
        for i in range(n + 1):
            self.px(round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n))

    def ellipse(self, cx, cy, rx, ry, steps=96):
        for i in range(steps):
            a = 2 * math.pi * i / steps
            self.px(round(cx + rx * math.cos(a)), round(cy + ry * math.sin(a)))

    def rows(self):
        return [''.join(r) for r in self.g]


def term():
    p = Pic()
    p.box(1, 2, 22, 17)
    p.fill(3, 4, 20, 15)                     # a dark screen
    for i in range(3):                       # ">" in paper
        p.clear(6 + i, 7 + i)
        p.clear(6 + i, 11 - i)
    p.fill(11, 12, 16, 12, ink=False)        # "_"
    p.fill(9, 18, 14, 19)                    # stand
    p.fill(5, 20, 18, 21)
    return p


def edit():
    p = Pic()
    p.box(3, 1, 17, 19)                      # a page
    for y in (5, 8, 11):
        p.line(6, y, 14, y)
    for k in range(-1, 4):                   # clear a path for the pencil
        p.line(8 + k, 21, 22, 7 + k)
    for k in range(3):                       # its body, three pixels wide
        p.line(10 + k, 21, 22, 9 + k)
    for x, y in ((17, 14), (18, 15), (19, 16)):
        p.clear(x, y)                        # the ferrule, in paper
    for x, y in ((11, 21), (10, 20), (9, 22), (8, 22), (9, 21)):
        p.px(x, y)                           # the point
    return p


def files():
    p = Pic()
    p.box(1, 6, 22, 20)                      # the folder
    p.line(1, 4, 8, 4)                       # its tab
    p.line(1, 4, 1, 6)
    p.line(8, 4, 10, 6)
    p.box(3, 9, 20, 18)                      # a paper inside
    p.fill(4, 10, 19, 10)
    return p


def web():
    p = Pic()
    p.ellipse(11.5, 11.5, 10.5, 10.5)
    p.ellipse(11.5, 11.5, 4.5, 10.5)
    p.line(2, 8, 21, 8)
    p.line(2, 15, 21, 15)
    p.line(11, 1, 11, 22)
    p.line(12, 1, 12, 22)
    return p


def sysmon():
    p = Pic()
    p.box(1, 2, 22, 21)
    p.line(3, 18, 20, 18)                    # the axis
    pts = [(3, 15), (6, 13), (8, 14), (11, 7), (13, 10), (16, 5), (18, 9), (20, 8)]
    for (a, b), (c, d) in zip(pts, pts[1:]):
        p.line(a, b, c, d)
        p.line(a, b + 1, c, d + 1)
    return p


def setup():
    p = Pic()
    p.ellipse(11.5, 11.5, 10.5, 10.5)
    p.ellipse(11.5, 11.5, 9.5, 9.5)
    for x, y in ((11, 3), (12, 3), (11, 20), (12, 20), (3, 11), (3, 12),
                 (20, 11), (20, 12)):         # 12, 6, 9 and 3
        p.px(x, y)
    p.fill(11, 6, 12, 12)                    # the hands: about ten past twelve
    p.line(12, 12, 16, 15)
    p.line(12, 11, 16, 14)
    return p


def worm():
    p = Pic()
    for x in range(1, 19):                   # a wavy body, three pixels thick
        y = round(13 + 5 * math.sin((x - 1) / 3.0))
        p.fill(x, y - 1, x, y + 1)
    p.fill(17, 5, 22, 10)                    # the head
    p.clear(17, 5)
    p.clear(22, 5)
    p.clear(19, 7)                           # an eye
    p.line(22, 9, 23, 11)                    # a tongue
    p.fill(2, 21, 3, 22)                     # food
    p.fill(7, 3, 8, 4)
    return p


def cards():
    p = Pic()
    p.box(2, 1, 14, 17)                      # a card, and one in front of it
    p.fill(4, 3, 5, 6)
    p.fill(8, 5, 21, 23, ink=False)
    p.box(9, 6, 21, 22)
    p.fill(11, 8, 12, 11)                    # its corner
    for i in range(4):                       # a diamond
        p.line(15 - i, 12 + i, 16 + i, 12 + i)
        p.line(15 - i, 19 - i, 16 + i, 19 - i)
    return p


def wifi():
    p = Pic()
    for rad in (15, 14, 10, 9, 5, 4):        # three arcs over a dot
        for a in range(-45, 46, 2):
            t = math.radians(a)
            p.px(round(11.5 + rad * math.sin(t)), round(19 - rad * math.cos(t)))
    p.fill(10, 18, 13, 20)
    return p


def calc():
    p = Pic()
    p.box(4, 1, 19, 22)
    p.fill(6, 3, 17, 7)                      # its display
    for y in (10, 14, 18):                   # and keys
        for x in (6, 10, 15):
            p.fill(x, y, x + 2, y + 2)
    return p


def doubles():
    p = Pic()
    p.box(1, 1, 11, 11)                      # four tiles, two of them dark
    p.fill(13, 1, 22, 11)
    p.fill(1, 13, 11, 22)
    p.box(13, 13, 22, 22)
    for x, y in ((4, 4), (16, 16)):          # a 2 in the light ones
        p.line(x, y, x + 3, y)
        p.line(x + 3, y, x + 3, y + 2)
        p.line(x, y + 2, x + 3, y + 2)
        p.line(x, y + 2, x, y + 4)
        p.line(x, y + 4, x + 3, y + 4)
    return p


def facets():
    p = Pic()
    p.line(6, 4, 17, 4)                      # a cut gem
    p.line(1, 10, 22, 10)
    p.line(6, 4, 1, 10)
    p.line(17, 4, 22, 10)
    p.line(1, 10, 11, 21)
    p.line(22, 10, 12, 21)
    p.line(8, 10, 11, 21)
    p.line(15, 10, 12, 21)
    p.line(6, 4, 8, 10)
    p.line(17, 4, 15, 10)
    p.line(11, 4, 8, 10)
    p.line(12, 4, 15, 10)
    return p


def more():
    p = Pic()
    for x in (3, 10, 17):                    # three dots
        p.fill(x, 10, x + 3, 13)
    return p


def leave():
    p = Pic()
    p.box(2, 1, 13, 22)                      # a door frame
    p.fill(3, 2, 9, 21)                      # the door, swung open
    p.clear(8, 11)
    for i in range(9):                       # an arrow out of it
        p.px(13 + i, 11)
        p.px(13 + i, 12)
    for i in range(4):
        p.line(21 - i, 11 - i, 21 - i, 12 + i)
    return p


ICONS = [('term', term), ('edit', edit), ('files', files), ('web', web),
         ('sysmon', sysmon), ('setup', setup), ('worm', worm), ('cards', cards),
         ('exit', leave), ('wifi', wifi), ('calc', calc), ('doubles', doubles),
         ('facets', facets), ('more', more)]


def main():
    pics = [(name, f().rows()) for name, f in ICONS]
    if '--show' in sys.argv:
        for name, rows in pics:
            print(name)
            print('\n'.join(r.replace('.', ' ').replace('X', '#') for r in rows))
        return
    print('/* desk\'s launcher icons, 24x24, one bit a pixel: 3 bytes a row, the')
    print(' * leftmost pixel in the top bit; 1 is ink. Packed, because desk is part')
    print(' * of the ROM image, which sits in RAM.')
    print(' * Generated by mkicons.py: change that, not this. */')
    for name, rows in pics:
        assert len(rows) == N and all(len(r) == N for r in rows)
        out = []
        for r in rows:
            v = int(r.replace('X', '1').replace('.', '0'), 2)
            out += [v >> 16, (v >> 8) & 255, v & 255]
        print(f'static const unsigned char pic_{name}[{3 * N}] = {{')
        for i in range(0, len(out), 12):
            print('\t' + ' '.join(f'0x{x:02x},' for x in out[i:i + 12]))
        print('};')

main()
