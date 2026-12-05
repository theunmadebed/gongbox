#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""THE BLACK-KEY SELECTOR, FIVE WAYS. PICTURES ONLY.

The black-key selector, mocked up five ways on one sheet, in bronze, at the
unit's real 240x240. Names stay INSIDE the tines in every version. Each
version is shown twice: Scales page 1 (eleven options, the longest names) and
the reverb page (five options, six keys unused), each with one option selected.

NOTHING HERE TOUCHES THE FIRMWARE. It draws into its own buffer with the
device's own bitmap font, the device's own bronze colourway and the device's
own 240 x 240, so what the sheet shows is what the panel would show - but no
version is built and no file in pool/ changes.

    python3 tools/selector_mock.py      writes pool/build/shots/selector-mock.png

THE FIVE:
  A  as now, for reference
  B  all tines the same height, otherwise as now
  C  same height, hanging from a top bar like the home screen's tines,
     grouped in twos and threes exactly as the unit's black keys are
  D  as C, but drawn as black keys: dark fill, light lettering, the selected
     one lit bright, unused keys shown as empty outlines
  E  hanging from the top bar in the current layout's shape: a base length
     that fits the longest name, plus extra length that follows the layout
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_sheet as ms

OUT = os.path.join(os.path.dirname(HERE), "pool", "build", "shots")
W = H = 240

#  ---- the device's own BRONZE colourway, read out of pool/app.c ----------
def colway():
    src = open(os.path.join(os.path.dirname(HERE), "pool", "app.c")).read()
    blk = re.search(r"/\* Bronze[^*]*\*/\s*\{(.*?)\}", src, re.S).group(1)
    v = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", blk)]
    return [tuple(v[i * 3:i * 3 + 3]) for i in range(5)]


GROUND, GOLD, LABEL, LIT, RULE = colway()

#  the unit's own black-key grouping, from pool/app.c's BK_GROUP
BK_GROUP = [0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 4]

SCALES = ["Major pent.", "Minor pent.", "Hirajoshi", "In sen", "Iwato",
          "Kumoi", "Ritusen", "Egyptian", "Blues", "Yo", "Insen 2"]
REVERB = ["Off", "Ambience", "Room", "Plate", "Hall"]


def blank():
    px = bytearray(W * H * 3)
    for i in range(W * H):
        px[3 * i:3 * i + 3] = bytes(GROUND)
    return px


def rect(px, x, y, w, h, c):
    for yy in range(max(0, y), min(H, y + h)):
        k = (yy * W + max(0, x)) * 3
        n = min(W, x + w) - max(0, x)
        if n > 0:
            px[k:k + n * 3] = bytes(c) * n


def frame(px, x, y, w, h, c):
    rect(px, x, y, w, 1, c); rect(px, x, y + h - 1, w, 1, c)
    rect(px, x, y, 1, h, c); rect(px, x + w - 1, y, 1, h, c)


def text_up(px, face, x, y, s, c, bg):
    """A name running UP a tine, which is how the unit draws them.

    THE SCRATCH BUFFER IS FILLED WITH THE DESTINATION COLOUR FIRST. The first
    version left it black, and ms.draw_text blends an antialiased edge toward
    whatever is already there - so every glyph came out with a dark halo on a
    light tine and read as a double strike. Filling with the background the
    text will actually sit on makes the blend the right one.
    """
    #  THE SCRATCH IS WIDER THAN THE ADVANCE. ms.text_w sums the ADVANCES,
    #  but a glyph's bitmap can be wider than its own advance - so a buffer
    #  of exactly text_w clipped the last character of every name, and every
    #  mock-up lost a letter off the top of each tine.
    tw = ms.text_w(face, s) + 8
    h = face[0]
    buf = bytearray(tw * h * 3)
    for i in range(tw * h):
        buf[3 * i:3 * i + 3] = bytes(bg)
    ms.draw_text(buf, tw, 0, 0, face, s, c)
    for sy in range(h):
        for sx in range(tw):
            k = (sy * tw + sx) * 3
            X, Y = x + sy, y - sx
            if 0 <= X < W and 0 <= Y < H:
                j = (Y * W + X) * 3
                px[j:j + 3] = buf[k:k + 3]


def header(px, face, title):
    ms.draw_text(px, W, 10, 8, face, title, LIT)


def xs_of(n, group):
    """The x of each tine, with the unit's own group gaps."""
    xs, x = [], 10
    for i in range(n):
        xs.append(x)
        x += 17 + (6 if i < n - 1 and group[i] != group[i + 1] else 1)
    return xs


