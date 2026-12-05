#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""The pool app's three announce lines, read off the unit over USB-MIDI.

    python3 tools/pool_say.py              all three lines
    python3 tools/pool_say.py --readings   the first line only
    python3 tools/pool_say.py --names      the second line only
    python3 tools/pool_say.py --setts      the third line only
    python3 tools/pool_say.py --count      and how long each one came out

WHICH BUILD IS THIS? Line 3 starts with it: BUILD <name> <commit>, the name
build.sh was given and the commit it was built from, with a "+" on the commit
if the tree had uncommitted changes. Before the stamp existed,
no image carried one and a unit could only be identified by behaviour.
The same stamp is on the Load page (tap FX).

WHY THERE ARE THREE. fm1-base's announce channel carries ANN_MAX = 240
characters in one SAY and cuts a longer one at a word (device/announce.c),
and the decision was to leave that limit where it is. The
readings alone reach about 238, so the NAMES - voice, wave, scale, layout,
root, rate, hocket mode - never arrived at all: the line stopped at
"WIDTH" every time, and the only way to tell which wave was selected was to
divide COST by PART. So they have a line of their own, asked for separately.

    line 1   F0 7D 53 52 03 F7     the screen reader's own WHERE (base/)
    line 2   F0 7D 47 42 01 F7     the APP's channel, "GB" op 1 (pool/app.c
                                   app_sysex) - nothing under base/ changed
    line 3   F0 7D 47 42 02 F7     the same channel, op 2: the build stamp and
                                   the settings that are numbers. Once
                                   the stamp took the names line to 239 of the
                                   240 at its widest, which is not a margin,
                                   so the numbers moved here

Both answers come back as an ordinary SAY on the reader's channel,
F0 7D 53 52 10 <flags> <text> F7, each inside the 240.

Needs mido with python-rtmidi - the same venv as tools/fm1_install.py.
"""
import sys
import time

import mido

SR = [0x7D, 0x53, 0x52]                 # the screen reader's channel (fm1-base)
GB = [0x7D, 0x47, 0x42]                 # the pool app's own (pool/app.c)
HELLO, WHERE, SAY = 1, 3, 16
GB_NAMES, GB_SETTS, GB_KNOBS = 1, 2, 3
#  GB_KNOBS carries the four Main knobs, HUMAN, OCTAVE
#  and WIDTH used to trail the readings line, and once the counters reached six
#  digits the line hit its 240-character cap and OCTAVE and WIDTH fell off the
#  end of it. They have a line of their own now.


def open_fm1():
    outs = [n for n in mido.get_output_names() if "FM-1" in n]
    ins = [n for n in mido.get_input_names() if "FM-1" in n]
    if not outs or not ins:
        raise SystemExit("pool_say: no FM-1 on USB-MIDI")
    return mido.open_output(outs[0]), mido.open_input(ins[0])


def ask(out, inp, head, op, secs=1.5):
    """Send one request and return the text of the next SAY, or None."""
    for m in inp.iter_pending():                      # anything stale, gone
        pass
    out.send(mido.Message("sysex", data=head + [op]))
    t = time.time()
    while time.time() - t < secs:
        for m in inp.iter_pending():
            if m.type != "sysex" or list(m.data[:3]) != SR:
                continue
            if len(m.data) > 4 and m.data[3] == SAY:
                return bytes(m.data[5:]).decode("latin1", "replace")
        time.sleep(0.01)
    return None


def main(argv):
    only = [a for a in argv
            if a in ("--readings", "--names", "--setts", "--knobs")]
    want_r = not only or "--readings" in only
    want_n = not only or "--names" in only
    want_s = not only or "--setts" in only
    want_k = not only or "--knobs" in only
    count = "--count" in argv
    out, inp = open_fm1()
    #  HELLO first: the reader is off until something says hello, and a SAY
    #  goes nowhere while it is off (announce.c ann_say checks ann.on).
    out.send(mido.Message("sysex", data=SR + [HELLO, 1]))
    time.sleep(0.25)
    for m in inp.iter_pending():
        pass
    rc = 0
    for want, head, op, label in ((want_r, SR, WHERE, "readings"),
                                  (want_n, GB, GB_NAMES, "names"),
                                  (want_s, GB, GB_SETTS, "build+settings"),
                                  (want_k, GB, GB_KNOBS, "knobs")):
        if not want:
            continue
        s = ask(out, inp, head, op)
        if s is None:
            print("%s: no answer" % label)
            rc = 1
            continue
        print("%s: %s" % (label, s))
        if count:
            cut = " (at the 240 - something was cut)" if len(s) >= 238 else ""
            print("  %d characters of the 240%s" % (len(s), cut))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
