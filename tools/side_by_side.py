#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""Two of the host simulator's raw screens (fbdump: 240 x 240 RGB565, high byte first),
scaled and set side by side in one PNG, so a choice of text size can be judged at a glance.

  tools/side_by_side.py OUT.png SCALE A.raw B.raw [...]
"""
import struct, sys, zlib

W = H = 240


def read565(path):
    b = open(path, "rb").read()
    if b[:4] == b"\x89PNG" or len(b) != W * H * 2:
        raise SystemExit(f"{path}: wants a raw fbdump, 240 x 240 RGB565 "
                         f"({W * H * 2} bytes), not {len(b)}")
    out = bytearray()
    for i in range(W * H):
        v = (b[2 * i] << 8) | b[2 * i + 1]
        r, g, bl = (v >> 11) & 31, (v >> 5) & 63, v & 31
        out += bytes((r * 255 // 31, g * 255 // 63, bl * 255 // 31))
    return out


def main(out, scale, paths):
    gap = 16
    tw = len(paths) * W * scale + (len(paths) - 1) * gap
    th = H * scale
    rows = []
    for y in range(th):
        row = bytearray(b"\x20\x14\x12" * tw)          # a neutral ground between the two
        sy = y // scale
        for i, px in enumerate(paths):
            x0 = i * (W * scale + gap)
            for x in range(W * scale):
                sx = x // scale
                o = (sy * W + sx) * 3
                row[(x0 + x) * 3:(x0 + x) * 3 + 3] = px[o:o + 3]
        rows.append(bytes(row))
    raw = b"".join(b"\x00" + r for r in rows)

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", tw, th, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 9))
           + chunk(b"IEND", b""))
    open(out, "wb").write(png)
    print(f"{out}  {tw} x {th}")


if __name__ == "__main__":
    main(sys.argv[1], int(sys.argv[2]), [read565(p) for p in sys.argv[3:]])
