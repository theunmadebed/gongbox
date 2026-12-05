# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
#  A thin stand-in for the part of Pillow that fm1-base's tools/gen_font.py uses,
#  so the faces can be built on a Mac with nothing pip-installed. The NAMES and the
#  call signatures are Pillow's, because gen_font.py calls them; the code is this
#  project's and none of Pillow's is in it. See tools/ct_raster.c, which does the
#  rasterising this hands the glyphs to.
"""A stand-in for the few pieces of Pillow that fm1-base's tools/gen_font.py uses,
backed by ../ct_raster (CoreText). It exists so the device's faces can be built on
this Mac with nothing installed; a machine with the real Pillow will import that
instead, because this package is only on PYTHONPATH when tools/mkfont.sh puts it
there. Not a general PIL: it implements one grayscale glyph at a time.
"""
__version__ = "ct-shim"
