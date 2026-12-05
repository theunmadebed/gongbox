# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
#  A thin stand-in for the part of Pillow that fm1-base's tools/gen_font.py uses,
#  so the faces can be built on a Mac with nothing pip-installed. The NAMES and the
#  call signatures are Pillow's, because gen_font.py calls them; the code is this
#  project's and none of Pillow's is in it. See tools/ct_raster.c, which does the
#  rasterising this hands the glyphs to.
class _Img:
    def __init__(self, w, h, px=None):
        self.w, self.h = int(w), int(h)
        self.px = bytearray(self.w * self.h) if px is None else px

    def crop(self, box):
        x0, y0, x1, y1 = box
        out = bytearray()
        for y in range(y0, y1):
            out += self.px[y * self.w + x0:y * self.w + x1]
        return _Img(x1 - x0, y1 - y0, out)

    def tobytes(self):
        return bytes(self.px)


def new(mode, size, colour=0):
    if mode != "L":
        raise SystemExit("pil_shim: only mode 'L'")
    img = _Img(size[0], size[1])
    if colour:
        for i in range(len(img.px)):
            img.px[i] = colour
    return img
