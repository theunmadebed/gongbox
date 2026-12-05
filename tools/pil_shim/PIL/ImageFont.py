# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
#  A thin stand-in for the part of Pillow that fm1-base's tools/gen_font.py uses,
#  so the faces can be built on a Mac with nothing pip-installed. The NAMES and the
#  call signatures are Pillow's, because gen_font.py calls them; the code is this
#  project's and none of Pillow's is in it. See tools/ct_raster.c, which does the
#  rasterising this hands the glyphs to.
import os, struct, subprocess, sys

PAD = 2                      # gen_font.py's FONT_PAD; the pen sits this far in
RASTER = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))), "ct_raster")


class _Font:
    def __init__(self, path, px):
        self.path, self.px, self.pad = str(path), int(px), PAD
        self.first, self.last = 32, 126
        self.vars = ""                       # a variable font's axes: "wght=600,wdth=100"
        if not os.path.exists(RASTER):
            raise SystemExit(f"pil_shim: {RASTER} is not built (../build.sh builds it)")
        self._raster()

    def _raster(self):
        cmd = [RASTER, self.path, str(self.px), str(self.first), str(self.last), str(self.pad)]
        if self.vars:
            cmd.append(self.vars)
        blob = subprocess.run(cmd, capture_output=True, check=True).stdout
        magic, asc, desc, f0, f1, h = struct.unpack_from("<6i", blob, 0)
        if magic != 0x31525443:
            raise SystemExit("pil_shim: ct_raster wrote something else")
        self.ascent, self.descent, self.height = asc, desc, h
        self.glyphs = {}
        o = 24
        for c in range(f0, f1 + 1):
            adv, bw = struct.unpack_from("<2i", blob, o)
            o += 8
            self.glyphs[c] = (adv, bw, blob[o:o + bw * h])
            o += bw * h

    def _g(self, ch):
        return self.glyphs.get(ord(ch), self.glyphs[ord(" ")])

    def getmetrics(self):
        return (self.ascent, self.descent)

    def getlength(self, text, features=None):
        return float(sum(self._g(c)[0] for c in text))

    def getbbox(self, text, features=None):
        """only [1], the top of the inked area, is used by gen_font.py"""
        top, bot, x = self.height, 0, 0
        for c in text:
            adv, bw, px = self._g(c)
            for y in range(self.height):
                row = px[y * bw:(y + 1) * bw]
                if any(row):
                    if y < top:
                        top = y
                    if y > bot:
                        bot = y
            x += adv
        if top > bot:
            top, bot = 0, 0
        return (0, top, x, bot + 1)

    def get_variation_axes(self):
        """[{name, minimum, default, maximum}] with the axis TAG as the name, which is
        what gen_font.py matches an "@wght=600" against (it keys on name.lower()[:4])."""
        out = []
        for line in subprocess.run([RASTER, self.path, "--axes"],
                                   capture_output=True, check=True).stdout.decode().split("\n"):
            f = line.split()
            if len(f) == 4:
                out.append({"name": f[0], "minimum": float(f[1]),
                            "default": float(f[2]), "maximum": float(f[3])})
        return out

    def set_variation_by_axes(self, values):
        axes = self.get_variation_axes()
        self.vars = ",".join(f"{a['name']}={v}" for a, v in zip(axes, values))
        self._raster()


def truetype(path, px):
    return _Font(path, px)
