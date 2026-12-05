#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""Width of a string in each built face, straight out of the generated header,
so a layout can be checked without running anything.  tools/text_w.py STRING..."""
import re, sys, os

#  Gongbox's own set (Archivo, narrowed), not the platform's Barlow, which is what
#  app/build/gen/felucca_font.h holds and what this script used to measure by default.
#  GB_FONT_H overrides it; the platform's is the fallback if ours has not been built.
_R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
H = os.environ.get("GB_FONT_H") or next(
    (p for p in (os.path.join(_R, "app", "felucca_font.h"),
                 os.path.join(_R, "app", "build", "gen", "felucca_font.h")) if os.path.exists(p)),
    os.path.join(_R, "app", "felucca_font.h"))
src = open(H).read()
FACES = {}
for name in ("T", "XS", "S", "B", "M", "L"):
    adv = re.search(r"FONT_%s_ADV\[\d+\] = \{([^}]*)\}" % name, src).group(1)
    d = re.search(r"felucca_font_t FONT_%s = \{ (\d+), (\d+), (\d+), (\d+)," % name, src)
    FACES[name] = ([int(x) for x in adv.split(",")], int(d.group(1)), int(d.group(3)))


def width(face, s):
    adv, h, first = FACES[face]
    w = 0
    for ch in s:
        c = ord(ch)
        if c >= first + len(adv):
            c = ord("?")
        if ch.islower() and first + len(adv) <= ord("a"):
            c = ord(ch.upper())
        w += adv[c - first]
    return w


if __name__ == "__main__":
    print(f"{'string':<22}" + "".join(f"{n:>7}" for n in FACES))
    for n in FACES:
        pass
    for s in sys.argv[1:]:
        print(f"{s:<22}" + "".join(f"{width(n, s):>7}" for n in FACES))
    print("\nface heights: " + "  ".join(f"{n}={FACES[n][1]}" for n in FACES))
