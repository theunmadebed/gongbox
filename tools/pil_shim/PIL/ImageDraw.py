# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
#  A thin stand-in for the part of Pillow that fm1-base's tools/gen_font.py uses,
#  so the faces can be built on a Mac with nothing pip-installed. The NAMES and the
#  call signatures are Pillow's, because gen_font.py calls them; the code is this
#  project's and none of Pillow's is in it. See tools/ct_raster.c, which does the
#  rasterising this hands the glyphs to.
class _Draw:
    def __init__(self, img):
        self.img = img

    def text(self, xy, ch, font=None, fill=255, features=None):
        """one glyph, as ct_raster drew it: pen at font.pad, baseline at font.ascent"""
        x, y = int(xy[0]) - font.pad, int(xy[1])
        adv, bw, px = font._g(ch)
        img = self.img
        for row in range(font.height):
            dy = y + row
            if not 0 <= dy < img.h:
                continue
            for col in range(bw):
                dx = x + col
                v = px[row * bw + col]
                if v and 0 <= dx < img.w:
                    img.px[dy * img.w + dx] = v if fill == 255 else v * fill // 255


def Draw(img):
    return _Draw(img)
