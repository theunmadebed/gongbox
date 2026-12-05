#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""DOES THE PAGE TELL THE TRUTH AS SOON AS THE KEY IS
PRESSED?

The page sheet showed the reverb DECAY as 0.0s where it should read a real
time in seconds. Either the sheet or the readout was wrong.

It was the readout, and the way it was wrong is worth a check of its own,
because no expectation in the script language could have caught it.

WHAT WENT WRONG. rev_set_prog() does not switch the program: it parks it and
the render takes it a few milliseconds later, after a fade, so that a change
cannot click. rev_decay_s() read the program that was still RUNNING, so for
those few milliseconds it answered for the one being LEFT - and from Off,
that is 0.0 s. The panel draws the page ONCE, in the frame the key was
pressed in, and nothing asks for a redraw when the fade completes. So on the
unit, picking Hall from Off left "DECAY 0.0s" on the screen until the player
touched something else.

WHY `expect` COULD NOT SEE IT. `expect revdecs` reads the engine, not the
screen, and by the time any script line runs the fade has finished. A block
of those expectations was written first and PASSED with the fault put back,
which is how this file came to exist.

WHAT THIS DOES. For each reverb program: press its key, dump the frame, then
leave the page and come back - which redraws it from settled state - and dump
again. The two must be IDENTICAL. A page that needed a second look to tell
the truth is a page that lied the first time.

    python3 tools/screen_truth.py
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HOST = os.path.join(ROOT, "pool", "build", "host", "gongbox-pool_host")

#  the reverb page's five programs, by the black key that picks each
PROGRAMS = [("b0", "Off"), ("b1", "Ambience"), ("b2", "Room"),
            ("b3", "Plate"), ("b4", "Hall")]


def script_for(key, name):
    """Press the program's key, dump; leave and return, dump again.

    THE SECOND VISIT IS THE REFERENCE and not the first: coming back to a
    page draws it from whatever the instrument has settled into, which is by
    definition the truth. The first visit is the one under test.
    """
    return """wait 900
tap FX
wait 700
tapkey %s
wait 700
fbdump first.raw
tap HOME
wait 700
tap FX
wait 700
fbdump again.raw
""" % key


def run(tmp, key, name):
    sp = os.path.join(tmp, "s.txt")
    with open(sp, "w") as f:
        f.write(script_for(key, name))
    r = subprocess.run([HOST, sp, tmp], capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit("screen_truth: the simulator failed on %s" % name)
    a = open(os.path.join(tmp, "first.raw"), "rb").read()
    b = open(os.path.join(tmp, "again.raw"), "rb").read()
    return a, b


def main():
    if not os.path.exists(HOST):
        print("screen_truth: build the host app first (./build.sh pool --host)")
        return 1
    fails = []
    print("THE SCREEN TELLS THE TRUTH AT ONCE, not on the second look")
    print("  the reverb page, after each program key\n")
    for key, name in PROGRAMS:
        tmp = tempfile.mkdtemp(prefix="gb_truth_")
        a, b = run(tmp, key, name)
        if a == b:
            print("    %-10s the frame on the key press is the settled one"
                  % name)
            continue
        #  SAY HOW MUCH differs, because "they differ" is not actionable: a
        #  handful of pixels is a dial's arc, thousands is a number.
        n = sum(1 for i in range(0, len(a), 2) if a[i:i + 2] != b[i:i + 2])
        print("    %-10s %d pixels differ  WRONG" % (name, n))
        fails.append("%s: the page drawn on the key press is not the page "
                     "drawn once it has settled - %d pixels differ"
                     % (name, n))

    print()
    for f in fails:
        print("  FAIL  " + f)
    if fails:
        print("\n  A page that needs a second look to tell the truth is a")
        print("  page that lied the first time. The player presses the key")
        print("  once and does not come back to check.")
        return 1
    print("PASS  every reverb program's page is the same on the key press\n"
          "      as it is after the program has settled, so the numbers on\n"
          "      it are the ones the player just asked for")
    return 0


if __name__ == "__main__":
    sys.exit(main())
