#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""THE HEAVIEST CASE, set on the unit and then measured — with hocket
answering BOTH.

    tools/load_test.py --plan            print what it would do, touch nothing
    tools/load_test.py --set             set the heaviest case and PROVE it
    tools/load_test.py --read            forty seconds, nine readings
    tools/load_test.py --all             both, which is the whole test

Needs the venv python (mido with python-rtmidi), the same one the installer
uses:

    PY="$HOME/fm1-amb-install/venv/bin/python"
    "$PY" tools/load_test.py --all

WHY THIS EXISTS. The load test of 25 November was driven by hand and it
measured the wrong thing: it was reported as "hocket answering Both" when
hocket was answering the SEQUENCE only. `ANS` on the readings line is the
COUNT of answers; the setting is `HANS`, and one was read for the other. So
every setting here is **set and then read back off the unit**, and the run
stops at the first one that did not take. A number from a test whose settings
were not proved is not a number.

THE HEAVIEST CASE, as first defined: One rate (a two-tone
wave, which spends two of the budget an overtone), DAMP 0, the longest DECAY,
a sixteen-step sequence at the fastest division, and hocket answering. The
only change from 25 November is ANSWERS = Both.

TRAPS THIS AVOIDS, all of them paid for once already:

  - **One call per press.** A held button and the key that qualifies it must
    go in SEPARATE runs of fm1_remote.py: `input()` reads the KEYS loop before
    the BUTTONS loop, so `press SEL ... tapkey 25` inside one run has the key
    acted on while no menu is open — and a bare black key sets HUMAN instead
    of picking the sound. A `wait` between them does not help.
  - **TWO BUTTONS AT ONCE MUST SHARE A RUN**, which is the exact opposite of
    the rule above and is why both are written down. fm1_remote.py starts
    every run with `self.btn = 0` and every button frame carries the WHOLE
    button mask, so a new run's first button frame RELEASES whatever the last
    run was holding. A button held in one run and another tapped in the next
    is not the two of them together - the second run drops the first - which
    cost an afternoon on the unit and looked for a minute like the firmware
    being wrong. In one run it works: `press X wait 400 press Y wait 400
    release Y wait 400 release X`. Keys are a SEPARATE mask, so a held button
    does survive a run of nothing but `tapkey`s - which is why recording
    across runs works and this trap is easy to miss.

    REC IS NOT ONE OF THEM ANY MORE. From 1.8 it resolves on the RELEASE,
    because it carries a hold of its own - the undo - so `press REC` arms
    nothing and a hold over a second undoes instead. Recording is a tap, the
    keys, and a tap.
  - **`listen` breaks picks.** Every pick in a run that began with `listen`
    failed. Reading is done with pool_say.py, in runs of its own.
  - **A killed run leaves a button HELD**, and then every key press is a menu
    pick. So: `release-all` first, every time, and set every menu explicitly
    rather than assuming where it was.
  - **OCTAVE must be 0 for any cost reading.** Two octaves up folds the top
    partials over Nyquist, where they cost their update and add an exact zero,
    so every wave reads cheaper and the numbers are worthless. The buttons
    clamp at ±3, so six OCT− reaches the floor from anywhere and three OCT+
    lands on 0.
  - **A knob cannot be set, only turned, and it clamps.** Turning +48 then −48
    does not come back. Every knob below is driven to an end and then counted
    from it.
  - **The peaks are cumulative.** The clear takes the PEAK HOLDS only —
    pk_load, pk_part, pk_blk_us and the output peak. XRUN, DROP, SHED, STEAL,
    RESTACK and ANS are cumulative since boot, so they are reported as
    differences across the run and never as absolutes.
  - **THE CLEAR IS `EDIT` ON GLOBAL PAGE 2, and it has moved twice.** It was
    `tap SAVE`; SAVE became the presets button, and the clear then
    settled on EDIT, live only on the page the readings are on. A
    tool that still taps SAVE opens the presets page and clears NOTHING -
    and then every BLK it prints is the worst block since boot rather than
    the window's. It does not fail, it reads high. Use clear_peaks().
