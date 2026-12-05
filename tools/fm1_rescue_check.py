#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""Can felucca-bsp's fm1_rescue put this .fwsc back? Reads the package and says so.

  tools/fm1_rescue_check.py rescue/FM-1.fwsc

WHAT THIS FOUND. Both felucca-bsp's tools/fm1_rescue.sh and
tools/fm1_rescue.py pin the SHA-256 of M-VAVE's **V15** package and refuse any other
file, and M-VAVE now serves **V16** from the same URL. Replacing the hash is not enough:
V15's flash entry is 0x93000 bytes and V16's is 0xA9000, 88 KB more, and the rescue's
whole write policy is that range - it writes only sectors in [0x4000, 0x93000), and the
loader it uploads refuses any sector outside it. Fed V16 it would write the first
602 KB of a 692 KB image and leave a stock that does not boot. So fm1_rescue needs a
genuine V15 package, which is what its pinned hash is for.

None of that touches the ordinary way back to stock, which is fm1_install.py over
USB-MIDI and is happy with V16 (is_stock accepts FM-1_0 and two digits). fm1_rescue is
only for a unit that will not boot at all.

One more thing worth knowing: V16's image reaches flash 0xA9000, and fm1-base firmwares
keep their saved objects from 0x97000 up (plat.h PLAT_DATA_LO). Installing V16 therefore
overwrites anything an open firmware stored between 0x93000 and 0xA9000. Gongbox's panel
object at 0xDC000 is well clear of it.
"""
import importlib.util
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(os.path.dirname(HERE), "base", "bsp", "tools", "fm1_rescue.py")
INST = os.path.join(os.path.dirname(HERE), "base", "tools", "fm1_install.py")

V15_SHA256 = "db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a"
V16_SHA256 = "d017fb65e70aca97ee29d944470c3515a74581df5c0576bf70de917c7b2b61d5"


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def main(path):
    import hashlib
    raw = open(path, "rb").read()
    r, inst = load(TOOL, "fm1_rescue"), load(INST, "fm1_install")
    sha = hashlib.sha256(raw).hexdigest()
    ident = inst.product_of(raw)
    known = {V15_SHA256: "M-VAVE stock V15", V16_SHA256: "M-VAVE stock V16"}.get(sha, "not a package this file knows")
    print(f"{os.path.basename(path)}  {len(raw)} bytes")
    print(f"  sha256    {sha}")
    print(f"            {known}")
    print(f"  identity  {ident}   (fm1_install.is_stock: {inst.is_stock(ident)})")
    try:
        image = r.package_flash_image(raw)
    except Exception as e:
        print(f"  flash     cannot read it: {e}")
        return 1
    print(f"  flash     0x{len(image):X} bytes = {len(image) // 1024} KB")
    print(f"  rescue    needs exactly 0x{r.APP_END:X}", end="  ")
    if len(image) == r.APP_END and sha == r.STOCK_SHA256:
        print("-> fm1_rescue can use this file")
    elif len(image) != r.APP_END:
        print(f"-> NO: this image is 0x{len(image) - r.APP_END:X} bytes over, and the rescue's\n"
              "            loader refuses every sector past 0x93000. A hash change would not help.")
    else:
        print("-> the size is right but the hash is not the one it pins")
    print(f"  installer fm1_install.py: {'yes' if inst.is_stock(ident) else 'no'} "
          "(the ordinary way back, over USB-MIDI)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else
                  os.path.join(os.path.dirname(HERE), "rescue", "FM-1.fwsc")))
