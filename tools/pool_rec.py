#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""THE WHOLE SAVED RECORD, OFF THE UNIT AND BACK ONTO IT.

    pool_rec.py --out FILE        read the record off the unit into FILE
    pool_rec.py --in FILE         put FILE back, and PROVE it by re-reading
    pool_rec.py --show            print what the unit holds, decoded a little
    pool_rec.py --selftest        the version gate, with no unit attached

THIS IS NOT PART OF WRITING FIRMWARE. The rule is: never restore the panel
after a write. The unit starts cold every time. Do not save the live panel
before a write on the owner's behalf and do not offer to stage it back.
Presets are the only thing that must survive an update. So --out is NOT a
write's pre-flight and --in is never sent after one. The unit coming back cold
is intended. What an update has to preserve is PRESETS, which are store
objects in flash and are nothing to do with this tool. See firmware/WRITES.md.

The job below is the one that remains: a TEST that records or changes settings.

THE LOAD TEST MUST NOT COST THE OWNER ANYTHING. An earlier version of it
recorded over a four-step sequence on a real instrument and the automatic save
kept the test's pattern. So before any test that records or changes settings,
read the whole saved record off the unit, pattern included, put it back
afterwards, and prove the restore by reading it back.

WHY NOT THE ANNOUNCE LINES. An earlier version put four settings back by
driving knobs and reading them off the names and knobs lines. It could not
put the PATTERN back, because no line carries it, and the pattern was the
thing that was lost. The record carries everything.

WHAT THE RECORD IS HAS CHANGED. It used to be what the automatic save
wrote AND what a preset is. The automatic save holds eight bytes now - A=440
or 432, and the colourway - so this record is a preset and this tool and
nothing else, and TWO THINGS FOLLOW:

  - THE HOCKET MODES ARE IN IT. They were not, and that was found out the
    hard way: 225 bytes went back byte for byte and the unit still
    read "HOCK Echo" where it had been left Off, because a mode was in the
    engine and in no record at all. load_test.py used to drive them back by
    hand; it checks them now.
  - AND A RESTORE NO LONGER OUTLIVES A POWER CYCLE. rec_apply() used to leave
    the automatic save to write the whole record back to flash. It writes
    nothing of the music now, so a restore is the live panel - which is what
    the load test's guard needs, and is also why the guard is still needed.

THE PROTOCOL, on the app's own channel (7D 47 42 - the screen reader's
belongs to fm1-base):

    F0 7D 47 42 04 <chunk> F7   say chunk <chunk> as "REC ver len chunk hex"
    F0 7D 47 42 05 <chunk> <two nibbles a byte, high first> F7   stage it
    F0 7D 47 42 06 F7           apply what is staged, through sv_unpack()
    F0 7D 47 42 07 F7           say "RECSTAT staged N applied N refused N len N"

NIBBLES AND NOT BYTES on the way in because SysEx data is seven-bit, and a
nibble a byte is simpler to be certain of than any packing. Hex on the way
out because the announce channel is TEXT, 240 characters of it - which is why
the record travels in chunks at all, and why the line says the length so this
tool and the firmware never have to agree in advance about how many there are.
That is what let the record grow from 225 bytes to 227 without
a line of this file changing.

IT CANNOT HALF-APPLY. sv_unpack() checks the magic, the version and the
length before it touches a setting, and this tool re-reads the record
afterwards and compares it byte for byte with what it sent.

