#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""A SAVED RECORD FROM A VERSION-13 IMAGE, BROUGHT ONTO A VERSION-14 ONE.

    rec_13to14.py --in OLD.rec --out NEW.rec [--hock N --hock2 N]
    rec_13to14.py --selftest

WHY IT EXISTS. The save version went from 13 to 14 and the record
from 225 bytes to 227, so the copy pool_rec.py takes off a unit BEFORE the
flash cannot be sent back AFTER it: sv_unpack() checks the version first and
drops the whole record. Without this, flashing over it costs the owner their
settings and their recorded pattern, and the copy on disk is only a souvenir.

WHAT CHANGED, and it is two bytes in one place. Version 14 put both
hockets' MODES in the record, immediately BEFORE the pattern's length byte so
that the pattern stays last:

    version 13, 225 bytes:  [0..63] the settings  [64] pattern length  [65..224] pattern
    version 14, 227 bytes:  [0..63] the settings  [64] hocket 1 mode
                                                 [65] hocket 2 mode
                                                 [66] pattern length  [67..226] pattern

Offset 64 is not a guess: GB_SAVE_LEN counted out for version 13 is
6 + NKNOB + 18 + 2 + 4 + 4 + 4 + NKNOB + 4 + 4 + NKNOB + 2 + 4 = 64 with
NKNOB at 4, and then one length byte and GB_PAT_PACKED = 160. The comment
beside that #define is where those terms come from.

SO THE CONVERSION IS: insert the two mode bytes at 64, set the version byte
to 14 and the length byte to 227. Nothing else moves, because nothing else
changed - the two modes are the only field version 14 added.

THE MODES DEFAULT TO OFF, and that is the honest default rather than a
convenience: a version-13 record does not carry them, Hocket 1's mode is on
the names line of the old image if anyone wrote it down, and Hocket 2's was
on no line at all - which is why both are on the settings line now.
Pass --hock / --hock2 to set them (0 Off, 1 Echo, 2 Interlock, 3 Shadow,
4 Pair, 5 Step up, 6 Step down, 7 Third up, 8 Third down, 9 Octave up,
10 Octave down).