def version(which, names, sel, nkeys=11):
    face = ms.load_face("S")
    px = blank()
    header(px, face, "SCALES 1 of 5" if nkeys == 11 and len(names) == 11
           else "REVERB")
    xs = xs_of(nkeys, BK_GROUP)
    longest = max(ms.text_w(face, s) for s in names)

    if which in ("A", "B"):
        for i in range(nkeys):
            if i >= len(names):
                continue
            nm = names[i]
            ln = 60 + ms.text_w(face, nm) if which == "A" else 60 + longest
            ln = min(ln, 118)
            rect(px, xs[i], 178 - ln, 17, ln, LIT if i == sel else GOLD)
            text_up(px, face, xs[i] + 1, 172, nm, GROUND,
                    LIT if i == sel else GOLD)
    elif which in ("C", "E"):
        rect(px, 10, 68, 220, 4, GOLD)
        base = min(60 + longest, 100)
        for i in range(nkeys):
            if i >= len(names):
                continue
            nm = names[i]
            extra = 0
            if which == "E":
                #  the home screen's own shape - TINE_MAX down to TINE_MIN
                #  across the board - resampled to eleven
                p = i * 15 // (nkeys - 1)
                extra = (100 - 40) - (100 - 40) * p // 15
            ln = base + extra
            rect(px, xs[i], 72, 17, ln, LIT if i == sel else GOLD)
            text_up(px, face, xs[i] + 1, 72 + ln - 4, nm, GROUND,
                    LIT if i == sel else GOLD)
    elif which == "D":
        rect(px, 10, 68, 220, 4, GOLD)
        ln = min(60 + longest, 100)
        for i in range(nkeys):
            if i >= len(names):
                #  an unused key: an empty outline and no name
                frame(px, xs[i], 72, 17, ln, RULE)
                continue
            nm = names[i]
            if i == sel:
                rect(px, xs[i], 72, 17, ln, LIT)
                text_up(px, face, xs[i] + 1, 72 + ln - 4, nm, GROUND, LIT)
            else:
                rect(px, xs[i], 72, 17, ln, GROUND)
                frame(px, xs[i], 72, 17, ln, GOLD)
                text_up(px, face, xs[i] + 1, 72 + ln - 4, nm, GOLD,
                        GROUND)
    return px


def main():
    os.makedirs(OUT, exist_ok=True)
    face = ms.load_face("S")
    panels = []
    for which in "ABCDE":
        panels.append(("%s  Scales 1 of 5" % which,
                       version(which, SCALES, 1)))
        panels.append(("%s  Reverb" % which,
                       version(which, REVERB, 3)))
    pad, lab = 16, 24
    cell = W * 2
    cols = 2
    rows = (len(panels) + cols - 1) // cols
    sw = pad + cols * (cell + pad)
    sh = pad + 40 + rows * (lab + cell + pad)
    sheet = bytearray(sw * sh * 3)
    for i in range(sw * sh):
        sheet[3 * i:3 * i + 3] = bytes(ms.BG)
    ms.draw_text(sheet, sw, pad, pad, face,
                 "GONGBOX - the black-key selector, five ways. Bronze, at "
                 "the unit's 240 x 240, shown at twice.",
                 ms.FG)
    for i, (label, px) in enumerate(panels):
        cx = pad + (i % cols) * (cell + pad)
        cy = pad + 40 + (i // cols) * (lab + cell + pad)
        ms.draw_text(sheet, sw, cx, cy, face, label, ms.FG)
        dbl = ms.double(px, W, H)
        for y in range(cell):
            row = dbl[y * cell * 3:(y + 1) * cell * 3]
            k = ((cy + lab + y) * sw + cx) * 3
            sheet[k:k + cell * 3] = row
        #  and each one at ITS OWN SIZE too, which is where readability is
        #  actually decided
        #  the % binds tighter than the +, so the suffix has to go INSIDE
        #  the format or the reverb panels write "selector-a.png-reverb" -
        #  which they did, silently, on the first run
        nm2 = "selector-%s%s.png" % (label.split()[0].lower(),
                                     "-reverb" if "Reverb" in label else "-scales")
        ms.png(os.path.join(OUT, nm2), W, H, px)
    out = os.path.join(OUT, "selector-mock.png")
    ms.png(out, sw, sh, sheet)
    print("  %s  (%d x %d, %d panels)" % (out, sw, sh, len(panels)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
