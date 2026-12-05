#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""Every screen the firmware draws, at the size the FM-1 draws it and at twice that,
plus one sheet of all of them.

The host simulator writes `fbdump NAME.raw` - 240 x 240 RGB565, high byte first,
which is exactly what the panel's own controller is handed. This turns each one into
NAME.png (240 x 240) and NAME-2x.png (480 x 480, each pixel doubled, so nothing is
smoothed away), and composes screens-sheet.png at 2x with the device's own typeface
for the labels.

    python3 tools/make_sheet.py [DIR]       default: app/build/shots

No Pillow and no other library: a PNG is a zlib stream in a handful of chunks.
"""
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "app", "build", "shots")
W = H = 240

#  the order they go on the sheet, and what each one is
SHOTS = [("home", "home"), ("knob-turned", "knob turned"), ("sound", "sound menu (ENV)"),
         ("layout", "LAYOUT (LFO)"), ("tuning", "TUNING (SEL)"), ("global", "GLOBAL (GLO)"),
         ("tempo", "TEMPO turned"), ("measure", "measuring build")]

BG, FG = (0x1a, 0x0a, 0x09), (0xe9, 0xb8, 0x5a)


# ---- the device's own face, for the labels -------------------------------------
def load_face(name="S", path=None):
    src = open(path or os.path.join(HERE, "app", "felucca_font.h")).read()
    d = re.search(r"felucca_font_t FONT_%s = \{ (\d+), (\d+), (\d+), (\d+)," % name, src)
    h, pad, first, last = (int(d.group(i)) for i in range(1, 5))
    nums = lambda k: [int(x.strip(), 0) for x in re.search(
        r"FONT_%s_%s\[\d+\] = \{([^}]*)\}" % (name, k), src).group(1).split(",") if x.strip()]
    return h, first, nums("ADV"), nums("BW"), nums("OFF"), nums("DATA")


def draw_text(px, w, x0, y0, face, s, rgb):
    h, first, adv, bw, off, data = face
    for ch in s:
        i = ord(ch) - first
        if i < 0 or i >= len(adv):
            i = ord("?") - first
        gw, o, bpr = bw[i], off[i], (bw[i] + 1) // 2
        for y in range(h):
            for x in range(gw):
                b = data[o + y * bpr + x // 2]
                a = (b & 15) if (x & 1) else (b >> 4)
                if not a:
                    continue
                X, Y = x0 + x, y0 + y
                if 0 <= X < w and 0 <= Y * w + X < len(px) // 3:
                    k = (Y * w + X) * 3
                    for c in range(3):
                        px[k + c] = (rgb[c] * a + px[k + c] * (15 - a)) // 15
        x0 += adv[i]
    return x0


def text_w(face, s):
    h, first, adv, bw, off, data = face
    return sum(adv[(ord(c) - first) if 0 <= ord(c) - first < len(adv) else ord("?") - first]
               for c in s)


# ---- PNG ----------------------------------------------------------------------
def png(path, w, h, px):
    raw = b"".join(b"\x00" + bytes(px[y * w * 3:(y + 1) * w * 3]) for y in range(h))
    def chunk(t, d):
        c = t + d
        return struct.pack(">I", len(d)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)
    open(path, "wb").write(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b""))


def read565(path):
    d = open(path, "rb").read()
    if len(d) != W * H * 2:
        raise SystemExit(f"{path}: {len(d)} bytes, expected {W * H * 2}")
    px = bytearray(W * H * 3)
    for i in range(W * H):
        v = (d[2 * i] << 8) | d[2 * i + 1]
        r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
        px[3 * i] = (r * 255 + 15) // 31
        px[3 * i + 1] = (g * 255 + 31) // 63
        px[3 * i + 2] = (b * 255 + 15) // 31
    return px


def double(px, w, h):
    out = bytearray(w * 2 * h * 2 * 3)
    for y in range(h):
        for x in range(w):
            k = (y * w + x) * 3
            for dy in range(2):
                for dx in range(2):
                    j = ((y * 2 + dy) * w * 2 + x * 2 + dx) * 3
                    out[j:j + 3] = px[k:k + 3]
    return out


def main():
    face = load_face("S")
    have = []
    for name, label in SHOTS:
        raw = os.path.join(DIR, name + ".raw")
        if not os.path.exists(raw):
            print(f"  (no {name}.raw - skipped)")
            continue
        px = read565(raw)
        png(os.path.join(DIR, name + ".png"), W, H, px)
        png(os.path.join(DIR, name + "-2x.png"), W * 2, H * 2, double(px, W, H))
        have.append((name, label, double(px, W, H)))
        print(f"  {name}.png  {name}-2x.png")

    #  the sheet: three across, at 2x, each under its name
    cols, pad, lab = 3, 18, 26
    cell = W * 2
    rows = (len(have) + cols - 1) // cols
    sw = pad + cols * (cell + pad)
    sh = pad + 34 + rows * (lab + cell + pad)
    sheet = bytearray(sw * sh * 3)
    for i in range(sw * sh):
        sheet[3 * i:3 * i + 3] = bytes(BG)
    draw_text(sheet, sw, pad, pad, face, "GONGBOX  every screen the firmware draws, at twice 240 x 240", FG)
    for i, (name, label, px) in enumerate(have):
        cx = pad + (i % cols) * (cell + pad)
        cy = pad + 34 + (i // cols) * (lab + cell + pad)
        draw_text(sheet, sw, cx, cy, face, f"{label}   {name}.png", FG)
        for y in range(cell):
            row = px[y * cell * 3:(y + 1) * cell * 3]
            k = ((cy + lab + y) * sw + cx) * 3
            sheet[k:k + cell * 3] = row
    out = os.path.join(DIR, "screens-sheet.png")
    png(out, sw, sh, sheet)
    print(f"\n  {out}  ({sw} x {sh}, {len(have)} screens)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