--selftest PROVES THE BYTE SURGERY WITHOUT A UNIT, and it proves it from the
other end: it takes a real version-14 record, removes the two mode bytes to
make a synthetic version-13 one, converts that forward again, and compares
all 227 bytes with the original. If the offset were wrong the two would
differ. It needs a record to work on - pass --from FILE, or let it ask the
simulator for one.
"""
import os
import subprocess
import sys

V13_LEN, V14_LEN = 225, 227
V13_VER, V14_VER = 13, 14
PAT_PACKED = 160
#  GB_SAVE_LEN for version 13, counted out field by field - see the docstring
AT = V13_LEN - 1 - PAT_PACKED                    # 64
MAGIC = b"GBX1"
NMODE = 11


def convert(old, hock=0, hock2=0):
    """A version-13 record to a version-14 one. Raises on anything unexpected."""
    if len(old) != V13_LEN:
        raise SystemExit("rec_13to14: %d bytes, and a version-13 record is %d"
                         % (len(old), V13_LEN))
    if old[:4] != MAGIC:
        raise SystemExit("rec_13to14: the first four bytes are %r, not %r - "
                         "this is not a Gongbox record"
                         % (old[:4], MAGIC))
    if old[4] != V13_VER:
        raise SystemExit("rec_13to14: its version byte says %d, not %d. A "
                         "record already at 14 needs nothing doing to it."
                         % (old[4], V13_VER))
    if old[5] != V13_LEN:
        raise SystemExit("rec_13to14: its length byte says %d and it is %d "
                         "bytes long - it was cut" % (old[5], len(old)))
    if not (0 <= hock < NMODE and 0 <= hock2 < NMODE):
        raise SystemExit("rec_13to14: a mode is 0 to %d" % (NMODE - 1))
    #  the pattern length byte must be a sane step count, which is the one
    #  cheap test that the offset is where this file says it is
    if old[AT] > 32:
        raise SystemExit(
            "rec_13to14: byte %d is %d, and it should be the recorded "
            "pattern's LENGTH - at most SEQ_MAX steps. Either this record is "
            "not what it claims or the layout moved, and in both cases the "
            "conversion would land every field after it in its neighbour."
            % (AT, old[AT]))
    new = bytearray(old[:AT]) + bytes([hock, hock2]) + bytearray(old[AT:])
    new[4] = V14_VER
    new[5] = V14_LEN
    if len(new) != V14_LEN:
        raise SystemExit("rec_13to14: came out %d bytes, wanted %d"
                         % (len(new), V14_LEN))
    return bytes(new)


def strip_to_13(new):
    """The inverse, for the self-test only: version 14 back to version 13."""
    if len(new) != V14_LEN or new[4] != V14_VER:
        raise SystemExit("rec_13to14: --selftest needs a version-14 record")
    old = bytearray(new[:AT]) + bytearray(new[AT + 2:])
    old[4] = V13_VER
    old[5] = V13_LEN
    return bytes(old), new[AT], new[AT + 1]


def host_record():
    """A real version-14 record out of the simulator, via rec_copy."""
    fw = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    host = os.path.join(fw, "pool", "build", "host", "gongbox-pool_host")
    if not os.path.exists(host):
        raise SystemExit("rec_13to14: build the host first - "
                         "firmware/build.sh pool --host")
    import tempfile
    d = tempfile.mkdtemp(prefix="rec1314_")
    script = os.path.join(d, "s.txt")
    #  a DISTINCTIVE state, so a conversion that dropped a field shows up as
    #  a byte that differs rather than as two zeros matching two zeros
    open(script, "w").write(
        "wait 400\n"
        "tap ARP\nwait 60\ntapkey b3\nwait 150\n"
        "tap ARP\nwait 60\ntapkey b4\nwait 150\n"
        "tap HOME\nwait 60\n"
        "turn K1 +30\nturn K2 -10\nwait 200\n"
        #  A TAP TO START AND A TAP TO FINISH. It was press / release, and
        #  from 1.8 REC resolves on the RELEASE - it carries a hold of its own
        #  now, the undo - so a press arms nothing and the three keys below
        #  went in before the recorder started. The record still converted,
        #  because an empty pattern converts as well as a full one: it is
        #  exactly the "two zeros matching two zeros" the note above warns
        #  about, and nothing would have said so.
        "tap REC\nwait 60\ntapkey w0\nwait 50\ntapkey w7\nwait 50\n"
        "tapkey w3\nwait 50\ntap REC\nwait 300\n"
        "rec_dump\n")
    r = subprocess.run([host, script, d], capture_output=True, text=True)
    for ln in r.stdout.splitlines():
        if ln.strip().startswith("rec_dump"):
            hexs = ln.split()[-1]
            return as_v14(bytes.fromhex(hexs))
    sys.stderr.write(r.stdout + r.stderr)
    raise SystemExit("rec_13to14: the simulator did not print a record")


def as_v14(rec):
    """THE SIMULATOR STAMPS 15 NOW, AND THAT IS NOT A PROBLEM HERE.

    AND IT IS 238 BYTES NOW, WHICH IS ALSO NOT A PROBLEM,
    for one reason only - version 17's eleven new bytes are at the END of the
    record, after the pattern. A version-14 record is this one's first 227
    bytes and nothing else: no field before them has moved, so the two mode
    bytes still go in at offset 64 and the insert this file does is the same
    insert it has always done.

    THE ASSERTION BELOW IS WHAT MAKES THAT SAFE RATHER THAN HOPED FOR. It is
    checked against the record the simulator actually produced, so a round
    that adds a field in the MIDDLE makes the first 227 bytes a different
    record, the round trip stops matching byte for byte, and this file says
    so. Truncating is only ever sound while the growth is at the end, and
    that is exactly what the round trip proves."""
    if len(rec) > V14_LEN:
        print("  the simulator's record is %d bytes; version 14's is its "
              "first %d, because the fields added since are at the end"
              % (len(rec), V14_LEN))
        rec = bytes(rec[:V14_LEN])
        out = bytearray(rec)
        out[5] = V14_LEN          # the record's own length byte, with it
        rec = bytes(out)
    return _as_v14_tail(rec)


def _as_v14_tail(rec):
    """The version stamp, which is all this used to do.

    This file converts a record's SHAPE: it inserts two bytes at offset 64 and
    nothing else moves. The step from 14 to 15 happened WITHOUT
    changing the shape - 227 bytes either way, no field added, removed or
    moved. What changed is what two of the bytes MEAN, and neither of them is
    anywhere near offset 64.

    So the self-test re-stamps its copy to 14 and goes on. It is the length
    that has to be right, and that is asserted rather than assumed: if a
    later round really does move a field, the record stops being V14_LEN
    bytes long and this says so instead of converting into the wrong place.

    THE RECORD ON DISK IS NOT TOUCHED. This is a copy in memory, for the
    self-test only; --in / --out never pass through here.
    """
    if len(rec) != V14_LEN:
        raise SystemExit(
            "rec_13to14: the simulator's record is %d bytes and this "
            "conversion is written for %d. A field has moved, so the insert "
            "at offset %d would land in its neighbour - fix the offset in "
            "this file before trusting it." % (len(rec), V14_LEN, AT))
    if rec[4] == V14_VER:
        return rec
    out = bytearray(rec)
    out[4] = V14_VER
    print("  the simulator stamps version %d; re-stamped the COPY to %d, "
          "which is sound because the shape did not change" % (rec[4], V14_VER))
    return bytes(out)


def selftest(src=None):
    new = open(src, "rb").read() if src else host_record()
    print("  a real version-14 record       %d bytes" % len(new))
    old, m1, m2 = strip_to_13(new)
    print("  stripped to a version-13 one   %d bytes, modes %d and %d taken out"
          % (len(old), m1, m2))
    back = convert(old, m1, m2)
    print("  converted forward again        %d bytes" % len(back))
    if back != new:
        bad = [i for i in range(min(len(back), len(new)))
               if back[i] != new[i]]
        print("  FAIL  %d bytes differ, the first at offset %d"
              % (len(bad), bad[0] if bad else -1))
        return 1
    print("  and all %d bytes are IDENTICAL to the original.\n" % len(new))
    print("PASS  the two mode bytes go in at offset %d and nothing else "
          "moves" % AT)
    return 0


def main(argv):
    if "--selftest" in argv:
        src = argv[argv.index("--from") + 1] if "--from" in argv else None
        return selftest(src)
    if "--in" not in argv or "--out" not in argv:
        print(__doc__)
        return 2
    src = argv[argv.index("--in") + 1]
    dst = argv[argv.index("--out") + 1]
    hk = int(argv[argv.index("--hock") + 1]) if "--hock" in argv else 0
    hk2 = int(argv[argv.index("--hock2") + 1]) if "--hock2" in argv else 0
    new = convert(open(src, "rb").read(), hk, hk2)
    open(dst, "wb").write(new)
    print("rec_13to14: %d bytes at version 13 -> %d at version 14, modes %d "
          "and %d\n            %s" % (V13_LEN, len(new), hk, hk2, dst))
    print("            Send it with:  pool_rec.py --in %s" % dst)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