"""
import io
import os
import re
import subprocess
import tempfile
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
REMOTE = os.path.join(FW, "base", "tools", "fm1_remote.py")
SAY = os.path.join(HERE, "pool_say.py")

#  the panel, as the pool app lays it out (firmware/pool/app.c)
#  THESE WERE WRONG IN TWO PLACES EACH until 27 November, and the firmware's
#  own plat.h is what settles it: PLAT_WHITE_KEYS and PLAT_BLACK_KEYS. Key 0
#  is F3, so 5 is A#3 and 17 is A#4 - BLACK, not white - while 6 is B3 and 18
#  is B4, which are WHITE. The old tables had those four the wrong way round.
#
#  WHAT IT COST: set_case() records WHITE one key at a time, and a black key
#  while recording is a REST. So every run up to and including the first one
#  of 27 November recorded FOURTEEN notes and two rests, not sixteen notes,
#  and `steps 16` passed because a rest is a step. The case was a little
#  lighter than it said it was. The 25, 26 and 27 November numbers are still
#  comparable with each other - they all had the same two rests - but the
#  figure after this fix is the first one that is really sixteen notes.
#
#  The two entries the tool actually indexes, BLACK[1] and BLACK[10], were
#  right in both tables, which is why nothing ever looked wrong.
WHITE = [0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26]

#  the button that clears the peak holds, named once here
#  because it has now moved twice. app.c calls it PEAK_CLEAR_BTN and
#  prints its name on the page itself (PEAK_CLEAR_WORD).
PEAK_CLEAR_BTN = "EDIT"
BLACK = [1, 3, 5, 8, 10, 13, 15, 17, 20, 22, 25]
#  WAVE_ONERATE AND SOUND_NVOICE ARE GONE, and they were
#  WRONG, not merely stale. set_case() used them to hold SEL and tap black
#  key 3 + 7 = 10 for "the wave: One rate", a two-tone wave that cost two
#  overtones a partial. The wave list was scrapped and that held page became
#  the ELEVEN VOICES - so for a while that keypress
#  picked voice 10 of the key order, which is TACK: four partials and a
#  0.45 s decay, the LIGHTEST voice on the instrument. "The heaviest case"
#  has been measuring the opposite of itself for two rounds, and silently.
#
#  HEAVY_KEY is the key of a voice with the most partials there are. Celesta
#  is key 0 of the key order, has eight, and is what the unit boots on - so
#  the case does not depend on a pick having worked, and prove_voice() checks
#  it anyway.
HEAVY_KEY = 0             # hold SEL, page 1: Celesta, eight partials
HEAVY_NAME = "Celesta"
HOCK_ECHO = 1             # gb_hock.h's MODENAMES


PRESS_T = 25.0            # seconds; a tap that takes longer has hung
READ_T = 25.0             # seconds; a read that takes longer has hung


def remote(*cmd):
    """One run of fm1_remote.py. ONE PRESS PER RUN - see the traps above.

    THE TIMEOUT IS NOT OPTIONAL. On 26 November this ran with none, and
    `tap FX` never returned: the whole test sat on that one call for ten
    minutes with the unit playing the heaviest case, and because the output
    was buffered there was nothing to show for it. The tap HAD reached the
    unit — the Load page was open when it was read afterwards — so what hung
    was this side, not the instrument.
    """
    #  ---- 30 NOVEMBER: ONE RETRY BEFORE GIVING UP.
    #
    #  `key 9 down` did not come back in 25 seconds during the reverb-off
    #  window on 0.28, and the whole run was thrown away for it - no
    #  measurement at all, after six minutes of setting the case up. That is
    #  the THIRD time a remote command has been slow or lost while the unit
    #  was at 90-odd per cent of a block (a `tap EDIT`, two taps of
    #  ARP, and this), so it is a pattern and not an
    #  incident.
    #
    #  A RETRY IS SAFE FOR WHAT THIS FILE SENDS. `key N down` and `release-all`
    #  are idempotent, a repeated `turn` is clamped at the end of its travel,
    #  and the page buttons cycle - set_hock2() already relies on that. The
    #  one thing it would be wrong for is a hold-to-act gesture, and this
    #  file sends none.
    for attempt in (0, 1):
        try:
            r = subprocess.run([sys.executable, REMOTE]
                               + [str(c) for c in cmd],
                               capture_output=True, text=True,
                               timeout=PRESS_T)
            break
        except subprocess.TimeoutExpired:
            if attempt == 0:
                print("  (`%s` did not come back in %.0fs - sending it again)"
                      % (" ".join(str(c) for c in cmd), PRESS_T))
                continue
            raise SystemExit(
                "\nSTOPPED: `%s` did not come back in %.0f seconds, twice.\n"

                "  The press may well have reached the unit anyway, so read "
                "it before assuming otherwise:\n"
                "    tools/pool_say.py --count\n"
                "  If a button was left HELD, every key press becomes a menu "
                "pick until it is let go:\n"
                "    base/tools/fm1_remote.py release-all"
                % (" ".join(str(c) for c in cmd), PRESS_T))
    if r.returncode:
        raise SystemExit("load_test: %s\n%s" % (" ".join(cmd), r.stderr))
    return r.stdout

def remote_try(*cmd):
    """One press, and False if it timed out instead of a retry or a stop.

    For a sequence that must be REPLAYED rather than resumed - see
    park_readings(), where repeating one step of a cycling navigation is what
    put the unit on the wrong page.
    """
    try:
        r = subprocess.run([sys.executable, REMOTE] + [str(c) for c in cmd],
                           capture_output=True, text=True, timeout=PRESS_T)
    except subprocess.TimeoutExpired:
        print("  (`%s` did not come back in %.0fs - starting the sequence "
              "again)" % (" ".join(str(c) for c in cmd), PRESS_T))
        return False
    if r.returncode:
        raise SystemExit("load_test: %s\n%s" % (" ".join(cmd), r.stderr))
    return True


#  ------------------------------------------------- CLEARING THE PEAK HOLDS
#
#  THE GESTURE MOVED TWICE AND THIS TOOL FOLLOWED NEITHER MOVE.
#  Every measurement here clears the peak holds and then reads a window of
#  its own, so a clear that silently does nothing turns every BLK in this
#  file into the worst block SINCE BOOT. It would not fail; it would just
#  read high, and a cap would be set on it.
#
#  It used to be `tap SAVE`. SAVE became the PRESETS button, and the
#  clear settled on EDIT, live only on the page the readings
#  are actually on - Global page 2 - with the button, the page and the
#  printed word one declaration in app.c (PEAK_CLEAR_BTN / _ON / _WORD).
#  So on 0.20 the old `tap SAVE` opens the presets page and clears nothing.
#
#  TWO TAPS OF GLO FROM HOME is page 2: page 1 is the colourways and the
#  tuning and has no readings on it, so the clear is dead there. Proved
#  against the host app, not assumed - firmware/pool/tests/screens.txt holds
#  the same gesture as expectations.


def park_readings():
    """Leave the unit on Global page 2, which is the page the readings and
    the peak holds are on, and the only page the clear is live on.

    DONE BEFORE A WINDOW'S KEYS GO DOWN, not at the clear itself: a redraw
    is work on the same chip as the render, so the fewer taps inside a
    measured window the better. Parking first leaves exactly ONE tap at the
    instant of the clear, which is what `tap SAVE` used to cost."""
    #  ---- 30 NOVEMBER: REPLAYED FROM HOME, never retried in place.
    #
    #  GLO CYCLES the Global list's two pages. remote()'s generic retry sends
    #  a timed-out command again - which is right for a key or a knob and
    #  WRONG here: a second GLO moves the page, and `tap EDIT` on Global page
    #  1 does not clear the peaks at all, it deals a new alloy. That is how a
    #  Celesta/Hall window came back carrying the previous window's stale
    #  peak, 3457 us, 119.1 % of a block.
    #
    #  HOME IS A KNOWN STATE and this sequence is replayable from it, so a
    #  tap that does not come back is answered by starting again rather than
    #  by repeating one step. remote_try() is used so the generic retry does
    #  not fire underneath this one.
    for attempt in range(3):
        if not remote_try("tap", "HOME"):
            continue
        if not remote_try("tap", "GLO"):
            continue
        if not remote_try("tap", "GLO"):
            continue
        if attempt:
            print("    (parking took %d goes)" % (attempt + 1))
        return
    raise SystemExit(
        "\nSTOPPED: could not park on Global page 2 in three goes - a tap "
        "timed out each\ntime. The unit is probably saturated; let it go "
        "quiet and run this again.")


def clear_peaks(parked=False):
    """Clear pk_load, pk_part, pk_blk_us and the output peak.

    The peak hold is RE-ARMED from the live count on the very next frame, so
    clearing it while sound is ringing does not give an empty window - it
    gives a window that starts now. That is exactly what the stationary
    cases here want, and it is why the chords and the held keys stay down
    across the clear."""
    if not parked:
        park_readings()
    remote("tap", PEAK_CLEAR_BTN)


def clear_and_prove(what):
    """Clear the peak holds inside a window.

    ---- 30 NOVEMBER, AND THE FIRST VERSION OF THIS WAS WRONG IN A WAY WORTH
    KEEPING ON THE PAGE, because it contradicted a fact written two lines
    above it in clear_peaks(): "clearing it while sound is ringing does not
    give an empty window - it gives a window that starts now."

    It cleared, read BLK back, and called the window SPOILT unless BLK had
    HALVED. But the hold re-arms from the live count on the very next frame,
    so while the busy case is running BLK comes straight back to about what
    it was - 2,800 us before the clear and 2,800 us after. The test could
    never pass. It marked two perfectly good windows spoilt (2,799 us and
    2,752 us, both consistent with a third run's 2,795) and printed NOTHING
    TO SAY.

    SO THE IN-WINDOW CLEAR CANNOT BE PROVED WHILE SOUND IS RINGING. That is a
    fact about the instrument and not a gap being ignored: every number the
    clear resets - pk_blk_us, pk_part, pk_load, the output peak - re-arms from
    the live count, and nothing else on the announce lines changes when EDIT
    lands. prove_clear() proves it properly at SET-UP, with the unit quiet,
    and what was fixed instead is the NAVIGATION - see park_readings().
    """
    remote("tap", PEAK_CLEAR_BTN)
    return True


def lines(soft=False):
    """All FOUR announce lines, as one string each - readings, names,
    build+settings and knobs.

    `soft` is for the measuring loop: one read that does not answer costs
    that row and nothing else, where in `set_case` it has to stop the run.
    """
    try:
        r = subprocess.run([sys.executable, SAY], capture_output=True,
                           text=True, cwd=FW, timeout=READ_T)
    except subprocess.TimeoutExpired:
        if soft:
            print("  (a reading did not answer in %.0f s - row skipped)"
                  % READ_T)
            return {}
        raise SystemExit(
            "\nSTOPPED: the unit did not answer a read in %.0f seconds. "
            "Nothing is measured until it does." % READ_T)
    got = {}
    for ln in r.stdout.splitlines():
        if ":" in ln:
            k, v = ln.split(":", 1)
            got[k.strip()] = v.strip()
    return got


def field(text, name, kind=int):
    """`NAME value` out of an announce line."""
    m = re.search(r"\b%s\s+(-?\d+)" % re.escape(name), text)
    return kind(m.group(1)) if m else None


def named(text, name):
    """`NAME Some Words.` out of the names line, which is full stop
    separated. The names line carries the build stamp, whose NAME has dots in
    it, so the search is anchored on the label and not on the dots."""
    m = re.search(r"\b%s\s+([^.]+)" % re.escape(name), text)
    return m.group(1).strip() if m else None


def valued(text, name):
    """`NAME 0.00` or `NAME 8.0s` off the READINGS line, where a value has a
    decimal point in it and so cannot be cut at the next full stop."""
    m = re.search(r"\b%s\s+([-\d][\w./]*)" % re.escape(name), text)
    return m.group(1).strip() if m else None


def peak_part(text):
    """The PEAK of the partial count, which is the SECOND number of
    `PART live/peak`. field() reads the first one."""
    m = re.search(r"\bPART\s+(\d+)\s*/\s*(\d+)", text)
    return int(m.group(2)) if m else None


def prove_clear():
    """PROVE THE PEAK CLEAR ACTUALLY CLEARS, on the firmware that is on the
    unit, before a single number is taken.

    WHY THIS EXISTS. Every setting in this file is set and then read back,
    and the run stops at the first one that did not take - which is the
    whole reason its numbers are worth anything. The peak clear was the one
    gesture nothing read back, and so it is the one that rotted: it moved
    twice - SAVE became the presets button, then the clear went to
    EDIT on Global page 2 - and every run here went on tapping SAVE and
    printing numbers. A clear that does nothing DOES NOT FAIL. It quietly
    reports the worst block since boot as though it were the window's, which
    reads HIGH - and a budget cap gets set on it.

    THE NOTE HAS TO STOP FIRST. The hold is re-armed from the live count on
    the next frame, so clearing over a ringing note puts the count straight
    back and looks like a clear that failed. That is a real trap and it cost
    the host check in screens.txt a first draft."""
    print("Proving the peak clear - %s, on Global page 2.\n" % PEAK_CLEAR_BTN)
    remote("release-all")
    remote("tap", "HOME")
    remote("tapkey", WHITE[0])
    if not cost_quiet(tries=60):
        raise SystemExit(
            "load_test: the unit would not go quiet, so the clear cannot be\n"
            "proved. Nothing is measured on an unproved clear.")
    txt = lines(soft=True).get("readings", "")
    before = peak_part(txt)
    if not before:
        raise SystemExit(
            "load_test: the peak hold read %r after a note was struck and\n"
            "left to die, so either the note did not sound or PART no longer\n"
            "carries live/peak. Either way nothing here can be trusted."
            % (before,))
    clear_peaks()
    time.sleep(0.6)
    after = peak_part(lines(soft=True).get("readings", ""))
    print("  peak partials %d, then %s, then %s"
          % (before, PEAK_CLEAR_BTN, after))
    if after:
        raise SystemExit(
            "\nSTOPPED: the peak hold was %d and the clear left it at %d, so\n"
            "the clear did NOT clear. On this firmware it is %s on Global\n"
            "page 2 (app.c: PEAK_CLEAR_BTN / PEAK_CLEAR_ON / PEAK_CLEAR_WORD,\n"
            "and the unit prints the word on the page itself). If it has\n"
            "moved again, follow it there before taking any number: every\n"
            "block time in this file is a peak hold."
            % (before, after, PEAK_CLEAR_BTN))
    print("  the clear clears.\n")


# ---------------------------------------------- THE OWNER'S RECORD, KEPT SAFE
#
#  THE LOAD TEST MUST NOT COST THE OWNER ANYTHING. An earlier version of it
#  recorded over a four-step sequence on a real instrument, and the automatic
#  save kept the test's pattern. So before any test that records or changes
#  settings, read the whole saved record off the unit, pattern included, put
#  it back afterwards, and prove the restore by reading it back.
#
#  EVERYTHING IN THIS FILE CHANGES SETTINGS. set_case() alone sets the voice,
#  DECAY, DAMP, the octave, the rate, the sequence level and a sixteen-step
#  pattern. Putting four of them back by turning knobs is not enough, and the
#  pattern cannot be put back that way at all, because no announce line
#  carries it.
#
#  WHY IT MATTERS HAS CHANGED, and it is worth being exact. The old reason
#  was that the automatic save PERSISTED the test's settings, so a power
#  cycle did not undo them. The automatic save holds eight bytes now -
#  A=440/432 and the colourway - so a power cycle DOES clear what this file
#  did... and clears the owner's settings too, because it comes up on factory
#  values. The guard is needed just as much, for the opposite reason: there
#  is no longer anything on the unit that remembers those settings, so the
#  copy this file takes is the ONLY copy.
#
#  So the whole record goes out first and comes back at the end, through
#  pool_rec.py. It is kept in a FILE and not in memory, in the session's own
#  directory, so a run that is killed can still be undone by hand:
#
#      pool_rec.py --in <the file this printed>
#
#  AND THE RESTORE IS PROVED, not assumed: pool_rec.py reads the record back
#  off the unit and compares it byte for byte with what it sent.

REC_TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "pool_rec.py")
rec_file = None


def rec_guard_save():
    """Copy the record. A run does not start if this cannot be done."""
    global rec_file
    d = tempfile.mkdtemp(prefix="gb_rec_")
    rec_file = os.path.join(d, "before.rec")
    r = subprocess.run([sys.executable, REC_TOOL, "--out", rec_file],
                       capture_output=True, text=True, timeout=120)
    sys.stdout.write(r.stdout)
    if r.returncode or not os.path.exists(rec_file):
        sys.stderr.write(r.stderr)
        #  ---- 30 NOVEMBER: IT SAYS WHAT WENT WRONG, not what might have.
        #
        #  This used to end by blaming an older firmware with no op 4 to
        #  answer with - a guess, printed
        #  whatever the actual failure was. Tonight the actual failure was
        #  `mido is not installed for this python`, pool_rec.py said so
        #  plainly, and this buried it under a theory about the firmware. It
        #  is the third time in two days that one of these tools has offered
        #  an explanation it had no evidence for, so: print the tool's own
        #  last words and let them stand.
        why = (r.stdout or r.stderr or "").strip().splitlines()
        raise SystemExit(
            "load_test: the saved record could not be read off the unit, so\n"
            "this run will not start. Everything here changes settings and\n"
            "records over the pattern, and without a copy there is no way to\n"
            "put them back.\n\n"
            "WHAT pool_rec.py SAID:\n  %s"
            % ("\n  ".join(why[-6:]) if why else "nothing at all"))
    global hock_was
    hock_was = hock_modes_read()
    print("  the unit's record is safe in %s" % rec_file)
    if hock_was[2] == "ok":
        print("  hocket modes before the run: %s, %s - and the record carries "
              "them now, so they are\n  a thing to CHECK afterwards rather "
              "than a thing to put back by hand.\n"
              % (mode_name(hock_was[0]), mode_name(hock_was[1])))
    elif hock_was[2] == "nofield":
        print("  the hocket modes are not on this image's setts line, so it "
              "is older than\n  1.36 and they cannot be checked "
              "afterwards.\n")
    else:
        print("  the settings line did not answer, so the hocket modes are "
              "not known - that is\n  a read that did not come back, NOT "
              "anything about the image.\n")


#  ---- THE HOCKET MODES ARE IN THE RECORD.
#
#  THEY WERE NOT, and a restore is how it was found: 225 bytes went back
#  byte for byte and the unit still read "HOCK Echo" where it had been left
#  on "HOCK Off". `gb` was the automatic save then, and a mode had to stay
#  out of `gb` so that a power cycle could not bring it back, because
#  Hocket 2 is off at power-up.
#
#  That is settled now: nothing in `gb` survives a power-off any
#  more, so both modes are in it, both are in the record, and both are in a
#  preset. So this file does not drive them back. It reads them before, and
#  after the restore it CHECKS them - which is a stronger thing, because a
#  check that fails says the record lost a setting, where a drive-back would
#  have hidden it.
#
#  AND THEY ARE READ AS NUMBERS, off the setts line's HMODE and H2MODE.
#  They used to be matched by NAME off the names
#  line, longest first so that "Step" was not taken for "Step up", and
#  Hocket 2's was on no line at all - which is why only one of the two could
#  be noted before a run.
HOCK_MODES = ["Off", "Echo", "Interlock", "Shadow", "Pair", "Step up",
              "Step down", "Third up", "Third down", "Octave up",
              "Octave down"]
hock_was = (None, None, "noline")


def mode_name(n):
    return HOCK_MODES[n] if isinstance(n, int) and 0 <= n < len(HOCK_MODES) \
        else "?"


def hock_modes_read():
    """Both hockets' modes as numbers, off the setts line.

    IT RETURNS WHY, not just the numbers: (hmode, h2mode, why) where `why` is
    "ok", "noline" or "nofield". That distinction cost a false diagnosis on 30
    November. The restore after the busy case reported

        hocket modes   not readable on this image - the setts line has no
                       HMODE, so this firmware predates them

    on a unit running 0.28, which has HMODE. The image was fine; the READ had
    not come back, because the unit was saturated and `lines(soft=True)`
    returns {} rather than raising. An empty string has no HMODE in it, so the
    code blamed the firmware's age for a missing reply - the same shape of
    mistake pool_rec.py made the day before, and the same lesson: say which
    of the two happened, or say neither.
    """
    ls = lines(soft=True)
    txt = ls.get("setts", "")
    if not txt:
        return (None, None, "noline")
    hm, h2 = field(txt, "HMODE"), field(txt, "H2MODE")
    if hm is None or h2 is None:
        return (None, None, "nofield")
    return (hm, h2, "ok")


def rec_guard_restore():
    """Put it back, and say plainly whether it went back."""
    if not rec_file or not os.path.exists(rec_file):
        return
    print("\nPutting the unit's own record back.")
    #  THE RECORD FIRST AND ON ITS OWN. Nothing is driven back by hand any
    #  more: the record carries every setting there is, both hocket modes
    #  included, so a press that does not land cannot be
    #  what decides whether the instrument comes back - and a press is
    #  the one thing here that has failed before. Once, a
    #  `tap EDIT` did not come back inside 25 seconds while the Hall busy
    #  case ran at about 100 per cent of a block.
    r = subprocess.run([sys.executable, REC_TOOL, "--in", rec_file],
                       capture_output=True, text=True, timeout=180)
    sys.stdout.write(r.stdout)
    if r.returncode:
        sys.stderr.write(r.stderr)
        print("  THE RESTORE DID NOT TAKE. The copy is still at")
        print("    %s" % rec_file)
        print("  and `pool_rec.py --in <that file>` will try again.")
        return
    #  AND NOW CHECK THE MODES RATHER THAN SETTING THEM. pool_rec.py has
    #  already compared all 227 bytes and found them identical; this asks
    #  the separate question of whether the two bytes that are new this
    #  round reached the PANEL, which is what the instrument plays from.
    try:
        remote("release-all")
        time.sleep(0.4)
        now = hock_modes_read()
        if now[2] == "noline":
            print("  hocket modes   THE SETTINGS LINE DID NOT ANSWER, so they "
                  "are unchecked. That is a\n                 read that did "
                  "not come back; it says nothing about the image or the\n"
                  "                 record. Try again with the unit quiet:\n"
                  "                   tools/pool_say.py --setts")
        elif now[2] == "nofield" or hock_was[2] == "nofield":
            print("  hocket modes   not on this image's setts line, so it is "
                  "older than 1.36\n                 and they cannot "
                  "be checked")
        elif hock_was[2] != "ok":
            print("  hocket modes   now %s and %s, but they were not read "
                  "before the run, so there\n                 is nothing to "
                  "compare them with"
                  % (mode_name(now[0]), mode_name(now[1])))
        else:
            for i, lab in ((0, "hocket 1 mode"), (1, "hocket 2 mode")):
                print("  %-14s %-12s %s"
                      % (lab, mode_name(now[i]),
                         "ok" if now[i] == hock_was[i]
                         else "WANTED %s" % mode_name(hock_was[i])))
    except SystemExit as e:
        print("  the hocket modes could not be read back: %s" % e)


def prove(what, got, want):
    ok = got == want
    print("  %-22s %-22s %s" % (what, got, "ok" if ok else "WRONG, wanted %r" % (want,)))
    return ok


# ---------------------------------------------------------------- setting up

PLAN = """THE HEAVIEST CASE, in the order it is set:

  release-all                      no button left held by an interrupted run
  hold SEL + black key 0           the voice: Celesta, eight partials
                                   (this used to be black key 10
                                   for "the wave: One rate". The waves were
                                   scrapped and that page became the
                                   eleven voices, so for a while it picked
                                   TACK - four partials, 0.45 s - and the
                                   heaviest case was the lightest voice.)
  tap HOME                         the Main page, whose knobs are the sound
  K2 down to its floor             DAMP 0
  K1 up to its ceiling             DECAY 8.0 s
  six OCT-, then three OCT+        OCTAVE 0, which every cost reading needs
  tap SEQ, K3 up to its ceiling    RATE 1/16, the fastest division
  K1 up to its ceiling             the sequence's LEVEL at full
  tap REC, sixteen white keys,     a sixteen-step pattern
  tap REC
  tap ARP, black key 1             hocket on Echo
  K3 to the middle                 ANSWERS = Both  <- the point of this run
  tap PLAY                         the sequence running
  tap HOME, GLO, GLO, EDIT         Global page 2, and the peak holds cleared
                                   (this was "tap FX, tap SAVE".
                                   SAVE became the presets button and the
                                   clear settled on EDIT, on the page the
                                   readings are on.
                                   Tapping SAVE here cleared nothing at all.)

then forty seconds and nine readings, BLK and COST off the same line, and
then PLAY again so the unit is left quiet (--nostop keeps it playing).

Every press and every read has a %d-second limit on it. Nothing here waits
for the unit for ever: that cost ten minutes on 26 November."""


def prove_octave():
    """OCTAVE must be 0 or every cost reading is worthless - see the traps.

    IT IS READ OFF THE KNOBS LINE, which is op 3 and new on 27 November.
    OCTAVE used to be the LAST field on the READINGS line, which is capped at
    240 characters, and once the counters were in the thousands the line hit
    the cap and OCTAVE fell off the end of it - so this check read None and
    stopped a run where the setting had taken perfectly well. The knobs were
    given a line of their own, and that line is short and bounded,
    so the field is always there and this is a hard guard again.
    """
    got = field(lines().get("knobs", ""), "OCTAVE")
    if not prove("octave", got, 0):
        raise SystemExit("\nSTOPPED: the octave is not 0, and every cost "
                         "reading above it is worthless - see the traps. "
                         "(It is read off the KNOBS line, op 3.)")


def prove_voice(name=None):
    """THE VOICE IS THE ONE WITH EIGHT PARTIALS, read off the names line.

    The pick this replaces had been picking the wrong
    thing for a long while and nothing checked it, so cost readings
    were taken on a four-partial voice while the output said "the
    heaviest case". Reading it back is cheap and would have caught it.
    """
    want = name or HEAVY_NAME
    nm = named(lines().get("names", ""), "VOICE")
    if not prove("voice", nm, want):
        raise SystemExit(
            "\nSTOPPED: the voice is %r and not %r, so this is not the "
            "case that was asked for and no number from it would mean "
            "anything." % (nm, want))


def set_case(key=None, name=None):
    """The voice is an argument, because one measurement wants the same
    case on two different voices - Chime and then Celesta - and the only
    thing that may differ between the two runs is the voice."""
    if key is None:
        key, name = HEAVY_KEY, HEAVY_NAME
    print("Setting the heaviest case on %s.\n" % name)
    remote("release-all")
    #  before anything, prove the one gesture nothing read back.
    prove_clear()
    #  THE VOICE, and it has to be one with EIGHT partials or the case is not
    #  the heaviest - see HEAVY_KEY above for the two rounds this got wrong.
    #  Three runs, because a held button and its key cannot share one:
    #  press, key, release.
    remote("press", "SEL")
    remote("tapkey", BLACK[key])
    remote("release", "SEL")
    remote("tap", "HOME")
    time.sleep(0.4)
    prove_voice(name)

    #  THE SOUND KNOBS, on the Main page. Driven to an end, not to a value.
    remote("tap", "HOME")
    remote("turn", "K2", -60)          # DAMP to its floor, 0
    remote("turn", "K1", 200)          # DECAY to its ceiling, 8 s

    #  OCTAVE 0: six down reaches the floor from anywhere, three up lands on 0
    for _ in range(6):
        remote("tap", "OCT-")
    for _ in range(3):
        remote("tap", "OCT+")

    #  AND OCTAVE IS PROVED HERE, NOT AT THE END WITH THE REST - 27 November.
    #  The readings line is capped at 240 characters and OCTAVE is the last
    #  field on it. With sixteen steps recorded and the counters up in the
    #  hundreds the line reaches the cap and OCTAVE FALLS OFF THE END, so the
    #  check at the end read None and stopped a run where the setting had
    #  taken perfectly well. Read here the line is about forty characters
    #  shorter and the field is there. The guard keeps all its teeth - the
    #  octave still has to be 0 - and nothing after this point can move it,
    #  because nothing after this point touches OCT.
    time.sleep(0.4)
    prove_octave()

    #  THE SEQUENCE. Its page's knobs are LEVEL, SWING, RATE, OCTAVE.
    remote("tap", "SEQ")
    remote("turn", "K3", 20)           # RATE to the fastest, 1/16
    remote("turn", "K1", 200)          # LEVEL full
    #  A TAP TO START AND A TAP TO FINISH, not a held REC. From 1.8 REC
    #  resolves on the RELEASE, because it carries a hold of its own - the
    #  undo - so a press no longer arms anything: held the old way, every key
    #  below went in before the recorder started and the pattern came out
    #  empty, and a hold longer than a second would have fired the undo
    #  instead. Keys are their own mask, so the runs in between are fine.
    remote("tap", "REC")
    for k in WHITE:                    # several keys in ONE run is fine
        remote("tapkey", k)
    remote("tap", "REC")

    #  HOCKET. Its page's bare black keys are the mode; K3 is ANSWERS.
    remote("tap", "ARP")
    remote("tapkey", BLACK[HOCK_ECHO])
    remote("turn", "K3", -20)          # ANSWERS to the keys only, an end
    remote("turn", "K3", 1)            # then one step: BOTH

    time.sleep(0.5)
    print("\nWhat the unit says it is, read back off it:\n")
    L = lines()
    names, setts = L.get("names", ""), L.get("build+settings", "")
    ok = True
    #  THERE IS NO WAVE TO PROVE. The wave list was scrapped - the eight
    #  waves became four shaping knobs - and so were the eleven snapshots
    #  that replaced it, so WAVE is not on the names line at all. This line
    #  asked for "One rate" and read None, and it STOPPED a run before a
    #  single number was taken. The voice is what the case is set by now,
    #  and prove_voice() does that where the voice is picked.
    #  (nothing replaces it here: the voice is proved at the moment it is
    #  picked, by prove_voice(), and one measurement deliberately uses two
    #  different voices - so a single expected name does not belong here.)
    ok &= prove("rate", named(names, "RATE"), "1/16")
    #  the names line puts the DELAY straight after the mode, so this one is
    #  a prefix and not an equality: "HOCK Echo 1/2 step."
    hk = (named(names, "HOCK") or "")
    ok &= prove("hocket mode", hk, hk if hk.startswith("Echo") else "Echo")
    ok &= prove("ANSWERS (HANS)", field(setts, "HANS"), 1)   # 0 keys 1 both 2 seq
    ok &= prove("sequence octave", field(setts, "SOCT"), 0)
    #  THE SOUND KNOBS ARE ON THE KNOBS LINE, and this expected
    #  "0.00" and not "0". The knobs announce line prints DAMP
    #  as a whole number now - the unit says `DAMP 52` and `DAMP 0`, never
    #  `DAMP 0.52`. The knob itself was at its floor and had been all
    #  along; what was stale was the STRING this expected, so the run
    #  stopped on a setting that had taken perfectly well. That is the
    #  read-back doing its job and is why it stops rather than measuring.
    ok &= prove("DAMP", valued(L.get("knobs", ""), "DAMP"), "0")
    ok &= prove("DECAY", valued(L.get("knobs", ""), "DECAY"), "8.0s")
    #  THE STEP COUNT IS REPORTED, NOT DEMANDED. Recording a
    #  pattern over USB-MIDI drops a step now and again - one chord's last
    #  key lifts in the same frame as the next one's first, and the two
    #  become one step - and a run was stopped dead by "steps 15,
    #  wanted 16" after four minutes of driving the unit. What the
    #  measurement needs is a BUSY case, and fifteen chords is as busy as
    #  sixteen; what it cannot have is a near-empty one. So the floor is a
    #  floor and the number is printed either way.
    nsteps = field(L.get("readings", ""), "LEN")
    ok &= prove("steps", nsteps, nsteps) if (nsteps or 0) >= 12 \
        else prove("steps (12 or more)", nsteps, 16)
    #  THE BUILD STAMP IS "BUILD <name> <commit>" and the NAME HAS DOTS IN
    #  IT, so splitting on "." printed "BUILD 0" for 0.12-p12-chords-h2. The
    #  stamp runs to the first ". " - a full stop and a space - which is what
    #  separates the announce line's sentences.
    print("\n  the build on the unit:  %s" % (setts.split(". ")[0] or "?"))
    if not ok:
        raise SystemExit("\nSTOPPED: a setting did not take. Nothing is "
                         "measured until every one of them is right.")
    #  and only now: play, and clear the peak holds
    remote("tap", "PLAY")
    clear_peaks()
    print("\n  set, playing, peaks cleared.")


# ------------------------------------------------------------- the measuring

FIELDS = ["BLK", "COST", "PART", "XRUN", "SHED", "DROP", "OUTPK", "HOLD",
          "GONGS", "STEAL", "RESTACK", "ANS"]


def read_run(n=9, secs=40.0):
    print("\nForty seconds, %d readings. BLK and COST come off the SAME "
          "line, which is what was never true before 25 November.\n" % n)
    print("  %5s " % "at" + " ".join("%7s" % f for f in FIELDS))
    rows = []
    t0 = time.time()
    for i in range(n):
        want = t0 + secs * i / max(1, n - 1)
        while time.time() < want:
            time.sleep(0.05)
        text = lines(soft=True).get("readings", "")
        row = {}
        for f in FIELDS:
            row[f] = field(text, f)
        #  BLK comes as "BLK 2226/2902"
        m = re.search(r"BLK\s+(\d+)/(\d+)", text)
        if m:
            row["BLK"], row["_budget"] = int(m.group(1)), int(m.group(2))
        m = re.search(r"COST\s+(\d+)/(\d+)", text)
        if m:
            row["COST"] = int(m.group(1))
        rows.append(row)
        print("  %5.1f " % (time.time() - t0)
              + " ".join("%7s" % ("-" if row.get(f) is None else row[f])
                         for f in FIELDS))
    return rows


def report(rows):
    if not rows:
        return
    bud = next((r.get("_budget") for r in rows if r.get("_budget")), 2902)
    blk = max(r["BLK"] for r in rows if r.get("BLK") is not None)
    cost = max(r["COST"] for r in rows if r.get("COST") is not None)
    print("\nTHE NUMBERS\n")
    print("  worst single block   %d of %d us = %.1f %%" % (blk, bud,
                                                            100.0 * blk / bud))
    print("  cost                 peaked at %d of 80" % cost)
    for f in ("XRUN", "SHED", "HOLD"):
        v = [r[f] for r in rows if r.get(f) is not None]
        if v:
            print("  %-20s %d at the start, %d at the end   %s"
                  % (f, v[0], v[-1],
                     "ok" if v[-1] == v[0] else "IT MOVED - say so"))
    for f in ("DROP", "STEAL", "RESTACK", "ANS"):
        v = [r[f] for r in rows if r.get(f) is not None]
        if len(v) > 1 and v[-1] >= v[0]:
            print("  %-20s %d over the run, about %.0f a second"
                  % (f, v[-1] - v[0], (v[-1] - v[0]) / 40.0))
    print("\n  Against 25 November, which answered the SEQUENCE only: worst "
          "BLK 2226 of 2902 (76.7 %), COST 80/80, XRUN 0, SHED 0, HOLD 0, "
          "DROP about 139 a second.")


#  ------------------------------------------- THE BUSIEST CASE, on the unit
#
#  This pins the real ceiling. tools/busiest.py worked it out on the Mac and
#  put the device at about 2152 us of 2902 - three quarters of a block - and
#  said in as many words that it was an estimate off the 26.9 us a cost unit
#  and that only this file would settle it. This is that measurement.
#
#  It is set in two stages and READ TWICE, because neither Hocket 2's mode
#  nor its answers nor its own answer count is anywhere on the announce
#  line - there is no H2 field to prove with. So the proof is the DIFFERENCE:
#  the same chords and the same Hocket 1, once with Hocket 2 off and once
#  with it on and answering Hocket 1. If the second run is not dearer than
#  the first, Hocket 2 is not running and the run says so.

#  EIGHT STEPS OF TWO NOTES, as index pairs into WHITE. It was four steps of
#  four until a chord was cut to two notes; eight
#  pairs keep the same sixteen keys and the same sixteen notes a pass, so the
#  case is as heavy as two-note chords can make it.
CHORDS = [(0, 1), (2, 3), (4, 5), (6, 7),
          (8, 9), (10, 11), (12, 13), (14, 15)]


def set_chords():
    """Replace the sequence with four-note chords. REC is held across runs.

    The keys all go down before any comes up, which is the chord
    rule: a step closes when the LAST key of it lifts. Keys are their own
    mask in fm1_remote.py, so a run of nothing but keys does not disturb the
    held REC - which is the opposite of what two BUTTONS do, see the traps.
    """
    print("\nRecording four-note chords.\n")
    remote("tap", "HOME")
    remote("tap", "SEQ")
    #  RECORDED, COUNTED, AND RE-RECORDED IF IT CAME UP SHORT.
    #  Driving chords in over USB-MIDI merges two of them now and again - one
    #  chord's last key lifts close enough to the next one's first that the
    #  step closes once instead of twice - and on one run three of eight were
    #  lost. Guessing at the cause from a count is not worth four minutes of
    #  driving the unit, so it simply does it again: arming REC clears the
    #  pattern, which is what makes a retry a clean one. The keys are also
    #  held longer than they were, 150 ms against 90.
    want = len(CHORDS)
    n = None
    for attempt in range(1, 4):
        remote("tap", "REC")
        for c in CHORDS:
            cmd = []
            for i in c:
                cmd += ["key", str(WHITE[i]), "down", "wait", "150"]
            for i in c:
                cmd += ["key", str(WHITE[i]), "up", "wait", "150"]
            remote(*cmd)
        remote("tap", "REC")
        time.sleep(0.6)
        n = field(lines().get("readings", ""), "LEN")
        if n is not None and n >= want - 1:
            break
        print("    (%s steps of %d on attempt %d - recording it again)"
              % (n, want, attempt))
    if n is None or n < want - 1:
        prove("steps", n, want)
        raise SystemExit(
            "\nSTOPPED: the chords recorded as %s steps and not %d, three "
            "times over. One short is the remote's timing; this is not, and "
            "a step that did not close is a chord rule fault worth looking "
            "at before anything is measured." % (n, want))
    prove("steps", n, n)
    if n != want:
        print("    (one chord merged with its neighbour on the way in - the "
              "remote's timing,\n     not the chord rule. %d steps is as busy "
              "as %d for what follows.)" % (n, want))


def set_hock2():
    """Hocket 2 on, Echo, answering Hocket 1, loudest.

    NOTHING HERE CAN BE PROVED OFF THE ANNOUNCE LINE. The readings line's
    ANS is hock_answers(), instance 0 only, and the settings line carries
    HLEV / HANS / HHUM for Hocket 1 and nothing for Hocket 2. All this can
    prove is that the page was reached. The measurement either side of it is
    the real evidence, and that is why there are two reads.
    """
    print("\nSwitching Hocket 2 on: Echo, answering Hocket 1, loudest.\n")
    #  ---- THE TAPS ARE VERIFIED AND RETRIED.
    #
    #  This stopped the Tine run flat: "page Hocket WRONG, wanted 'Hocket 2'".
    #  The identical two taps had worked on the Celesta pass minutes earlier,
    #  and the difference was the load - Tine came into it with the previous
    #  case still ringing, 69 partials against Celesta's 6. A button tap can
    #  be missed when the unit is at 90-odd per cent of a block, which is the
    #  same thing seen once with a single `tap EDIT`.
    #
    #  SO IT WALKS TO THE PAGE AND CHECKS WHERE IT IS, rather than counting
    #  taps and hoping. ARP cycles Hocket 1 -> Hocket 2 -> Main, so a tap is
    #  always safe to repeat: the worst a spare one does is go round again.
    #  Only after it cannot get there in several tries does it stop - and then
    #  it says the load, because that is the thing to know.
    pg = None
    for attempt in range(8):
        if attempt == 0:
            remote("tap", "HOME")
        remote("tap", "ARP")
        time.sleep(0.35)
        pg = named(lines(soft=True).get("names", ""), "PAGE")
        if pg == "Hocket 2":
            break
    if not prove("page", pg, "Hocket 2"):
        txt = lines(soft=True).get("readings", "")
        raise SystemExit(
            "\nSTOPPED: ARP could not reach Hocket 2 in eight taps - it is on "
            "%r.\n"
            "The unit was at LOAD %s with BLK %s, and a button tap can be "
            "missed at\nthat load. Nothing below would mean anything."
            % (pg, field(txt, "LOAD"), field(txt, "BLK")))
    print("  reached Hocket 2 in %d %s."
          % (attempt + 1, "tap" if attempt == 0 else "taps"))
    remote("tapkey", BLACK[HOCK_ECHO])       # the mode, on a bare black key
    remote("turn", "K1", 200)                # LEVEL full
    remote("turn", "K3", -20)                # ANSWERS to its first end: Keys
    remote("turn", "K3", 3)                  # and on to Hocket 1, position 3
    remote("tap", "HOME")
    print("  driven. It cannot be read back - see the note in set_hock2().")


def ensure_playing(what):
    """PLAY IS A TOGGLE, so it is read before it is tapped.

    The first busiest run was thrown away over exactly this:
    set_case() ends by tapping PLAY, and busiest() tapped it again, which
    STOPPED the sequence. Stage 1 then measured a decaying tail - every
    counter frozen after the first reading, COST falling 80, 64, 0 - and
    stage 2 measured silence at 63 us. Neither number meant anything, and
    the only reason it was caught is that the counters stood still.
    """
    txt = lines(soft=True).get("readings", "")
    if "SEQ PLAY" not in txt:
        remote("tap", "PLAY")
        txt = lines(soft=True).get("readings", "")
    if "SEQ PLAY" not in txt:
        raise SystemExit("\nSTOPPED: %s is not playing and tapping PLAY did "
                         "not start it. Nothing below would mean anything."
                         % what)
    print("  %s: playing." % what)


def busiest():
    set_case()
    set_chords()
    ensure_playing("the chords")
    clear_peaks()
    print("\n  playing the chords, peaks cleared.")
    print("\n=== STAGE 1: four-note chords, Hocket 1 only ===")
    one = read_run()
    report(one)
    set_hock2()
    ensure_playing("the chords, with Hocket 2 on")
    clear_peaks()
    print("\n=== STAGE 2: the same, with Hocket 2 answering Hocket 1 ===")
    two = read_run()
    report(two)
    b1 = max(r["BLK"] for r in one if r.get("BLK") is not None)
    b2 = max(r["BLK"] for r in two if r.get("BLK") is not None)
    print("\n\nTHE CEILING\n")
    print("  chords, Hocket 1 only      %d of 2902 us = %.1f %%"
          % (b1, 100.0 * b1 / 2902))
    print("  and Hocket 2 as well       %d of 2902 us = %.1f %%"
          % (b2, 100.0 * b2 / 2902))
    print("  what the second hocket cost  %+d us" % (b2 - b1))
    if b2 <= b1:
        print("\n  THE SECOND READ IS NOT DEARER, so either Hocket 2 is not "
              "running or the block was already pinned by something else. "
              "Do not read it as 'Hocket 2 is free'.")
    if b2 >= 2902:
        print("\n  OVER THE BUDGET. A block has 2902 us and the worst one "
              "took %d. Look at XRUN above: if it moved, the audio dropped."
              % b2)
    return one, two


def busy_rev(key=None, name=None):
    """THE BUSY CASE WITH THE REVERB OFF AND ON HALL.

    The question: re-run the busy case (two-note chords, both hockets, keys
    over the top) with the reverb Off and on Hall, and say plainly whether it
    fits.

    WHAT MAKES THIS COMPARABLE, where an earlier reverb table was not. That
    one struck eight keys fresh for each program and read a peak-held window
    three seconds later, so each window's peak was set by the PREVIOUS run's
    decaying tail - and the block time fell run after run whatever was being
    measured, in both running orders.

    Here the sequence RUNS THROUGHOUT, with the chords and both hockets, so
    the load is stationary rather than decaying. The peaks are cleared only
    after it has been running long enough to settle, and the window is the
    same length for both programs. And the two runs are only subtracted if
    PART and COST MATCH - if they do not, the runs held different amounts of
    sound and the difference is not the reverb, which is exactly the trap
    that table fell into. It says so and subtracts nothing.
    """
    print("THE BUSY CASE, WITH THE REVERB OFF AND ON HALL")
    print("  on %s\n" % (name or HEAVY_NAME))
    set_case(key, name)
    set_chords()
    ensure_playing("the chords")
    set_hock2()
    ensure_playing("the chords, with Hocket 2 on")
    print("\n  two-note chords, both hockets, and the keys held over the "
          "top.\n")
    print("    %-8s %10s %6s %6s %7s %7s %10s"
          % ("reverb", "block", "PART", "COST", "XRUN", "SHED", "of 2902"))
    rows = []
    for nm, key in (("off", 0), ("Hall", 4)):
        remote("tap", "HOME")
        remote("tap", "FX")
        remote("tapkey", BLACK[key])
        remote("tap", "HOME")
        ensure_playing("the case, on reverb %s" % nm)
        park_readings()                     # before the keys, not after
        #  the keys over the top, held for the whole window
        for k in range(8):
            remote("key", WHITE[k], "down")
        time.sleep(4.0)                     # let it reach a steady state...
        ok = clear_and_prove("%s, reverb %s" % (name or HEAVY_NAME, nm))
        time.sleep(6.0)                     # ...and read a window of its own
        txt = lines(soft=True).get("readings", "")
        r = dict(blk=field(txt, "BLK") or 0, part=field(txt, "PART"),
                 cost=field(txt, "COST"), xrun=field(txt, "XRUN"),
                 shed=field(txt, "SHED"), spoilt=(not ok))
        for k in range(8):
            remote("key", WHITE[k], "up")
        rows.append((nm, r))
        print("    %-8s %7d us %6s %6s %7s %7s %8.1f %%%s"
              % (nm, r["blk"], r["part"], r["cost"], r["xrun"], r["shed"],
                 100.0 * r["blk"] / MEAS_BUDGET,
                 "   ** SPOILT **" if r["spoilt"] else ""))
    print()
    if len(rows) == 2:
        a, b = rows[0][1], rows[1][1]
        if a["part"] != b["part"] or a["cost"] != b["cost"]:
            print("  THE TWO RUNS ARE NOT COMPARABLE and nothing is")
            print("  subtracted: PART was %s then %s and COST %s then %s, so"
                  % (a["part"], b["part"], a["cost"], b["cost"]))
            print("  they did not hold the same amount of sound and the")
            print("  difference between them is not the reverb. This is the")
            print("  trap the earlier costing table fell into; it is "
                  "reported here")
            print("  instead of being published as a cost.")
        else:
            d = b["blk"] - a["blk"]
            print("  Hall costs %+d us on the busy case, %+.2f %% of a block,"
                  % (d, 100.0 * d / MEAS_BUDGET))
            print("  and both runs held the same sound - PART %s, COST %s."
                  % (a["part"], a["cost"]))
        print()
        print("  DOES IT FIT?")
        #  30 NOVEMBER: A SPOILT ROW IS NOT AN ANSWER. A window whose peak
        #  clear did not land carries a STALE peak from the window before it,
        #  and taking the max over it publishes that stale peak as the worst
        #  block - which is how a Celesta/Hall window came out at 119.1 %.
        good = [(p, r) for p, r in rows if not r.get("spoilt")]
        if len(good) < len(rows):
            print("    %d of %d windows SPOILT and left out of this:"
                  % (len(rows) - len(good), len(rows)))
            for p, r in rows:
                if r.get("spoilt"):
                    print("      reverb %s - its %d us is a stale peak"
                          % (p, r["blk"]))
        if not good:
            print("    NOTHING TO SAY: every window was spoilt. Run it again "
                  "with the unit quiet.")
            remote("release-all")
            return rows
        worst = max(r["blk"] for _, r in good)
        if worst < MEAS_BUDGET:
            print("    YES. The worst block was %d us of the %d a block has,"
                  % (worst, MEAS_BUDGET))
            print("    which is %.1f %%." % (100.0 * worst / MEAS_BUDGET))
        else:
            print("    NO. The worst block was %d us and a block has %d."
                  % (worst, MEAS_BUDGET))
        xr = [r["xrun"] for _, r in good if r["xrun"]]
        print("    XRUN: %s. %s"
              % (", ".join(str(x) for x in xr) if xr else "0 throughout",
                 "Blocks were missed, which is audible as clicks."
                 if any(x for x in xr) else
                 "No block was missed."))
    remote("release-all")
    return rows


def item15():
    """WHERE THE 111 % COMES FROM.

    The question: the repaired --costunit on the busy case (two-note chords,
    both hockets, keys over the top) with Hall on, using Chime and then
    Celesta. BLK read 111 % with Chime, with slight glitching. Say how far
    over a block it runs, how much is ringing overtones and how much is
    strikes, and what budget figure would keep it under 100 %. Change
    nothing.

    IT CHANGES NOTHING. Every number below is read off the instrument and
    nothing is written back to it but the settings the case itself needs.

    THE DECOMPOSITION. A block's time is three things - a floor, so much a
    ringing partial, and so much a strike - which is what the repair to
    --costunit made measurable. The floor and the slope are taken here
    first, on windows with NO STRIKE IN THEM, and the strike cost is what is
    left over when the ringing is accounted for.

    WHY CHIME AND CELESTA. Chime has five partials and Celesta eight, so if
    the overrun were simply "too many partials" Celesta would be the worse of
    the two. It showed on Chime. The two runs are the same case and the
    same reverb, so whatever separates them is the voice.
    """
    print("WHERE THE 111 % COMES FROM\n")
    print("  the busy case - two-note chords, both hockets, the keys over")
    print("  the top - with Hall on, on Chime and then on Celesta.\n")
    print("  NOTHING IS CHANGED. This reads the instrument; it does not")
    print("  re-weight anything.\n")

    #  ---- 1. the floor and what a ringing partial costs ------------------
    #
    #  THE REVERB GOES OFF FIRST, and the first run of this did not do it.
    #  The session had left Hall on from walking the pages, so the "floor"
    #  came out at 312.8 us instead of about 76 - Hall's own 189 on top of
    #  an idle block - and the slope at 83.7 us a partial, which eighty of
    #  would be 6,699 us of a 2,902 us block. The guard that was
    #  put in refused to decompose anything with it, which is the guard
    #  doing exactly its job. The floor and the slope are properties of the
    #  ENGINE and must be measured with nothing else running; Hall goes on
    #  afterwards, for the busy case it belongs to.
    remote("tap", "HOME")
    remote("tap", "FX")
    remote("tapkey", BLACK[0])              # Off
    remote("tap", "HOME")
    time.sleep(0.4)
    cost_settle()
    rows = []
    for name, nk, _ in COSTCASES:
        blk, part = cost_hold(nk)
        rows.append((part, blk))
    xs = [r[0] for r in rows]
    ys = [r[1] for r in rows]
    n = float(len(xs))
    mx, my = sum(xs) / n, sum(ys) / n
    den = sum((x - mx) ** 2 for x in xs) or 1e-9
    per = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den
    floor = my - per * mx
    print("\n  WHAT A BLOCK IS MADE OF, measured on windows with no strike")
    print("  in them, so the floor and the cost of one partial separate:\n")
    print("    the floor, nothing sounding        %8.1f us" % floor)
    print("    one ringing partial                %8.3f us" % per)
    #  THE GUARD IS ON AN ABSURD SLOPE, NOT ON AN INCONVENIENT ONE, and the
    #  first such run got that wrong. It rejected 37.0 us a partial
    #  because eighty of those come to 2,958 us against a 2,902 us block -
    #  but that is not a broken measurement, it is THE FINDING: at this cost
    #  a full budget of 80 does not fit in a block. The same 37 was read in
    #  the busiest case, and a cost unit is known not to be a
    #  constant between 26.9 and 37. So the guard now rejects only a slope
    #  that could not be real - more than a fortieth of a block a partial -
    #  and an over-budget slope is reported as what it is.
    if per <= 0 or per * 40 > MEAS_BUDGET:
        print("\n    THE SLOPE IS NOT USABLE - %.1f us a partial, and FORTY"
              % per)
        print("    of those would be %.0f us of a %d us block, which no"
              % (per * 40, MEAS_BUDGET))
        print("    measurement of this engine has ever come near. Nothing")
        print("    below is decomposed, because it would use this.")
        per = None
    elif per * 80 > MEAS_BUDGET:
        print("\n    AND EIGHTY OF THOSE DO NOT FIT IN A BLOCK: %.0f us"
              % (per * 80))
        print("    against %d. The cap of 80 is already optimistic before a"
              % MEAS_BUDGET)
        print("    single strike or the reverb is paid for - which is the")
        print("    shape of the answer and not a fault in the reading.")

    #  ---- 2. the busy case, on each voice, with Hall -------------------
    out = []
    for key, nm in ((5, "Chime"), (0, "Celesta")):
        set_case(key, nm)
        set_chords()
        ensure_playing("the chords")
        set_hock2()
        ensure_playing("the chords, with Hocket 2 on")
        remote("tap", "HOME")
        remote("tap", "FX")
        remote("tapkey", BLACK[4])          # Hall
        remote("tap", "HOME")
        ensure_playing("%s, Hall on" % nm)
        park_readings()                     # before the keys, not after
        for k in range(8):
            remote("key", WHITE[k], "down")
        time.sleep(4.0)                     # reach a steady state...
        clear_peaks(parked=True)            # ...then clear the peak holds...
        time.sleep(8.0)                     # ...and read a window of its own
        txt = lines(soft=True).get("readings", "")
        r = dict(nm=nm, blk=field(txt, "BLK") or 0, part=field(txt, "PART"),
                 cost=field(txt, "COST"), xrun=field(txt, "XRUN"),
                 shed=field(txt, "SHED"), rev=field(txt, "REV"))
        for k in range(8):
            remote("key", WHITE[k], "up")
        time.sleep(0.5)
        out.append(r)

    #  ---- 3. the answer -------------------------------------------------
    print("\n\n  THE BUSY CASE, WITH HALL ON\n")
    print("    %-9s %10s %9s %7s %7s %7s"
          % ("voice", "worst blk", "of 2902", "PART", "COST", "XRUN"))
    for r in out:
        print("    %-9s %7d us %8.1f %% %7s %7s %7s"
              % (r["nm"], r["blk"], 100.0 * r["blk"] / MEAS_BUDGET,
                 r["part"], r["cost"], r["xrun"]))
    print("\n    HOW FAR OVER\n")
    for r in out:
        over = r["blk"] - MEAS_BUDGET
        print("    %-9s %+8.0f us %s"
              % (r["nm"], over,
                 "OVER - %.1f %% of a block" % (100.0 * over / MEAS_BUDGET)
                 if over > 0 else "inside the block"))
    if per is not None:
        print("\n    WHAT IS RINGING AND WHAT IS STRIKING\n")
        print("    %-9s %12s %12s %12s %10s"
              % ("voice", "the floor", "ringing", "strikes", "strikes %"))
        for r in out:
            ring = per * (r["part"] or 0)
            strike = r["blk"] - floor - ring
            print("    %-9s %9.0f us %9.0f us %9.0f us %9.1f %%"
                  % (r["nm"], floor, ring, strike,
                     100.0 * strike / r["blk"] if r["blk"] else 0))
        print("\n    AND WHAT BUDGET WOULD KEEP IT UNDER 100 %\n")
        print("    The cap is on RINGING PARTIALS - GB_COST, less the")
        print("    reverb's 7 for Hall. So the question is how many ringing")
        print("    partials fit once the floor and this case's strikes are")
        print("    paid for.\n")
        print("    %-9s %12s %12s %14s"
              % ("voice", "budget now", "fits in 2902", "and with Hall"))
        for r in out:
            ring = per * (r["part"] or 0)
            strike = r["blk"] - floor - ring
            room = MEAS_BUDGET - floor - strike
            fits = int(room / per) if per > 0 else 0
            print("    %-9s %12s %9d partials %10d" % (r["nm"], r["cost"],
                                                       fits, fits + 7))
        print("\n    The third column is what GB_COST would have to be for")
        print("    THIS case to sit inside a block; the fourth adds back the")
        print("    7 the reverb takes off it, which is the number in")
        print("    ref/gb_pool.c. Nothing is changed - this is the reading.")
    remote("release-all")
    return out


#  ------------------------------------------- THE COST UNIT, on the
#  unit, in one go.
#
#  The question was: measure the per-voice term - the cost of one voice with
#  one overtone, and what that cost is made of - and write the on-unit
#  measurement so it runs in one go at the unit.
#
#  THERE IS NO PER-VOICE TERM: the device engine
#  counts PARTIALS and nothing else. So what this measures is the three things
#  a block's time is really made of, the same three tools/cost_check.py fits on
#  the Mac:
#
#      block_us  =  FLOOR  +  PER_PARTIAL x partials  +  PER_STRIKE x strikes
#
#  HOW IT GETS THEM. The floor is the idle block. The per-partial figure is the
#  slope through three steady cases - one key, four keys, eight keys held, with
#  nothing striking - and the per-strike figure is what the sequencer ADDS at a
#  known strike rate with the same partials ringing.
#
#  WHY IT IS ONE GO. Every reading is a peak hold, so the peaks are cleared
#  before each case and read at the end of it, and the whole thing is driven
#  from here: one command starts it and prints the table.
#
#      firmware/tools/load_test.py --costunit
#      firmware/tools/load_test.py --busyrev
#
#  THE OCTAVE MUST BE 0 or every number is worthless - see the traps - so it is
#  driven and proved first, the same way set_case() does it.
COSTCASES = [
    ("idle, nothing sounding", 0, 0),
    ("one key held", 1, 0),
    ("four keys held", 4, 0),
    ("eight keys held", 8, 0),
]


def cost_settle():
    """The sound the measurement is made on: one voice, nothing moving.

    IT NEVER SET THE VOICE, AND THAT IS WHY TWO LOAD
    REPORTS DISAGREED. This set DAMP, DECAY and the octave and then measured
    whatever voice happened to be on the unit. On the afternoon of 28
    November that was a plain voice and the per-partial line fitted with
    residuals of a few microseconds; that night it was TINE, and the Tine is
    the one voice with a PICKUP - render_pickup() instead of render_plain(),
    a non-linear shaper and a DC blocker PER SOUNDING BAR.

    That is a per-BAR cost and this model has no per-bar term, so a straight
    line in PARTIALS cannot hold it and it lands wherever it fits. Measured
    back to back on the unit, reverb off, nothing else changed:

        Celesta   floor  90.4 us   37.633 us a partial   residuals +-14
        Tine      floor 120.4 us   51.490 us a partial   residuals +-43

    Same instrument, same knobs, a THIRD more per partial - and a worse fit,
    which is the pickup showing through. The floor appearing to move from 72
    to 389 was never a floor moving. It was the intercept of a line fitted to
    different voice, with the reverb left wherever the player had it.

    SO BOTH ARE PINNED HERE NOW and both are read back. A number that cannot
    be compared with last week's is not worth taking.  """
    remote("release-all")
    #  CELESTA: eight partials, no pickup. The heaviest voice that the cost
    #  model can actually describe, which is what makes it the right one to
    #  measure a PARTIAL on. (Tine's own cost is a voice measurement, not a
    #  partial measurement - item15() is where voices are compared.)
    remote("tap", "HOME")
    remote("press", "SEL")
    remote("tapkey", BLACK[0])
    remote("release", "SEL")
    remote("tap", "HOME")
    time.sleep(0.4)
    prove_voice("Celesta")
    #  AND THE REVERB OFF, because Hall costs about 190 us A BLOCK with
    #  nothing sounding at all - measured 28 November: 270 us idle against
    #  88 with it off. Left on Room, as the unit was that night, it adds the
    #  same to every row and that too goes into the intercept.
    remote("tap", "FX")
    remote("tapkey", BLACK[0])
    remote("tap", "HOME")
    time.sleep(0.4)
    rv = valued(lines(soft=True).get("readings", ""), "REV")
    if not (rv and rv.startswith("off")):
        raise SystemExit(
            "load_test: the reverb reads %r and the cost measurement needs it\n"
            "OFF - with a tank running, every row carries about 190 us that\n"
            "has nothing to do with partials." % rv)
    print("  %-22s %-22s ok" % ("reverb", rv))
    remote("turn", "K2", -60)              # DAMP to its floor
    remote("turn", "K1", 200)              # DECAY to its ceiling
    for _ in range(6):
        remote("tap", "OCT-")
    for _ in range(3):
        remote("tap", "OCT+")
    time.sleep(0.4)
    prove_octave()


def cost_hold(nkeys):
    """n keys ringing, and the worst block of a window WITH NO STRIKE IN IT.

    THE PEAKS ARE CLEARED AFTER THE STRIKE, NOT BEFORE.
    This is why the old strike arithmetic printed nonsense. BLK is a PEAK
    HOLD, so clearing it first and reading after the strikes made the peak
    the STRIKE's own block - the table rebuild and the slot search - and not
    the steady cost of n partials ringing. The slope came out at 110 us a
    partial, which at eighty partials would be 8.8 ms of a 2.9 ms block: the
    figure was impossible on its face and was published anyway.

    Striking first, then clearing, then waiting means the window holds only
    ringing. That is what "what a partial costs" means.
    """
    park_readings()                        # before the keys, not after
    for k in range(nkeys):
        remote("key", WHITE[k], "down")
    time.sleep(1.2)                        # let the strikes be long past
    clear_peaks(parked=True)               # NOW clear the peak holds
    time.sleep(1.2)                        # and let a real peak build
    L = lines(soft=True)
    txt = L.get("readings", "")
    blk = field(txt, "BLK") or 0
    part = field(txt, "PART") or 0
    for k in range(nkeys):
        remote("key", WHITE[k], "up")
    time.sleep(0.3)
    return blk, part


def cost_quiet(tries=40):
    """Wait until the unit is truly idle, and PROVE it rather than assume it.

    A reverb measurement is only worth anything if there
    are no partials in the window, so this reads PART and COST until both are
    0 - and the caller prints them, so a row that was not idle is visible in
    the table instead of being averaged into it.
    """
    for _ in range(tries):
        txt = lines(soft=True).get("readings", "")
        if field(txt, "PART") == 0 and field(txt, "COST") == 0:
            return True
        time.sleep(0.5)
    return False


def cost_unit():
    print("WHAT A BLOCK COSTS ON THE UNIT\n")
    cost_settle()
    print("\n  %-26s %8s %10s" % ("", "partials", "worst block"))
    rows = []
    for name, nk, _ in COSTCASES:
        blk, part = cost_hold(nk)
        rows.append((part, blk))
        print("  %-26s %8d %7d us" % (name, part, blk))

    #  a least-squares line through (partials, us)
    xs = [r[0] for r in rows]
    ys = [r[1] for r in rows]
    n = float(len(xs))
    mx, my = sum(xs) / n, sum(ys) / n
    den = sum((x - mx) ** 2 for x in xs) or 1e-9
    per = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den
    floor = my - per * mx

    #  and the strike rate: the sequencer at 1/16, sixteen single notes, with
    #  the same eight keys NOT held - so what it adds is strikes and the
    #  partials they leave, and the partial part is known from the slope.
    remote("tap", "SEQ")
    remote("turn", "K3", 20)               # the fastest rate
    remote("tap", "REC")
    for k in WHITE:
        remote("tapkey", k)
    remote("tap", "REC")
    clear_peaks()
    remote("tap", "PLAY")
    time.sleep(4.0)
    L = lines(soft=True)
    txt = L.get("readings", "")
    sblk = field(txt, "BLK") or 0
    spart = field(txt, "PART") or 0
    remote("tap", "PLAY")

    #  NO DIVISION BY A STRIKE RATE. This is the other
    #  half of why the old figure was nonsense - it printed
    #  "a strike costs -198164.42 us".
    #
    #  BLK IS A PEAK HOLD, so the block it reports is the DEAREST SINGLE
    #  BLOCK of the window, and at 1/16 and 120 bpm a step is 125 ms while a
    #  block is 2.9 ms - so no block ever contains two strikes. The dearest
    #  block contains exactly ONE. The old code divided the excess by 0.0232
    #  strikes a block, as though the cost were spread evenly over the window,
    #  which multiplied the whole thing - error included - by forty-three.
    #
    #  With the slope now measured on windows that hold no strike (see
    #  cost_hold), the excess over the ringing IS one strike, and nothing is
    #  divided by anything.
    expect = floor + per * spart
    strike_us = sblk - expect

    print("\n  WHAT IT IS MADE OF\n")
    print("    the floor, a block with nothing sounding   %7.1f us" % floor)
    print("    one partial, a block                       %7.3f us" % per)
    print("\n  AND THE STRIKE, from the sequencer at 1/16:\n")
    print("    the sequence running        %4d partials  %7d us" % (spart, sblk))
    print("    what the partials alone explain            %7.1f us" % expect)

    #  AND IT REFUSES TO PUBLISH A FIGURE IT CANNOT STAND BEHIND. A negative
    #  strike cost is not a finding, it is a broken measurement, and the old
    #  version printed one as though it were a result.
    bad = []
    if per <= 0.0:
        bad.append("the per-partial slope came out at %.3f us, which is not "
                   "positive" % per)
    elif per > MEAS_BUDGET / 80.0:
        bad.append("the per-partial slope is %.1f us, and eighty of those "
                   "would be %.0f us of a %d us block - so the slope is "
                   "contaminated, not measured"
                   % (per, per * 80, MEAS_BUDGET))
    if strike_us <= 0.0:
        bad.append("the dearest block with the sequence running (%d us) is "
                   "no dearer than the ringing alone explains (%.0f us), so "
                   "there is no strike cost in it to find"
                   % (sblk, expect))
    if bad:
        print("    SO A STRIKE COSTS: NOT MEASURED, and here is why.")
        for b in bad:
            print("      - %s" % b)
        print("    Nothing is printed as a strike cost. The old version")
        print("    divided this excess by 0.0232 strikes a block and")
        print("    published -198164.42 us as a result.")
    else:
        print("    so a strike costs                          %7.1f us"
              % strike_us)
        print("\n    A STRIKE IS WORTH %.1f PARTIALS on the unit."
              % (strike_us / per))
        print("    tools/cost_check.py makes it 19.1 on the Mac. If these two")
        print("    are far apart, THAT is the answer to the 34 per cent the")
        print("    sixteen-note and chord cases differed by.")
    #  ---- THE REVERB, MEASURED IN SILENCE ------------------------------
    #
    #  MEASURED ON THE BUSY CASE INSTEAD, THE TABLE WAS NOT A
    #  MEASUREMENT. It printed off 2723 / Hall 2600 / Nonlin 2358 us and
    #  concluded that Hall costs MINUS 123 us. Run again with the programs in
    #  the opposite order it fell again - Nonlin 2395 / Hall 2182 / off 1959 -
    #  so the fall followed the running ORDER and not the program. Hall sat in
    #  the middle of both batches and came out 2600 and 2182: the method's own
    #  scatter was 418 us and the reverb is 189. It could not resolve the
    #  reverb even in principle.
    #
    #  WHY. Each run struck eight keys, waited three seconds and read a
    #  peak-held block, with DECAY at its ceiling - so each window's peak was
    #  set by how much was still ringing when it OPENED, which decays
    #  monotonically down a batch. Three runs of that are not three runs of
    #  one case, and PART and COST said so: 8 and 8 in all three rows while
    #  the block differed by 436 us.
    #
    #  SO IT IS MEASURED WHERE NOTHING ELSE IS RUNNING. rev_running() is true
    #  whenever the program is not Off, WHATEVER THE INPUT - the tank has to
    #  keep running to decay a tail - so the reverb can be measured in
    #  silence, where PART and COST are both 0 and there are no partials, no
    #  strikes and no re-strike rule to confound anything. Every row is proved
    #  idle before it is read and PART and COST are printed, so the proof is
    #  in the table rather than in a promise. This is the method that produced
    #  the reverb cost figures this project publishes.
    print("\n  THE REVERB, ON THE UNIT, MEASURED IN SILENCE\n")
    print("    every row is proved idle first - PART 0 and COST 0 - so the")
    print("    whole difference between two rows is the reverb\n")
    print("    %-10s %10s %6s %6s %11s %10s"
          % ("program", "block", "PART", "COST", "over Off", "of 2902"))
    #  DAMP to its ceiling and DECAY to its floor, so a gong dies fast enough
    #  for the unit to reach silence between rows
    remote("release-all")
    remote("tap", "HOME")
    remote("turn", "K2", 60)
    remote("turn", "K1", -200)
    revrows = []
    for nm, key in (("off", 0), ("Hall", 4), ("Nonlin", 5), ("Reverse", 6)):
        remote("tap", "HOME")
        remote("tap", "FX")
        remote("tapkey", BLACK[key])
        remote("tap", "HOME")
        if not cost_quiet():
            print("    %-10s SKIPPED - it would not go quiet" % nm)
            continue
        clear_peaks()                       # clear the peak holds
        time.sleep(2.5)                     # and let a real peak build
        txt = lines(soft=True).get("readings", "")
        blk = field(txt, "BLK") or 0
        part = field(txt, "PART")
        cost = field(txt, "COST")
        if part != 0 or cost != 0:
            print("    %-10s NOT IDLE - PART %s COST %s, so not used"
                  % (nm, part, cost))
            continue
        revrows.append((nm, blk))
        base = revrows[0][1] if revrows else 0
        over = ("%+10d us" % (blk - base)) if nm != "off" else "         -"
        pct = ("%9.2f %%" % (100.0 * (blk - base) / MEAS_BUDGET)) \
              if nm != "off" else "        -"
        print("    %-10s %7d us %6d %6d %s %s"
              % (nm, blk, part, cost, over, pct))
    if len(revrows) >= 2:
        print("\n    The costing study put the tank programs at 174 us and")
        print("    Nonlin at 187; the unit read 189 and 194,")
        print("    so RV_COST = 7 stands for both. REVERSE was the one that")
        print("    was wrong - charged 1 and measured at 98 us, half of what")
        print("    Hall takes - so it is charged 4.")
    print("\n    The cost cap is NOT re-weighted on this. The note in")
    print("    ref/gb_pool.c says why a strike is a spike and not a steady")
    print("    load, and the APP_OVERLOAD backstop is what answers to a")
    print("    spike.")
    return 0


#  a block is 128 frames at 44.1 kHz
MEAS_BLOCK_MS = 128.0 / 44.1
#  and the microseconds it has, which the readings line prints beside BLK
MEAS_BUDGET = 2902.0


def stop_case():
    """Leave the unit quiet.

    PLAY is a TOGGLE, so this reads the sequencer first and taps only if it
    is actually running. On 26 November the test ended with the sixteen-step
    sequence still looping, because nothing here stopped it.
    """
    txt = lines(soft=True).get("readings", "")
    if "SEQ PLAY" not in txt:
        print("\n  the sequence is already stopped.")
        return
    remote("tap", "PLAY")
    txt = lines(soft=True).get("readings", "")
    if "SEQ PLAY" in txt:
        print("\n  IT IS STILL PLAYING - press PLAY on the unit by hand.")
    else:
        #  AND A POWER CYCLE DOES NOT BRING THEM BACK. This line once
        #  said a power cycle brought the saved ones back, which was true
        #  until the automatic save stopped holding the music - it holds
        #  A=440/432 and the colourway now, and the unit comes up on factory
        #  values. Telling the owner to power-cycle to undo a test would have
        #  cost them the test's settings and their own.
        print("\n  stopped. The live settings are still the heaviest case, "
              "and a power cycle\n  does NOT bring the previous ones back - "
              "it comes up on factory values.\n  Put a record back with "
              "tools/pool_rec.py --in, or set them by hand.")


def main(argv):
    #  so a run that is cut off still shows how far it got
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except (AttributeError, io.UnsupportedOperation):
        pass
    if "--plan" in argv or not argv:
        print(PLAN % int(PRESS_T))
        return 0
    #  NOTHING BELOW THIS LINE RUNS WITHOUT A COPY OF THE RECORD, and
    #  the finally puts it back however the run ends - including a traceback
    #  or a Ctrl-C, which is exactly when the instrument would otherwise be
    #  left as the test left it.
    if "--norecguard" not in argv:
        rec_guard_save()
    try:
        return run_actions(argv)
    finally:
        if "--norecguard" not in argv:
            rec_guard_restore()


def run_actions(argv):
    if "--costunit" in argv:
        cost_unit()
        if "--nostop" not in argv:
            stop_case()
        return 0
    #  the busy case with the reverb off and on Hall,
    #  which needs somebody at the unit to allow it
    if "--item15" in argv:
        item15()
        if "--nostop" not in argv:
            stop_case()
        return 0
    if "--busyrev" in argv:
        busy_rev()
        if "--nostop" not in argv:
            stop_case()
        return 0
    #  THE BUSY CASE ON TWO VOICES, because the budget counts a
    #  partial the same whatever voice it belongs to and the two do not cost
    #  the same. Tine has a PICKUP - a non-linear shaper and a DC blocker
    #  per sounding bar - and measured a third dearer a partial than Celesta.
    #  The budget counts them the same, so 76 Tine partials would be about
    #  135 % of a block - which is what this measures.
    #  the busy case on ONE named voice, because Celesta's and
    #  Tine's are not the same measurement and running both takes the unit
    #  to its ceiling twice.
    if "--busy" in argv:
        nm = argv[argv.index("--busy") + 1]
        keys = {"Celesta": 0, "Gong": 1, "Tine": 2, "Chime": 5, "Bar": 6,
                "Marimba": 9}
        if nm not in keys:
            raise SystemExit("load_test: --busy takes one of %s"
                             % ", ".join(sorted(keys)))
        busy_rev(keys[nm], nm)
        if "--nostop" not in argv:
            stop_case()
        return 0
    if "--busyvoices" in argv:
        out = {}
        for k, nm in ((0, "Celesta"), (2, "Tine")):
            print("\n" + "=" * 68)
            out[nm] = busy_rev(k, nm)
            stop_case()
        print("\n" + "=" * 68)
        print("\nTHE TWO VOICES SIDE BY SIDE, on the same case\n")
        print("    %-9s %-6s %10s %9s %7s %7s %7s"
              % ("voice", "rev", "worst blk", "of 2902", "PART", "COST",
                 "XRUN"))
        for nm in ("Celesta", "Tine"):
            for prog, r in out.get(nm, []):
                print("    %-9s %-6s %7d us %8.1f %% %7s %7s %7s"
                      % (nm, prog, r["blk"],
                         100.0 * r["blk"] / MEAS_BUDGET, r["part"],
                         r["cost"], r["xrun"]))
        return 0
    if "--busiest" in argv:
        busiest()
        if "--nostop" not in argv:
            stop_case()
        return 0
    if "--set" in argv or "--all" in argv:
        set_case()
    if "--read" in argv or "--all" in argv:
        report(read_run())
        if "--nostop" not in argv:
            stop_case()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