Needs mido with python-rtmidi - the same venv as tools/fm1_install.py.
"""
import os
import re
import sys
import time

#  IMPORTED SOFTLY, because --selftest needs no MIDI and has to run in
#  tools/run_all_checks.py under the plain python3 on a Mac with nothing
#  plugged in. Everything else goes through open_fm1(), which says so.
try:
    import mido
except ImportError:
    mido = None

SR = [0x7D, 0x53, 0x52]                 # fm1-base's screen reader
GB = [0x7D, 0x47, 0x42]                 # the pool app's own channel
HELLO, SAY = 1, 16
OP_OUT, OP_STAGE, OP_APPLY, OP_STAT = 4, 5, 6, 7
CHUNK = 80                              # REC_CHUNK in pool/app.c
WHY = {
    "short": "a STAGE frame was lost on the way, which the record is not to "
             "blame for",
    "ambiguous": "the unit said refused, and this image has no `short` "
                 "counter - so a lost\n          frame and a bad record look "
                 "the same from here",
    "nothing": "no counter moved at all, so op 6 never arrived",
}
GB_MAGIC = (0x47, 0x42, 0x58, 0x31)     # 'G','B','X','1' - GB_SAVE_MAGIC

#  ---- WHICH RECORDS AN IMAGE WILL TAKE, AND WHAT IT DOES TO THEM.
#
#  This file was once refusing a record the firmware would have
#  ACCEPTED. The rule here was `fver == uver` - an exact match - and
#  sv_unpack()'s rule is this version OR the one before it, because
#  version 15 reads a version-14 record and converts it instead of
#  dropping it. So the tool would have said the unit's own record was
#  incompatible when it was not.
#
#  Which is the same fault three other tools here had:
#  a tool reporting its own rule as if it were the firmware's.
#
#  ACCEPTS maps an image's save version to every version it will take. The
#  LENGTH must still match exactly, which is sv_unpack()'s other check and
#  is what says the record's SHAPE is the one the image knows.
#
#  AND IT HAPPENED AGAIN, caught in a write's pre-flight rather than after
#  it. The image went to version 16 and this line
#  still said 15, so the tool would have refused the unit's OWN record - the
#  one copied off minutes earlier as the rollback - while the firmware would
#  have taken it and converted it happily. Same fault, same file.
#
#  The versions CHAIN in app.c now (14 -> 15 -> 16 -> 17), so they chain here.
#
#  AND THE LENGTH IS NO LONGER ONE NUMBER. Versions 14,
#  15 and 16 all wrote 227 bytes; version 17 writes 238, because eleven new
#  settings joined the record. The old rule here was `flen == ulen` - the
#  file's length against the UNIT's - and on a version-17 unit that would
#  have refused a 227-byte rollback, which is this file's own fault
#  for the third time. The length is checked against what the
#  FILE'S version wrote, which is sv_len_for() in app.c.
#  ---- AND IT HAD HAPPENED A FOURTH TIME, FOUND WHILE BUILDING VERSION 20.
#
#  The table above was written out by hand as {17: ..., 16: ..., 15: ...} and
#  the image went to 18 and then to 19 without it. `ACCEPTS.get(uver, (uver,))`
#  falls back to "this version only", so on a 1.8 unit - save version 19 -
#  this tool would have refused a version-17 or -18 record that the firmware
#  converts happily. The same fault as the three above, in the same table, for
#  the fourth time: a hand-written list of versions that has to be edited
#  every time the record moves.
#
#  SO IT IS NOT WRITTEN OUT ANY MORE. Every version from SAVE_VER_MIN upwards
#  accepts itself and every version back to the oldest that converts, which is
#  what app.c's chain actually does - `b[4] < GB_SAVE_VER_MIN` is its only
#  floor. There is nothing left here for a bump to forget.
#
#  THE LENGTHS STILL HAVE TO BE WRITTEN OUT, because a length is a fact about
#  records that exist and not a rule: 225, then 227 for 14 to 16, 238 for 17
#  to 19, and 334 from 20, where the pattern started carrying the octave every
#  note was played at. This is sv_len_for() in app.c and the two must agree.
SAVE_VER_MIN = 14
SAVE_VER_TOP = 20
ACCEPTS = {v: tuple(range(v, SAVE_VER_MIN - 1, -1))
           for v in range(SAVE_VER_MIN, SAVE_VER_TOP + 1)}
RECLEN = {13: 225, 14: 227, 15: 227, 16: 227,
          17: 238, 18: 238, 19: 238, 20: 334}

#  app.c, SHAPE_TOP[K0], SHAPE_STEPS, ACC_AMT_LO and the two offsets,
#  which are named constants there with compile-time assertions on them
#  because the first draft had the second one wrong by ten bytes.
SHAPE_TOP_FOLD, SHAPE_STEPS, ACC_AMT_LO = 80, 100, 20
SV_OFF_FOLD, SV_OFF_ACCAMT = 11, 58
#  TONE's dial, which is rev_knob[K3]
SV_OFF_TONE = 49
#  the accent SHAPE, and the eleven bytes appended after the
#  pattern. app.c asserts SV_OFF_ACCENT and SV_OFF_ACCSPAN at build time.
SV_OFF_ACCENT = 53
#  the span is the NINTH of the eleven appended bytes, so 227 + 8. Writing
#  the 235 out was the first thing this self-test got wrong - it read byte
#  237, which is the accent's HOCKET, and reported every span as 100.
SV_LEN_16 = 227
SV_OFF_ACCSPAN = SV_LEN_16 + 8


def _tone_table():
    """SV_TONE_15_TO_16, READ OUT OF app.c rather than written out again.

    The one thing this file must never do is carry its own copy of a rule the
    firmware owns - that is the fault the ACCEPTS note above describes, twice.
    So the 101 numbers come from the source that the image was built from, and
    if they cannot be found this tool refuses to guess.
    """
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    app = os.path.join(here, "pool", "app.c")
    try:
        src = open(app, encoding="utf-8").read()
    except OSError:
        raise SystemExit("pool_rec: cannot read %s, so TONE cannot be "
                         "converted" % app)
    m = re.search(r"SV_TONE_15_TO_16\[101\]\s*=\s*\{([^}]*)\}", src)
    if not m:
        raise SystemExit("pool_rec: no SV_TONE_15_TO_16 in app.c")
    t = [int(x) for x in re.findall(r"\d+", m.group(1))]
    if len(t) != 101:
        raise SystemExit("pool_rec: SV_TONE_15_TO_16 has %d entries, not 101"
                         % len(t))
    return t


def _trunc(n, d):
    """C integer division: toward zero, not toward minus infinity."""
    q = abs(n) // abs(d)
    return -q if (n < 0) != (d < 0) else q


def convert_14_to_15(rec):
    """What version 15's sv_unpack() makes of a version-14 record.

    Two bytes, because the record's SHAPE did not change - 227
    bytes either way - and only what two of its bytes MEAN did: FOLD's dial
    top went from 100 to 80, and the accent AMOUNT's dial floor from 0 to 20.
    The arithmetic is app.c's, line for line, including the truncation.
    """
    out = bytearray(rec)
    f = _trunc(rec[SV_OFF_FOLD] * 100, SHAPE_TOP_FOLD)
    out[SV_OFF_FOLD] = SHAPE_STEPS if f > SHAPE_STEPS else f
    d = _trunc((rec[SV_OFF_ACCAMT] - ACC_AMT_LO) * 100, 100 - ACC_AMT_LO)
    out[SV_OFF_ACCAMT] = 0 if d < 0 else (100 if d > 100 else d)
    out[4] = 15
    return bytes(out)


def convert_15_to_16(rec):
    """What version 16's sv_unpack() makes of a version-15 record.

    One byte: the reverb TONE knob's curve was re-aimed, so the same dial
    number means a different filter, and the table turns the old number into
    the new one that gives the same cutoff. The shape is unchanged again -
    227 bytes - so this is a change of MEANING, like 14 -> 15 before it.
    """
    out = bytearray(rec)
    t = rec[SV_OFF_TONE]
    out[SV_OFF_TONE] = _tone_table()[100 if t > 100 else t]
    out[4] = 16
    return bytes(out)


def _acc_table():
    """SV_ACC_16_TO_17 OUT OF app.c, for the same reason _tone_table() is.

    The accent's eleven old choices become eight, and five of them become a
    different shape AND a span. That mapping is the firmware's, so it is read
    from the source the image was built from rather than written out here.
    """
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    app = os.path.join(here, "pool", "app.c")
    try:
        src = open(app, encoding="utf-8").read()
    except OSError:
        raise SystemExit("pool_rec: cannot read %s, so the accent cannot be "
                         "converted" % app)
    m = re.search(r"SV_ACC_16_TO_17\[11\]\[2\]\s*=\s*\{(.*?)\n\};",
                  src, re.S)
    if not m:
        raise SystemExit("pool_rec: no SV_ACC_16_TO_17 in app.c")
    rows = [(int(a), 17 if b == "SEQ_ACC_SPAN_ALL" else int(b))
            for a, b in re.findall(r"\{\s*(\d+)\s*,\s*([A-Za-z_0-9]+)\s*\}",
                                   m.group(1))]
    if len(rows) != 11:
        raise SystemExit("pool_rec: SV_ACC_16_TO_17 has %d rows, not 11"
                         % len(rows))
    return rows


#  the eleven new bytes at their power-up values, in sv_pack()'s order: both
#  hockets' OCTAVE, SHIFT, CHANCE and REPEATS, then the accent's SPAN, COLOUR
#  and HOCKET. ref/gb_hock.h and ref/gb_seq.h name every one of them.
SV_NEW_HOME = [0, 0, 100, 0, 0, 0, 100, 0, 17, 50, 100]


def convert_16_to_17(rec):
    """What version 17's sv_unpack() makes of a version-16 record.

    THE FIRST CONVERSION THAT CHANGES THE RECORD'S SHAPE. 14 -> 15 and
    15 -> 16 re-scaled bytes that were already in place, 227 either side.
    This one appends ELEVEN - both hockets' four answer settings and the
    accent's SPAN, COLOUR and HOCKET - at the values that make a hocket and
    an accent exactly what they were before those bytes existed.

    AND THE ACCENT'S STORED NUMBER CHANGES MEANING WITH IT. It was a position
    in a list of eleven and is a permanent IDENTITY now; five of the eleven
    choices are a shape and a SPAN together, so the span is written here too.
    """
    out = bytearray(rec)
    acc = _acc_table()
    o = out[SV_OFF_ACCENT]
    if o >= 11:
        o = 0
    out[SV_OFF_ACCENT] = acc[o][0]
    new = list(SV_NEW_HOME)
    new[8] = acc[o][1]
    out += bytearray(new)
    out[4] = 17
    out[5] = len(out) & 0xFF
    return bytes(out)


def convert_to(rec, want):
    """A record carried forward to `want`, through every version in between."""
    out = bytes(rec)
    if out[4] <= 14 and want >= 15:
        out = convert_14_to_15(out)
    if out[4] <= 15 and want >= 16:
        out = convert_15_to_16(out)
    if out[4] <= 16 and want >= 17:
        out = convert_16_to_17(out)
    return out


def open_fm1():
    if mido is None:
        raise SystemExit(
            "pool_rec: mido is not installed for this python. Run it with the "
            "venv one:\n"
            "  \"$HOME/Library/CloudStorage/Dropbox/Music/Max MSP/"
            "fm1-amb-install/venv/bin/python\" tools/pool_rec.py ...")
    outs = [n for n in mido.get_output_names() if "FM-1" in n]
    ins = [n for n in mido.get_input_names() if "FM-1" in n]
    if not outs or not ins:
        raise SystemExit("pool_rec: no FM-1 on USB-MIDI")
    return mido.open_output(outs[0]), mido.open_input(ins[0])


def hello(out, inp):
    """The reader is off until something says hello, and a SAY goes nowhere
    while it is off (announce.c ann_say checks ann.on)."""
    out.send(mido.Message("sysex", data=SR + [HELLO, 1]))
    time.sleep(0.25)
    for _ in inp.iter_pending():
        pass


def ask(out, inp, data, secs=2.0):
    for _ in inp.iter_pending():
        pass
    out.send(mido.Message("sysex", data=data))
    t = time.time()
    while time.time() - t < secs:
        for m in inp.iter_pending():
            if (m.type == "sysex" and list(m.data[:3]) == SR
                    and len(m.data) > 4 and m.data[3] == SAY):
                return bytes(m.data[5:]).decode("latin1", "replace")
        time.sleep(0.01)
    return None


def read_record(out, inp):
    """Every chunk, in order, until the length the unit reported is covered."""
    data, ver, total, chunk = bytearray(), None, None, 0
    while True:
        s = ask(out, inp, GB + [OP_OUT, chunk])
        if s is None:
            #  THE LIKELY CAUSE IS THE FIRMWARE AND NOT THE CABLE. app_sysex()
            #  answers 1 to any frame on the GB channel whether it knows the
            #  op or not, so a firmware that predates op 4 takes it and
            #  says nothing at all - which looks exactly like silence.
            raise SystemExit(
                "pool_rec: no answer for chunk %d.\n"
                "          An image older than 1.35 has no op 4 and "
                "answers nothing,\n"
                "          which is indistinguishable from this end. Read "
                "the build stamp with\n"
                "          pool_say.py --names: 0.21 and earlier cannot do "
                "this." % chunk)
        m = re.match(r"REC (\d+) (\d+) (\d+) ([0-9a-f]*)\s*$", s.strip())
        if not m:
            raise SystemExit("pool_rec: chunk %d answered %r, which is not a "
                             "record line - is this firmware old enough not "
                             "to have op 4?" % (chunk, s[:80]))
        ver, total, got = int(m.group(1)), int(m.group(2)), int(m.group(3))
        if got != chunk:
            raise SystemExit("pool_rec: asked for chunk %d and got %d"
                             % (chunk, got))
        hexs = m.group(4)
        if len(hexs) % 2:
            raise SystemExit("pool_rec: chunk %d came back with an odd number "
                             "of hex digits (%d) - the line was cut"
                             % (chunk, len(hexs)))
        data += bytes.fromhex(hexs)
        if len(data) >= total:
            break
        if not hexs:
            raise SystemExit("pool_rec: chunk %d is empty and only %d of %d "
                             "bytes have arrived" % (chunk, len(data), total))
        chunk += 1
    if len(data) != total:
        raise SystemExit("pool_rec: the unit said %d bytes and sent %d"
                         % (total, len(data)))
    return ver, bytes(data)


def counts(stat):
    """(applied, refused, short) out of a RECSTAT line, or None.

    ALL THREE, AND AS A TRIPLE, because every decision here is about which of
    them MOVED - and reading one of them as an absolute is the bug this
    replaces. On 29 November `refused` was 1 from a failed send earlier in the
    run, so a later send that APPLIED PERFECTLY was reported as refused: the
    record went on, the unit was right, and the tool said it had not taken.

    `short` needs an image from 29 November or later; older ones print four
    fields and it comes back None, which every caller treats as "not known".
    """
    if not stat:
        return None
    ap = re.search(r"applied (\d+)", stat)
    rf = re.search(r"refused (\d+)", stat)
    sh = re.search(r"short (\d+)", stat)
    if not ap:
        return None
    return (int(ap.group(1)),
            int(rf.group(1)) if rf else None,
            int(sh.group(1)) if sh else None)


def rose(before, after, i):
    """Did field i move? None either side means "cannot tell", which is not
    the same as "no" and is never treated as one."""
    if before is None or after is None:
        return None
    if before[i] is None or after[i] is None:
        return None
    return after[i] > before[i]


def verdict(before, after):
    """What one send did, from the three counters either side of it.

      "applied"    it is on the unit
      "refused"    the record arrived whole and was turned down. Final.
      "short"      a frame was lost. Retry.
      "ambiguous"  refused rose on an image that has no `short` counter, so
                   there is NO WAY from here to tell a lost frame from a bad
                   record. Retry, and say that is what is happening.
      "nothing"    op 6 never arrived. Retry.

    AMBIGUOUS IS THE CASE THAT MATTERS TODAY, and it is not hypothetical:
    0.25-p25-fresh-pick is on a real unit and it predates the `short`
    counter, so every lost frame on it reports as `refused`. A tool that
    called that final would give up on a good record - which is precisely the
    29 November failure. Retrying costs one more send; being wrong costs the
    restore.
    """
    if rose(before, after, 0):
        return "applied"
    knows_short = (after is not None and after[2] is not None)
    if rose(before, after, 1):
        return "refused" if knows_short else "ambiguous"
    if rose(before, after, 2):
        return "short"
    return "nothing"


def send_once(out, inp, rec):
    for chunk in range((len(rec) + CHUNK - 1) // CHUNK):
        part = rec[chunk * CHUNK:(chunk + 1) * CHUNK]
        body = []
        for b in part:
            body += [(b >> 4) & 0x0F, b & 0x0F]
        out.send(mido.Message("sysex", data=GB + [OP_STAGE, chunk] + body))
        time.sleep(0.05)
    out.send(mido.Message("sysex", data=GB + [OP_APPLY]))
    time.sleep(0.40)
    return ask(out, inp, GB + [OP_STAT])


def write_record(out, inp, rec, tries=4):
    """Send it, and keep sending it until the unit says it APPLIED one.

    THREE OUTCOMES AND THEY NEED DIFFERENT ANSWERS. Returns
    (ok, stat, why) where ok is True only if `applied` rose.

      applied rose   it is on the unit. Stop.
      short rose     a STAGE frame was lost, or op 6 arrived before the last
                     one. The record is fine. RETRY.
      refused rose   the record arrived whole and sv_unpack() turned it down -
                     magic, version, length or a range check. Retrying sends
                     the same bytes to the same checks. STOP.
      nothing rose   op 6 never arrived at all. RETRY.

    WHAT THIS REPLACES, and both halves were wrong. It read `applied` as a
    delta (right) but `refused` as an ABSOLUTE (wrong), so a send that applied
    perfectly was reported as refused whenever an earlier send in the same
    boot had failed - which is exactly what happened on 29 November. And it
    treated every `refused` as final, so the dropped frame during the busy
    case - which the firmware could only report as `refused` back then - made
    it give up on a record that went on first time the moment the unit was
    quiet.

    THE FIRMWARE HAD TO CHANGE FOR THIS TO BE POSSIBLE. Until 29 November a
    lost frame and a bad record were the same counter, so no tool could have
    chosen correctly between retrying and stopping.
    """
    before = counts(ask(out, inp, GB + [OP_STAT]))
    stat, v = None, "nothing"
    for n in range(tries):
        stat = send_once(out, inp, rec)
        after = counts(stat)
        v = verdict(before, after)
        if v == "applied":
            return True, stat, v
        if v == "refused":
            return False, stat, v
        if n + 1 < tries:
            print("pool_rec: the apply did not take (%s)\n"
                  "          %s - sending it again"
                  % (stat or "no RECSTAT", WHY[v]))
            time.sleep(0.6)
        before = after if after else before
    return False, stat, v


def version_trouble(uver, ulen, rec, path):
    """Can THIS unit take this record? Asked before a byte is sent.

    THIS FILE ONCE SENT A VERSION-14 RECORD TO A VERSION-13 IMAGE
    and said READ BACK AND IT DOES NOT MATCH - 26 bytes differ of 227. That
    was true and it told nobody anything. What had happened was that the unit
    REFUSED THE WHOLE RECORD - RECSTAT said `refused 1 len 225` - and touched
    nothing, which was the only thing that mattered and the one thing the
    message did not say. The 26 bytes were the two inserted mode bytes
    shifting the pattern along and some of it landing on itself.

    So the version is settled FIRST. The unit states its own in every REC
    line, so this costs nothing but the read that --in does anyway, and the
    answer is an instruction rather than a byte count.

    Returns the message to print, or None if the record is one this unit
    could take.
    """
    if len(rec) < 6:
        return ("pool_rec: %s is %d bytes. A record is at least six."
                % (path, len(rec)))
    if rec[:4] != bytes([GB_MAGIC[0], GB_MAGIC[1], GB_MAGIC[2], GB_MAGIC[3]]):
        return ("pool_rec: %s does not start with 'G','B','X','1', so it is "
                "not a Gongbox record.\n          Nothing has been sent."
                % path)
    fver, flen = rec[4], len(rec)
    #  this image's version, or any older one it converts - see ACCEPTS - at
    #  the length THAT version wrote, which from version 17 is no longer the
    #  unit's own length
    if (flen == RECLEN.get(fver, ulen)
            and fver in ACCEPTS.get(uver, (uver,))):
        return None
    msg = ("pool_rec: THIS UNIT CANNOT TAKE THIS RECORD, and NOTHING HAS "
           "BEEN SENT.\n"
           "          the unit runs save version %d, and its record is %d "
           "bytes\n"
           "          %s is save version %d, %d bytes\n"
           % (uver, ulen, path, fver, flen))
    msg += ("\n          sv_unpack() checks the version and the length before "
            "it touches a\n"
            "          setting, so the unit would drop the whole thing - "
            "which is correct,\n"
            "          and is not something to work around.\n")
    if fver > uver:
        msg += ("\n          THE IMAGE IS THE OLD ONE. Flash the image that "
                "uses version %d\n"
                "          first, and send this file after it." % fver)
    elif fver < uver:
        msg += ("\n          THE RECORD IS THE OLD ONE. Convert it first:\n"
                "            firmware/tools/rec_13to14.py --in %s --out "
                "NEW.rec\n"
                "          and send NEW.rec. The converter only knows 13 -> "
                "14; a record\n"
                "          older than that has no path forward and the "
                "settings go back by\n"
                "          hand." % path)
    else:
        msg += ("\n          Same version, different length - which should "
                "not be possible and\n"
                "          means one of the two was built from a tree that "
                "changed the record\n"
                "          without changing GB_SAVE_VER.")
    return msg


def selftest():
    """version_trouble(), with no unit and no MIDI.

    IT IS CHECKED HERE because the cost of it being wrong is asymmetric: a
    guard that wrongly ALLOWS costs one confusing message, and a guard that
    wrongly REFUSES means the settings cannot be put back at all and the
    only copy is on disk looking fine. The failure above proved the
    refusing path against the live unit; this proves the allowing one, which
    cannot be tried until an image is already flashed.
    """
    def rec(ver, n):
        b = bytearray(n)
        b[0:4] = b"GBX1"
        b[4] = ver
        b[5] = n & 0xFF
        return bytes(b)

    fails = []
    #  ---- THE COUNTER DELTAS, which is where 29 November's two bugs were.
    #  (before, after, what it should conclude). `before` carries a non-zero
    #  `refused` on purpose in the third case: that is the exact state that
    #  made a perfect send report itself as refused.
    print("  the three counters, read as DELTAS\n")
    print("  %-46s %-10s %s" % ("", "says", "wanted"))
    deltas = [
        ((0, 0, 0), (1, 0, 0), "applied", "a clean first send"),
        ((3, 1, 2), (4, 1, 2), "applied", "applied rose, refused already 1"),
        ((0, 1, 0), (1, 1, 0), "applied", "29 Nov: applied, refused stale"),
        ((0, 0, 0), (0, 1, 0), "refused", "the record was turned down"),
        ((0, 0, 0), (0, 0, 1), "short",   "a frame was lost"),
        ((0, 0, 0), (0, 0, 0), "nothing", "op 6 never arrived"),
        ((0, 0, None), (0, 0, None), "nothing", "an image with no `short`"),
        #  THE ONE THAT MATTERS TODAY: 0.25 is on the unit and has no `short`,
        #  so a lost frame reports as refused. Calling that final is the 29
        #  November failure; it must come back AMBIGUOUS and be retried.
        ((0, 0, None), (0, 1, None), "ambiguous", "refused, image has no `short`"),
        ((0, 1, 0), (0, 2, 0), "refused", "refused rose, and the image knows"),
    ]
    for b, a, want, nm in deltas:
        got = verdict(b, a)
        print("  %-46s %-10s %s%s"
              % (nm, got, want, "" if got == want else "   ** WRONG **"))
        if got != want:
            fails.append("%s: read as %s, wanted %s" % (nm, got, want))
    print()

    cases = [
        #  unit ver, unit len, the file,      must it be allowed?
        (13, 225, rec(13, 225), True,  "a version-13 record to a 0.23 unit"),
        (14, 227, rec(14, 227), True,  "a version-14 record to a 0.25 unit"),
        (13, 225, rec(14, 227), False, "version 14 to a 0.23 unit - 29 Nov"),
        (14, 227, rec(13, 225), False, "version 13 to a 0.25 unit"),
        (14, 227, rec(14, 225), False, "same version, wrong length"),
        (14, 227, b"\x00" * 227, False, "227 bytes that are not a record"),
        (14, 227, b"GBX", False, "three bytes"),
        #  ---- AND THE ONE THIS FILE GOT WRONG. Version 15
        #  CONVERTS a version-14 record rather than dropping it, so refusing
        #  it here would have called the unit's own record incompatible with
        #  the image he had just flashed. The rule was `fver == uver`.
        (15, 227, rec(15, 227), True,  "a version-15 record to a 1.0 unit"),
        (15, 227, rec(14, 227), True,  "version 14 to a 1.0 unit - CONVERTED"),
        (15, 227, rec(13, 225), False, "version 13 to a 1.0 unit - too old"),
        (15, 227, rec(14, 225), False, "version 14 at the WRONG LENGTH"),
        (14, 227, rec(15, 227), False, "version 15 to a 0.28 unit"),
        #  ---- AND THE ONE THIS FILE WOULD HAVE GOT WRONG
        #  AGAIN. A version-17 unit's record is 238 bytes and a rollback
        #  copy is 227, so `flen == ulen` would have refused the only copy of
        #  those settings - the same failure as the two above, a third
        #  time. The LENGTH has to be checked against
        #  what the FILE's version wrote.
        (17, 238, rec(17, 238), True,  "a version-17 record to a 1.4 unit"),
        (17, 238, rec(16, 227), True,  "version 16 to a 1.4 unit - CONVERTED, "
                                       "and SHORTER than the unit's"),
        (17, 238, rec(15, 227), True,  "version 15 to a 1.4 unit - two hops"),
        (17, 238, rec(14, 227), True,  "version 14 to a 1.4 unit - three"),
        (17, 238, rec(16, 238), False, "version 16 at version 17's LENGTH"),
        (17, 238, rec(17, 227), False, "version 17 at version 16's LENGTH"),
        (17, 238, rec(13, 225), False, "version 13 to a 1.4 unit - too old"),
        (16, 227, rec(17, 238), False, "version 17 to a 1.2 unit"),
        #  ---- AND THE FOURTH TIME, which is the one this table was
        #  rewritten for. A 1.8 unit is save version 19 and the table said
        #  nothing about 19, so every one of these three was refused.
        (19, 238, rec(19, 238), True,  "a version-19 record to a 1.8 unit"),
        (19, 238, rec(18, 238), True,  "version 18 to a 1.8 unit - the fourth "
                                       "time this table was wrong"),
        (19, 238, rec(14, 227), True,  "version 14 to a 1.8 unit - five hops"),
        #  ---- AND VERSION 20, where the record is 334 bytes because every
        #  recorded note now carries the octave it was played at. A rollback
        #  copy taken off a 1.8 unit is 238 bytes and MUST still be allowed:
        #  that is the whole reason the length is checked against the FILE'S
        #  version and not the unit's.
        (20, 334, rec(20, 334), True,  "a version-20 record to a 1.9 unit"),
        (20, 334, rec(19, 238), True,  "version 19 to a 1.9 unit - the "
                                       "rollback copy off the purple unit"),
        (20, 334, rec(14, 227), True,  "version 14 to a 1.9 unit - six hops"),
        (20, 334, rec(19, 334), False, "version 19 at version 20's LENGTH"),
        (20, 334, rec(20, 238), False, "version 20 at version 19's LENGTH"),
        (20, 334, rec(13, 225), False, "version 13 to a 1.9 unit - too old"),
        (19, 238, rec(20, 334), False, "version 20 to a 1.8 unit"),
    ]
    print("  %-42s %-9s %s" % ("", "allowed?", "wanted"))
    for uv, ul, r, ok, nm in cases:
        got = version_trouble(uv, ul, r, "X.rec") is None
        print("  %-42s %-9s %s%s"
              % (nm, "yes" if got else "no", "yes" if ok else "no",
                 "" if got == ok else "   ** WRONG **"))
        if got != ok:
            fails.append(nm)
    #  AND THE MESSAGE HAS TO SAY WHICH DIRECTION IT IS, because "cannot take
    #  this record" with no instruction is the message this guard replaced.
    up = version_trouble(13, 225, rec(14, 227), "X.rec")
    dn = version_trouble(14, 227, rec(13, 225), "X.rec")
    if "Flash the image" not in up:
        fails.append("an old IMAGE is not told to flash")
    if "rec_13to14" not in dn:
        fails.append("an old RECORD is not told to convert")

    #  ---- AND THE CONVERSION ITSELF, against the firmware's own numbers.
    #
    #  These four are lifted from pool/tests/convert10.txt, which asserts them
    #  against the C. Two implementations of one piece of arithmetic agreeing
    #  is the point: this one decides whether a read-back is called a success,
    #  and if it drifted from app.c it would start calling good writes bad.
    print("\n  the version-14 -> 15 conversion, against convert10.txt's "
          "numbers\n")
    print("  %-34s %-10s %s" % ("", "says", "wanted"))
    conv = [
        ("FOLD dial 50", SV_OFF_FOLD, 50, 62),
        ("FOLD dial 100 - above the new top", SV_OFF_FOLD, 100, 100),
        ("AMOUNT dial 50", SV_OFF_ACCAMT, 50, 37),
        ("AMOUNT dial 10 - below the floor", SV_OFF_ACCAMT, 10, 0),
    ]
    for nm, off, was, want in conv:
        r = bytearray(rec(14, 227))
        r[off] = was
        got = convert_14_to_15(bytes(r))[off]
        print("  %-34s %-10s %s%s"
              % (nm, got, want, "" if got == want else "   ** WRONG **"))
        if got != want:
            fails.append("%s converts to %d, wanted %d" % (nm, got, want))
    if convert_14_to_15(rec(14, 227))[4] != 15:
        fails.append("the conversion does not re-stamp the version byte")

    #  ---- 15 -> 16, AND THE CHAIN ----------------------------------------
    tt = _tone_table()
    print("  version 15 -> 16, the reverb TONE's dial:")
    for was in (0, 20, 50, 83, 100):
        r = bytearray(rec(15, 227))
        r[SV_OFF_TONE] = was
        got = convert_15_to_16(bytes(r))[SV_OFF_TONE]
        print("  %-34s %-10s %s%s"
              % ("TONE dial %d" % was, got, tt[was],
                 "" if got == tt[was] else "   ** WRONG **"))
        if got != tt[was]:
            fails.append("TONE %d converts to %d, wanted %d"
                         % (was, got, tt[was]))
    if convert_15_to_16(rec(15, 227))[4] != 16:
        fails.append("the 15 -> 16 conversion does not re-stamp the version")

    #  a version-14 record carried ALL THE WAY to 16 goes through both, and
    #  the chain is what keeps the no-update-wipes-presets rule true of the
    #  release after next and not just of this one
    r = bytearray(rec(14, 227))
    r[SV_OFF_FOLD], r[SV_OFF_ACCAMT], r[SV_OFF_TONE] = 50, 50, 20
    c = convert_to(bytes(r), 16)
    print("  14 -> 16 in one go: FOLD %d, AMOUNT %d, TONE %d, version %d"
          % (c[SV_OFF_FOLD], c[SV_OFF_ACCAMT], c[SV_OFF_TONE], c[4]))
    if (c[4], c[SV_OFF_FOLD], c[SV_OFF_ACCAMT], c[SV_OFF_TONE]) \
            != (16, 62, 37, tt[20]):
        fails.append("a version-14 record does not chain to 16 correctly")

    #  and the gate takes all three on a version-16 image
    for fv, ok in ((16, True), (15, True), (14, True), (13, False)):
        got = fv in ACCEPTS.get(16, (16,))
        if got != ok:
            fails.append("a version-%d record is %s by a version-16 image"
                         % (fv, "taken" if got else "refused"))
    #  ---- 16 -> 17, THE FIRST ONE THAT CHANGES THE SHAPE -----------------
    print()
    print("  version 16 -> 17, the record's shape and the accent's eleven "
          "old choices\n")
    at = _acc_table()
    c = convert_16_to_17(rec(16, SV_LEN_16))
    print("  %-34s %-10s %s" % ("227 bytes become", len(c), 238))
    if len(c) != 238 or c[4] != 17 or c[5] != 238:
        fails.append("16 -> 17 gives %d bytes, version %d, length byte %d - "
                     "wanted 238, 17, 238" % (len(c), c[4], c[5]))
    if list(c[SV_LEN_16:]) != [0, 0, 100, 0, 0, 0, 100, 0,
                               at[0][1], 50, 100]:
        fails.append("the eleven appended bytes are %s and not the power-up "
                     "values" % list(c[SV_LEN_16:]))
    print("  %-34s %-10s %s"
          % ("the eleven appended", " ".join(str(x) for x in c[SV_LEN_16:]),
             "0 0 100 0 0 0 100 0 17 50 100"))
    for o in range(11):
        r = bytearray(rec(16, SV_LEN_16))
        r[SV_OFF_ACCENT] = o
        g = convert_16_to_17(bytes(r))
        got = (g[SV_OFF_ACCENT], g[SV_OFF_ACCSPAN])
        print("  %-34s %-10s %s%s"
              % ("accent %d becomes shape/span" % o, "%d/%d" % got,
                 "%d/%d" % at[o], "" if got == at[o] else "   ** WRONG **"))
        if got != at[o]:
            fails.append("accent %d converts to %s, and app.c's table says %s"
                         % (o, got, at[o]))
    #  and the whole chain, 14 all the way to 17
    r = bytearray(rec(14, 227))
    r[SV_OFF_FOLD], r[SV_OFF_ACCAMT], r[SV_OFF_TONE] = 50, 50, 20
    r[SV_OFF_ACCENT] = 9           # Offbeats, which becomes Last at span 2
    c = convert_to(bytes(r), 17)
    print("  14 -> 17 in one go: FOLD %d, AMOUNT %d, TONE %d, accent %d at "
          "span %d, %d bytes, version %d"
          % (c[SV_OFF_FOLD], c[SV_OFF_ACCAMT], c[SV_OFF_TONE],
             c[SV_OFF_ACCENT], c[SV_OFF_ACCSPAN], len(c), c[4]))
    if (c[4], len(c), c[SV_OFF_FOLD], c[SV_OFF_ACCAMT], c[SV_OFF_TONE],
            c[SV_OFF_ACCENT], c[SV_OFF_ACCSPAN]) != (17, 238, 62, 37,
                                                     tt[20], at[9][0],
                                                     at[9][1]):
        fails.append("a version-14 record does not chain to 17 correctly")
    for fv, ok in ((17, True), (16, True), (15, True), (14, True),
                   (13, False)):
        got = fv in ACCEPTS.get(17, (17,))
        if got != ok:
            fails.append("a version-%d record is %s by a version-17 image"
                         % (fv, "taken" if got else "refused"))
    if _trunc(-1000, 80) != -12:
        fails.append("_trunc floors instead of truncating, so it is not C")
    print()
    for f in fails:
        print("  FAIL  " + f)
    if fails:
        return 1
    print("PASS  the three counters are read as deltas and a lost frame is "
          "told from a\n      refusal (or called ambiguous where the image "
          "cannot say); a record the\n      unit cannot take is refused "
          "before a byte is sent, one it can take is\n      allowed - "
          "INCLUDING a version-14 record to a 1.0 unit, which this\n"
          "      file used to refuse - the conversion matches the firmware's "
          "own numbers,\n      and the message says which way round it is")
    return 0


def main(argv):
    #  BEFORE open_fm1(), because the self-test needs no unit and must run in
    #  the check suite on a Mac with nothing plugged in.
    if "--selftest" in argv:
        return selftest()
    out, inp = open_fm1()
    hello(out, inp)

    if "--out" in argv:
        path = argv[argv.index("--out") + 1]
        ver, rec = read_record(out, inp)
        open(path, "wb").write(rec)
        print("pool_rec: %d bytes, version %d -> %s" % (len(rec), ver, path))
        return 0

    if "--in" in argv:
        path = argv[argv.index("--in") + 1]
        rec = open(path, "rb").read()
        #  THE UNIT'S OWN VERSION FIRST, and this read is not an extra cost:
        #  --in needs the record afterwards anyway to prove the restore.
        uver, before = read_record(out, inp)
        bad = version_trouble(uver, len(before), rec, path)
        if bad:
            print(bad)
            return 1
        ok, stat, why = write_record(out, inp, rec)
        print("pool_rec: sent %d bytes. %s" % (len(rec), stat or "no RECSTAT"))
        if not ok:
            if why in ("refused",):
                print("pool_rec: THE UNIT REFUSED IT, and nothing on it was "
                      "touched.\n"
                      "          The whole record arrived - the version and "
                      "the length matched - and\n"
                      "          sv_unpack() turned it down on a RANGE check: "
                      "a field is outside\n"
                      "          what its own control can reach. Retrying "
                      "sends the same bytes to\n"
                      "          the same checks. Read the file with --show "
                      "and compare it with a\n"
                      "          fresh --out.")
            else:
                print("pool_rec: IT DID NOT GO ON, and nothing on the unit "
                      "was touched.\n"
                      "          %s.\n"
                      "          That happens when the unit is busy - on 29 "
                      "November it was at 92 %%\n"
                      "          of a block with the sequencer playing. STOP "
                      "THE SEQUENCE, let it go\n"
                      "          quiet, and run this again."
                      % WHY.get(why, "it was not applied"))
            return 1
        #  AND PROVE IT, which is the half that is easy to skip: read it
        #  back and compare.
        _, back = read_record(out, inp)
        #  ---- AND IF IT WAS CONVERTED, THE BYTES THAT COME BACK DIFFER ON
        #  PURPOSE. A version-14 record sent to a version-15 image is
        #  re-scaled by sv_unpack() and re-packed at 15, so three bytes MUST
        #  change - the version, FOLD and the accent AMOUNT - and a
        #  byte-for-byte comparison would call a perfectly good write a
        #  failure. So the thing compared is what the conversion should have
        #  produced, worked out with app.c's own arithmetic.
        want, note = rec, ""
        if rec[4] != uver:
            want = convert_to(rec, uver)
            bits = []
            if rec[SV_OFF_FOLD] != want[SV_OFF_FOLD]:
                bits.append("FOLD %d -> %d" % (rec[SV_OFF_FOLD],
                                               want[SV_OFF_FOLD]))
            if rec[SV_OFF_ACCAMT] != want[SV_OFF_ACCAMT]:
                bits.append("the accent AMOUNT %d -> %d"
                            % (rec[SV_OFF_ACCAMT], want[SV_OFF_ACCAMT]))
            if rec[SV_OFF_TONE] != want[SV_OFF_TONE]:
                bits.append("the reverb TONE %d -> %d"
                            % (rec[SV_OFF_TONE], want[SV_OFF_TONE]))
            note = ("\n          It was CONVERTED on the way in, version %d "
                    "to %d: %s,\n          on the dial. The sound is the "
                    "same; the numbers had to move\n          because the "
                    "dials were re-scaled."
                    % (rec[4], uver, ", ".join(bits) if bits else
                       "no dial moved"))
        if back == want:
            print("pool_rec: read back and IDENTICAL - the unit is as it was,"
                  "\n          pattern included." + note)
            return 0
        n = sum(1 for i in range(min(len(want), len(back)))
                if want[i] != back[i]) + abs(len(want) - len(back))
        where = [i for i in range(min(len(want), len(back)))
                 if want[i] != back[i]][:8]
        print("pool_rec: READ BACK AND IT DOES NOT MATCH - %d bytes differ "
              "of %d,\n          at offset%s %s.\n"
              "          The unit has NOT been put back as it was.%s"
              % (n, len(want), "" if len(where) == 1 else "s",
                 ", ".join(str(i) for i in where), note))
        return 1

    if "--show" in argv:
        ver, rec = read_record(out, inp)
        print("version %d, %d bytes" % (ver, len(rec)))
        print("magic %s, ver byte %d, length byte %d"
              % (rec[:4].decode("latin1"), rec[4], rec[5]))
        print(" ".join("%02x" % b for b in rec))
        return 0

    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
