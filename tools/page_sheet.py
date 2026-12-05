#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""EVERY PAGE OF THE POOL APP, AS ONE SHEET.

A screenshot of EVERY page of the image, as one sheet, named by page, so the
pages can be reviewed side by side.

pool/tests/shots.txt walks the instrument and writes one `fbdump` a page -
240 x 240 RGB565, exactly what the panel's own controller is handed. This
turns each into a PNG at 2x (every pixel doubled, so nothing is smoothed
away) and composes them into one sheet, four across, each under its own name.

It reuses tools/make_sheet.py's PNG writer and font rather than carrying a
second copy: that file already does this for the FULL app, and the only thing
that differs here is which screens and how many.

    python3 tools/page_sheet.py        writes pool/build/shots/pages-sheet.png
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_sheet as ms          # the PNG writer, the font and read565/double

DIR = os.path.join(os.path.dirname(HERE), "pool", "build", "shots")
W = H = 240
COLS = 4


def label_of(name):
    """"09-sequence-page2" -> "09  sequence page2" - the file name IS the
    label, because the sheet wants them named by page and a second table
    of prose names is a second thing to keep in step."""
    n = re.sub(r"^(\d+)-", r"\1  ", name)
    return n.replace("-", " ")


def main():
    face = ms.load_face("S")
    #  A LETTER AFTER THE NUMBER COUNTS TOO - 13b, 14b, 15b. The
    #  pattern was two digits and a hyphen exactly, so a page inserted as
    #  "13b-" was silently left off the sheet: the dump was written, the
    #  file was there, and the sheet simply did not have it. Inserting by
    #  letter is how a page goes in without renumbering twenty files after
    #  it, and the sort order still puts 13b between 13 and 14.
    raws = sorted(f for f in os.listdir(DIR) if f.endswith(".raw")
                  and re.match(r"^\d\d[a-z]?-", f))
    if not raws:
        print("no page dumps in %s - run pool/tests/shots.txt first" % DIR)
        return 1
    have = []
    for f in raws:
        name = f[:-4]
        px = ms.read565(os.path.join(DIR, f))
        ms.png(os.path.join(DIR, name + ".png"), W, H, px)
        have.append((name, label_of(name), ms.double(px, W, H)))
        print("  %s.png" % name)

    pad, lab = 16, 24
    cell = W * 2
    rows = (len(have) + COLS - 1) // COLS
    sw = pad + COLS * (cell + pad)
    sh = pad + 40 + rows * (lab + cell + pad)
    sheet = bytearray(sw * sh * 3)
    for i in range(sw * sh):
        sheet[3 * i:3 * i + 3] = bytes(ms.BG)
    ms.draw_text(sheet, sw, pad, pad, face,
                 "GONGBOX 0.17 - EVERY PAGE, at twice 240 x 240.", ms.FG)
    for i, (name, label, px) in enumerate(have):
        cx = pad + (i % COLS) * (cell + pad)
        cy = pad + 40 + (i // COLS) * (lab + cell + pad)
        ms.draw_text(sheet, sw, cx, cy, face, label, ms.FG)
        for y in range(cell):
            row = px[y * cell * 3:(y + 1) * cell * 3]
            k = ((cy + lab + y) * sw + cx) * 3
            sheet[k:k + cell * 3] = row
    out = os.path.join(DIR, "pages-sheet.png")
    ms.png(out, sw, sh, sheet)
    print("\n  %s  (%d x %d, %d pages)" % (out, sw, sh, len(have)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
