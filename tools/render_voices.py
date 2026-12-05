#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""What the device will sound like: one short phrase through every voice and wave the
sound menu offers, at PARTIALS 4 and at 8.

Forty-eight files, rendered by the host simulator - which is the device's own build of
the engine (single precision, fm1-base's maths, 1024-point tables, the chip's sample
rate), driven through the panel exactly as a hand would drive it: hold ENV, press a
black key. Nothing here reaches into the engine behind the firmware's back.

    <voice>-<wave>-<partials>.wav     e.g. gong-twosine-8.wav

The phrase is four strikes 300 ms apart on keys 3, 6, 10 and 15, then the tail. Strikes
are placed with `key down` / `key up` and counted waits, never `tapkey`, which moves the
simulator's clock 90 ms of its own.

    python3 tools/render_voices.py [OUTDIR]    default: ../renders/fw-0.1-voices
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.path.join(HERE, "app", "build", "host", "gongbox_host")
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(HERE), "renders", "fw-0.1-voices")

VOICES = [("gong", 0), ("celesta", 1), ("tine", 2)]
WAVES = [("sine", 3), ("triangle", 4), ("halfsine", 5), ("foldedsine", 6),
         ("metal", 7), ("bottle", 8), ("twosine", 9), ("onerate", 10)]
PARTIALS = [("8", 4), ("4", 3)]          # the GLOBAL page's black keys
KEYS = [3, 6, 10, 15]
GAP_MS, TAIL_MS, KEY_MS = 300, 2600, 2


def pick(page_btn, black_key):
    return [f"press {page_btn}", f"tapkey b{black_key}", f"release {page_btn}", "wait 40"]


def phrase(name):
    out = [f"wav {name}.wav"]
    clock = 0
    for i, k in enumerate(KEYS):
        at = i * GAP_MS
        if at > clock:
            out.append(f"wait {at - clock}")
            clock = at
        out += [f"key w{k} down", f"key w{k} up"]
        clock += 2 * KEY_MS
    out += [f"wait {TAIL_MS}", "wavstop", "wait 4000"]   # silence before the next one
    return out


def main():
    if not os.path.exists(HOST):
        raise SystemExit(f"render_voices: build the host first (./build.sh --host): {HOST}")
    os.makedirs(OUT, exist_ok=True)
    s = ["master 4096", "wait 600"]
    names = []
    for pname, pkey in PARTIALS:
        s += pick("GLO", pkey)
        for vname, vkey in VOICES:
            s += pick("ENV", vkey)
            for wname, wkey in WAVES:
                s += pick("ENV", wkey)
                n = f"{vname}-{wname}-{pname}"
                s += phrase(n)
                names.append(n)
    script = os.path.join(OUT, ".voices.txt")
    open(script, "w").write("\n".join(s) + "\n")
    r = subprocess.run([HOST, ".voices.txt", "."], cwd=OUT, capture_output=True, text=True)
    sys.stdout.write(r.stdout[-400:] + r.stderr[-400:])
    if r.returncode:
        raise SystemExit("render_voices: the simulator failed")
    os.unlink(script)
    missing = [n for n in names if not os.path.exists(os.path.join(OUT, n + ".wav"))]
    if missing:
        raise SystemExit(f"render_voices: {len(missing)} missing, e.g. {missing[:3]}")
    total = sum(os.path.getsize(os.path.join(OUT, n + ".wav")) for n in names)
    print(f"\n  {len(names)} files, {total / 1e6:.1f} MB, in {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
