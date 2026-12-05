#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""Build fm1-base's six faces from a face set of our own, without touching the platform.

fm1-base's tools/gen_font.py keeps its sets in a dict in the file (terminus, barlow). This
sets gen_font's SIZES to another one and calls its own main(), so the header comes out in
exactly the same format and the byte counts are comparable face by face.

  tools/gen_font_set.py SET OUT.h     SET: barlow | archivo
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = os.path.join(os.path.dirname(HERE), "base")
sys.path.insert(0, os.path.join(BASE, "tools"))
sys.path.insert(0, os.path.join(HERE, "pil_shim"))

import gen_font as gf                                   # noqa: E402

from pathlib import Path                             # noqa: E402

gf.FONTDIRS = [Path(os.path.dirname(HERE)) / "app" / "fonts"]

#  Archivo is one variable font (Google Fonts ships no statics), so each face asks for its
#  weight on the wght axis and leaves wdth at 100, which is the width the mock-ups were
#  drawn at. The weights match Barlow's roles: Medium 500, SemiBold 600, Bold 700.
SETS = {
    "barlow": gf.FONTSETS["barlow"],
    "archivo": [("T", "Archivo.ttf@wght=600,wdth=100", 10, 1, False, 32, 95),
                ("XS", "Archivo.ttf@wght=600,wdth=100", 12, 1, False, 32, 126),
                ("S", "Archivo.ttf@wght=500,wdth=100", 15, 1, False, 32, 126),
                ("B", "Archivo.ttf@wght=700,wdth=100", 15, 1, False, 32, 126),
                ("M", "Archivo.ttf@wght=600,wdth=100", 23, 1, False, 32, 95),
                ("L", "Archivo.ttf@wght=700,wdth=100", 31, 1, False, 32, 95)],
    #  Archivo narrowed on its own width axis to 80, which is about where Barlow Semi
    #  Condensed sits. The mock-ups' family, at a width the four-across knob row can take.
    "archivo80": [("T", "Archivo.ttf@wght=600,wdth=80", 10, 1, False, 32, 95),
                  ("XS", "Archivo.ttf@wght=600,wdth=80", 12, 1, False, 32, 126),
                  ("S", "Archivo.ttf@wght=500,wdth=80", 15, 1, False, 32, 126),
                  ("B", "Archivo.ttf@wght=700,wdth=80", 15, 1, False, 32, 126),
                  ("M", "Archivo.ttf@wght=600,wdth=80", 23, 1, False, 32, 95),
                  ("L", "Archivo.ttf@wght=700,wdth=80", 31, 1, False, 32, 95)],
    #  THE DEVICE'S FACE. Archivo was wanted a touch narrower than 80, around 75,
    #  so KEYTRACK has a gap either side. At 12 px the advances are whole pixels, so
    #  narrowing buys less than it looks: KEYTRACK is 55 px at wdth 80, 54 at 75 (half a
    #  pixel each side of its 55 px cell, which is not a gap) and 49 at 70, which is
    #  three pixels each side - better than Barlow Semi Condensed's two. So 70.
    "archivo70": [("T", "Archivo.ttf@wght=600,wdth=70", 10, 1, False, 32, 95),
                  ("XS", "Archivo.ttf@wght=600,wdth=70", 12, 1, False, 32, 126),
                  ("S", "Archivo.ttf@wght=500,wdth=70", 15, 1, False, 32, 126),
                  ("B", "Archivo.ttf@wght=700,wdth=70", 15, 1, False, 32, 126),
                  ("M", "Archivo.ttf@wght=600,wdth=70", 23, 1, False, 32, 95),
                  ("L", "Archivo.ttf@wght=700,wdth=70", 31, 1, False, 32, 95)],
}

if __name__ == "__main__":
    which, out = sys.argv[1], sys.argv[2]
    gf.SIZES = SETS[which]
    gf.FONTSET = which          # so the header says which set it is
    gf.main(out)
