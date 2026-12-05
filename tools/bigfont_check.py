#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""EVERY CHARACTER FONT_D IS TOLD TO CARRY IS ACTUALLY IN IT.

  tools/bigfont_check.py

ROOT showed "BB" for B flat.

The lower-case `b` had been in gen_bigdigits.py's WANT set for a while,
added for that exact symptom. The RANGE beside it still said `FIRST, LAST =
35, 71` - '#' to 'G' - and the glyph loop walks FIRST..LAST, so `b` at 98 was
never rendered. It was wanted, and it was not there.

Then base/device/gfx.c did its job: its glyph lookup folds lower case to upper
"when the font has no lower case" (f->last < 'a'), which is correct for a
capitals-only face. FONT_D's last was 71, so `b` drew as `B`.

THE CLASS OF BUG is two statements of one fact that drifted apart, which is
why this check does not look for `b`. It reads the set the generator declares
and the face the generator produced, and asserts they agree - so the next
character somebody adds to WANT is covered without anybody remembering to
come back here.
"""
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
HDR = os.path.join(FW, "pool", "gen", "gb_bigfont.h")
GEN = os.path.join(HERE, "gen_bigdigits.py")


def wanted():
    """WANT, FIRST and LAST as the generator declares them - imported, not
    re-typed, because a copy here would be the very fault this checks for."""
    src = open(GEN).read()
    ns = {}
    env = {"min": min, "max": max, "map": map, "ord": ord, "set": set}
    for ln in src.split("\n"):
        if not (ln.startswith("WANT = ") or ln.startswith("FIRST, LAST = ")):
            continue
        #  a trailing comment is stripped at TWO SPACES then '#', because '#'
        #  is one of the characters WANT asks for and splitting on '#' alone
        #  cut the line in half inside its own string literal
        exec(ln.split("  #")[0].rstrip(), env, ns)
    if "WANT" not in ns or "FIRST" not in ns:
        raise SystemExit("bigfont_check: could not read WANT / FIRST, LAST "
                         "out of %s - has it been rewritten?" % GEN)
    return ns["WANT"], ns["FIRST"], ns["LAST"]


def face():
    """first, last and the per-glyph widths out of the generated header."""
    h = open(HDR).read()
    m = re.search(r"FONT_D = \{\s*\d+,\s*\d+,\s*(\d+),\s*(\d+),", h)
    if not m:
        raise SystemExit("bigfont_check: no FONT_D in %s - build first "
                         "(./build.sh pool --host)" % HDR)
    bw = re.search(r"FONT_D_BW\[\d+\] = \{([^}]*)\}", h)
    return int(m.group(1)), int(m.group(2)), \
        [int(x) for x in bw.group(1).split(",") if x.strip()]


def main():
    want, first_w, last_w = wanted()
    first, last, bw = face()
    print("  the generator wants %d characters, '%s'..'%s'"
          % (len(want), chr(min(map(ord, want))), chr(max(map(ord, want)))))
    print("  the face carries %d..%d (%d glyphs)" % (first, last, len(bw)))
    bad = []

    #  1. the declared range must cover the declared set. This is the one that
    #     was wrong: b was in WANT and 98 was past LAST.
    for c in sorted(want):
        if ord(c) < first_w or ord(c) > last_w:
            bad.append("%r is in WANT but outside the generator's own range "
                       "%d..%d, so no glyph is ever rendered for it"
                       % (c, first_w, last_w))

    #  2. and the face built from it must have a real glyph for each - not the
    #     one-column blank the generator leaves where a character is unwanted.
    for c in sorted(want):
        i = ord(c) - first
        if i < 0 or i >= len(bw):
            bad.append("%r is outside the FACE's range %d..%d" % (c, first, last))
        elif bw[i] <= 1:
            bad.append("%r has a %d-column glyph in the face, which is the "
                       "blank the generator leaves for a character it was not "
                       "asked for" % (c, bw[i]))

    #  3. AND THE FOLD MUST NOT APPLY. gfx.c folds lower case to upper when
    #     f->last < 'a'. Any lower case in WANT therefore needs last >= 'a',
    #     or the character is in the face and still never drawn.
    low = sorted(c for c in want if "a" <= c <= "z")
    if low and last < ord("a"):
        bad.append("the face has lower case (%s) but last is %d, under 'a' "
                   "(97) - gfx.c folds it to upper case and the glyph is "
                   "unreachable" % (", ".join(repr(c) for c in low), last))
    if low:
        print("  lower case wanted: %s; the face's last is %d, so gfx.c %s"
              % (", ".join(repr(c) for c in low), last,
                 "does NOT fold" if last >= ord("a") else "FOLDS it away"))

    for b in bad:
        print("  FAIL  " + b)
    if bad:
        return 1
    print("PASS  every character gen_bigdigits.py asks for is inside its own "
          "range and has a\n      real glyph in the face, and no lower case "
          "is folded away by gfx.c")
    return 0


if __name__ == "__main__":
    sys.exit(main())
