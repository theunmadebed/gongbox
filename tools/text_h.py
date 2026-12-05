#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""How tall the text actually is, straight out of a generated font header.

A face's `h` is its line box, not its letters: at 12 px the box is 14 rows and a
capital fills nine of them. This reads the glyph bitmaps and reports the rows that
carry ink, which is the number to judge readability by.

    python3 tools/text_h.py [app/felucca_font.h]      default: Gongbox's own set
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATH = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "app", "felucca_font.h")
src = open(PATH).read()

SAMPLE = {"capital H": "H", "capital O": "O", "digit 8": "8",
          "lower case x": "x", "lower case o": "o", "lower case d (ascender)": "d",
          "lower case p (descender)": "p"}


def face(name):
    d = re.search(r"felucca_font_t FONT_%s = \{ (\d+), (\d+), (\d+), (\d+)," % name, src)
    if not d:
        return None
    h, pad, first, last = (int(d.group(i)) for i in range(1, 5))
    nums = lambda k: [int(x.strip(), 0) for x in re.search(
        r"FONT_%s_%s\[\d+\] = \{([^}]*)\}" % (name, k), src).group(1).split(",") if x.strip()]
    return h, pad, first, nums("BW"), nums("OFF"), nums("DATA"), nums("ADV")


def ink_rows(f, ch):
    h, pad, first, bw, off, data, adv = f
    i = ord(ch) - first
    if i < 0 or i >= len(bw):
        return None
    w, o = bw[i], off[i]
    bpr = (w + 1) // 2
    rows = []
    for y in range(h):
        row = 0
        for x in range(w):
            b = data[o + y * bpr + x // 2]
            row |= (b & 15) if (x & 1) else (b >> 4)
        rows.append(row)
    on = [y for y, r in enumerate(rows) if r]
    return (len(on), on[0], on[-1]) if on else (0, 0, 0)


print(f"{os.path.relpath(PATH, HERE)}\n")
print(f"{'face':<6}{'box':>5}" + "".join(f"{k.split()[-1][:9]:>11}" for k in SAMPLE))
print(f"{'':<6}{'rows':>5}" + "".join(f"{'ink rows':>11}" for k in SAMPLE))
for name in ("T", "XS", "S", "B", "M", "L", "D"):
    f = face(name)
    if not f:
        continue
    line = f"{name:<6}{f[0]:>5}"
    for ch in SAMPLE.values():
        r = ink_rows(f, ch)
        line += f"{(r[0] if r else 0):>11}"
    print(line)
print("\n(box rows = the line box the renderer advances by; ink rows = rows with pixels in them)")
