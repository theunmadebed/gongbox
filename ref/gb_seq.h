/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  THE SEQUENCER - a JX-3P, and nothing more.
 *
 *  Notes go in one step at a time, the way a Roland JX-3P does it: press REC,
 *  then play white keys, and each press becomes the next step. Any black key
 *  enters a rest. No ties - gongs are struck and ring, so there is nothing to
 *  hold across steps. The pattern is as long as what was played in, up to 128
 *  steps, which is the JX-3P's own ceiling. PLAY starts and stops it, and the
 *  white keys play over the top.
 *
 *  IT STORES KEY POSITIONS, NOT PITCHES. That is Gongbox's existing rule and
 *  it is the whole reason the sequencer is worth having on this instrument:
 *  ROOT, OCTAVE, the layout and RECAST all transform a pattern while it runs,
 *  because the pattern is sixteen positions on a board and the board is what
 *  those controls move.
 *
 *  WHAT IT IS NOT. It makes no sound and knows nothing about the pool: a step
 *  that falls due calls back with a bar number, and the layer above decides
 *  what that means. So this file is testable on the Mac on its own
 *  (tools/seq_check.py drives it against an independent model of the same
 *  specification), it can be driven from the audio render or from the UI
 *  frame, and hocket - which answers the sequence - can wrap the callback
 *  without this file knowing.
 *
 *  THE CLOCK IS IN FRAMES and the arithmetic is integer, with the remainder
 *  carried, so there is no drift however long it runs and no double anywhere
 *  near it: the chip emulates doubles in software and the build refuses an
 *  image that links one.
 */
#pragma once
#include <stdint.h>
/*  THE one division list, generated from gb_roll.js by tools/divisions.py:
    DIVNAMES, DIVTICKS, NDIV and STEP_TICKS. The sequencer's rate list IS the
    arp's and the band's, because an instrument with two different lists of
    note values is an instrument with a bug waiting in it.  */
#include "gb_divisions.h"

#define SEQ_MAX  128           /* the JX-3P's own ceiling */
#define SEQ_REST (-1)          /* what a black key enters */
/*  CHORDS. A step holds more than one note. While REC is held, every white
    key pressed before all of them are released lands on the SAME step, and
    the step closes when the LAST key lifts. One key pressed and released is a
    one-note step. A key over the limit inside one step is ignored rather than
    stealing a note or opening a step of its own.

    TWO NOTES A STEP, NOT FOUR, and a third key on the same step is ignored.
    This is a load limit, and the bluntest one there is: four-note chords on
    sixteen steps at 1/16 take the unit to 3021 us of a 2902 us block, and
    halving the notes a step halves what the sequencer alone can ask for. It
    also halves the pattern's memory, 128 steps x 2 bytes instead of x 4.

    NOTHING ELSE IN THE ENGINE KNOWS THE NUMBER. Every loop below runs to
    SEQ_NOTES, so this one line is the limit and "a third is ignored" falls
    out of the same loop that would ignore a fifth.  */
#define SEQ_NOTES 2
#define SEQ_PPQ  960           /* pulses a beat: the clock's own grid */

/*  ---- AND THE OCTAVE EVERY NOTE WAS PLAYED AT -------------------------
 *
 *  A recorded note carries its own octave, so a bass part and a line jammed
 *  an octave over it sit in one pattern and each comes back where it was
 *  played. The number stored is NOT the keys' octave: it is the keys' octave
 *  LESS the sequence's own OCTAVE at the moment the note went in, and what
 *  sounds is that difference PLUS the sequence's OCTAVE as it stands now.
 *
 *  WHY THE DIFFERENCE AND NOT THE OCTAVE ITSELF. Both halves of the ruling
 *  have to hold at once: a note comes back at the pitch it was played at with
 *  the OCTAVE knob where it was, AND the knob still moves the whole pattern.
 *  Storing the difference gives both with no second number to keep - and it
 *  makes ZERO mean "wherever the OCTAVE knob is", which is what every note of
 *  every pattern recorded before this existed loads as. That is the whole of
 *  the conversion: an old pattern has no octaves, its octaves read 0, and it
 *  sounds exactly as it did.
 *
 *  THE RANGE IS -6 TO +6 because the keys reach -3..+3 and the knob reaches
 *  -3..+3, so their difference reaches twice as far. It is clamped on the way
 *  in, here, rather than trusted from the panel.  */
#define SEQ_OCT_LO (-6)
#define SEQ_OCT_HI 6

void seq_init(void);

/* ---- recording: REC, then play ---------------------------------------- */
void seq_rec(int on);          /* REC on/off. Arming does NOT clear: the old pattern is
                                * replaced by the FIRST step that goes in (rec_armed), so
                                * arming and disarming with nothing played keeps it. REC
                                * is a TAP: one to start, another to lock. Nothing holds
                                * it. */
int  seq_recording(void);
void seq_rec_key(int bar);     /* a white key: it joins the step being built */
/*  AND THE SAME KEY WITH THE OCTAVE IT WAS PLAYED AT - see SEQ_OCT_LO above
    for what the number means. seq_rec_key() is this call at 0, which is "at
    the OCTAVE knob", so every older caller records what it always did.

    AND THE SAME KEY AT A DIFFERENT OCTAVE IS NOT THE SAME NOTE: the step
    takes it as a second note, where a repeat of the identical note at the
    identical octave is still ignored.  */
void seq_rec_key_o(int bar, int oct);
void seq_rec_lift(void);       /* the LAST white key lifted: the step closes */
void seq_rec_rest(void);       /* any black key: a rest, and it closes a chord */
void seq_clear(void);

/* ---- ADDING TO A PATTERN THAT IS ALREADY PLAYING ----------------------
 *
 *  The sequence keeps running and notes played go INTO it. The panel decides
 *  when that is happening - it is a gesture, not a state of the clock - and
 *  these three are what it needs. They are here rather than in the panel
 *  because the pattern is here: a second note store would be a second thing
 *  to save.
 */
/*  WHICH PATTERN STEP A NOTE PLAYED NOW BELONGS TO: the NEAREST step of the
    swung grid, early or late, with HUMAN left out of the choosing (it is a
    different amount every pass, so quantising to it would move the boundary
    every lap). An exact tie goes FORWARD, to the step not yet sounded. -1
    when nothing is running. It changes nothing, Drunk's own walk included. */
int  seq_snap_step(void);
/*  AND THE SAME ANSWER WITH THE DIRECTION OF THE SNAP: `forward` comes back 1
    when the step chosen is the one COMING and 0 when it is the one just
    heard. It decides whether the note has to be HELD for the rest of this
    pass - see seq_add_note_h(). seq_snap_step() is this call with the answer
    thrown away, so every older caller and tools/seq_check.py's model are
    unchanged.  */
int  seq_snap_step_d(int *forward);
/*  A NOTE INTO A STEP THAT IS ALREADY THERE: an empty step or a rest takes
    it, one note there becomes a two-note chord, and with two already the
    OLDER is replaced. Slot 0 is always the older, so the step shifts down
    rather than overwriting. A key already in that step is ignored, exactly
    as seq_rec_key() ignores it.  */
void seq_add_note(int step, int bar);
/*  AND WITH A HOLD. `hold` 1 keeps THIS note silent until the sequencer next
    arrives at the step, so a note snapped FORWARD is not struck a second time
    in the very pass it went in: the player hears the key, and the sequencer
    plays it from the next time round. The hold is dropped on arrival whether
    or not DENSITY lets the step sound, it travels with the note through the
    chord shift, and it suppresses the hocket answer with the note. It is not
    saved - it describes the pass, not the pattern. Pass `forward` from
    seq_snap_step_d() straight into it; seq_add_note() is this call with 0.  */
void seq_add_note_h(int step, int bar, int hold);
/*  AND WITH THE OCTAVE IT WAS PLAYED AT, which is the call the panel makes
    while ADD is lit: the note keeps its own register in a pattern recorded in
    another. seq_add_note_h() is this call at octave 0. The octave travels
    with the note through the chord shift, exactly as the hold does, and "a
    key already in the step" means the same key AT THE SAME OCTAVE.  */
void seq_add_note_ho(int step, int bar, int hold, int oct);
/*  THE LOOP LONGER, up to SEQ_MAX, by repeating `loop` steps from its start:
    8 to 16 is the loop twice, 8 to 12 the loop plus its first four. Under
    Forward with ROTATE 0 and DENSITY 100 that is the same thing only longer;
    under the rest it is not, because DENSITY drops by INDEX and the other
    eight directions walk a longer pattern differently. IT LEAVES THE CLOCK
    ALONE, which is why seq_load_pattern() cannot do this job.

    `loop` IS THE LENGTH THE LOOP HAD WHEN ADDING STARTED and not the current
    one: the knob grows a step a click, and a call that repeated the current
    length would copy step 0 over and over instead of the loop. 0 or out of
    range means the current length, which is right for a single call.  */
void seq_grow(int n, int loop);
/*  ONE LEVEL OF UNDO - the notes and the length. seq_mark() is called when
    adding starts and at no other time, so the copy outlives the adding and a
    hold on REC still works after it has stopped. seq_undo() returns 1 if
    there was a copy to put back, and leaves the clock running.  */
void seq_mark(void);
int  seq_undo(void);
int  seq_have_undo(void);

/*  ---- the Sequence page's second page ----------------------------------
    Three things that shape what is PLAYED without touching what was
    RECORDED - shortening never loses a step and turning it back up brings it
    back, because none of them writes to the pattern.

      STEPS     play only the first N of what was recorded; 0 is all of it
      DENSITY   drop whole steps, the same ones every pass. MONOTONIC: one
                fixed value a step, rolled once, and the knob is a threshold
                against it - so turning it up can never remove a step that
                was playing. A chord is one step and goes whole.
      DIR       0 forward, 1 backward, 2 back-and-forth (the ends appear
                once each, so four steps is a six-step cycle)  */
void seq_set_steps(int n);
int  seq_steps(void);
void seq_set_density(int pct);
int  seq_density(void);
void seq_set_dir(int d);        /* 0..8 - the nine shapes */
int  seq_dir(void);
#define SEQ_NDIRECTIONS 9      /* Forward .. Random; gb_seq.c names them */

/*  the Sequence page's second page, knobs 3 and 4.  */
void seq_set_rot(int r);       /* ROTATE: which recorded step plays first */
int  seq_rot(void);
/*  HUMAN on the sequence's timing, the hockets' own
    law and range. It only ever makes a step LATE - see human_late().  */
void seq_set_human(int pct);   /* 0 to 100 */
int  seq_human(void);
/*  ---- EIGHT SHAPES, AND A SPAN ------------------------------------------
 *
 *  The black-key choices are eight and the other three keys are not drawn:
 *  Off; Pulse, the first step of each span; Last, the last step of each span;
 *  Ramp up; Ramp down; Peak; Valley; Shuffle.
 *
 *  WHY THERE ARE EIGHT AND NOT MORE. Every 2nd, Every 3rd and Every 4th are
 *  three fixed divisions of one idea - accent one step in N - and SPAN is that
 *  N on a knob, reaching 2 to 16 where three keys reached 2, 3 and 4. First is
 *  the same shape with the span set to the whole sequence, and Offbeats is the
 *  last step of a two-step span. So each of those five is a position of Pulse
 *  or Last plus a SPAN, which is exactly what the converter in
 *  firmware/pool/app.c writes.
 *
 *  THE OLD CHOICES ARE NOT FORGOTTEN, THEY ARE RETIRED. Their stored numbers
 *  were positions in a longer list, and a stored list position is a permanent
 *  IDENTITY: ID_ACCENT in app.c keeps 1, 2, 3, 8 and 9 reserved for ever so
 *  they can never mean anything else, and Pulse and Last take 11 and 12 - the
 *  next two free.
 *
 *  SO THE NUMBERS BELOW ARE THE ENGINE'S OWN and are not what a preset holds.
 *  They are a tight 0..7 because they index a switch and a name table; the
 *  record's byte goes through ID_ACCENT.  */
#define SEQ_ACC_OFF     0
#define SEQ_ACC_PULSE   1      /* the first step of each span   */
#define SEQ_ACC_LAST    2      /* the last step of each span    */
#define SEQ_ACC_UP      3      /* ramp up across the span       */
#define SEQ_ACC_DOWN    4      /* ramp down                     */
#define SEQ_ACC_PEAK    5      /* swells to the middle and back */
#define SEQ_ACC_VALLEY  6      /* loud at both ends             */
#define SEQ_ACC_SHUF    7      /* scattered, as long as the span */
#define SEQ_NACC        8
/*  ---- SPAN: HOW MANY STEPS THE PATTERN LASTS BEFORE STARTING AGAIN.
 *
 *  2 to 16, one click per step, then ALL at the top, powering up on ALL,
 *  where ALL means the whole sequence as it plays - STEPS, direction, ROTATE
 *  and DENSITY all taken into account.
 *
 *  ALL IS 17 AND NOT 0, so that the stored byte climbs the way the knob does
 *  and the dial's arc is its own range. A zero-initialised field would then
 *  mean "span 0", which is why SEQ_ACC_SPAN_MIN is checked as well as the top
 *  in app.c's sv_unpack().
 *
 *  A SPAN THAT DOES NOT DIVIDE THE SEQUENCE IS WANTED, not merely allowed:
 *  the accents should drift against the sequence, and the span should count
 *  steps as they are played. That falls out of the arithmetic rather than
 *  being arranged - acc_weight_q12() counts the CLOCK step, which runs past the
 *  end of the pattern, so a span of 3 over a sequence of 8 puts its accent on
 *  steps 0, 3, 6, then 1, 4, 7, then 2, 5 and round again.  */
#define SEQ_ACC_SPAN_MIN 2
#define SEQ_ACC_SPAN_MAX 16
#define SEQ_ACC_SPAN_ALL 17
void seq_set_accent_span(int s);   /* MIN..MAX, or SEQ_ACC_SPAN_ALL */
int  seq_accent_span(void);
/*  NO ACCENT AT ALL, which is NOT the same thing as a weight.
 *
 *  It needs a value of its own because 4096 cannot carry both meanings. 4096
 *  is the MOST emphasised step of the shape and takes the full brightness
 *  lift, so if it also meant "there is no shape", the shape Off would lift
 *  every step: the whole instrument +1.5 dB an octave at the power-on AMOUNT
 *  of 50, on a page reading "Off", with a pow() per partial on every
 *  sequencer and hocket strike to do it, and a played key - which never goes
 *  through here - would not match a sequenced one.
 *
 *  SEQ_ACC_NONE crosses the hocket queue unchanged and seq_accent_parts()
 *  answers it with all three parts neutral.  */
#define SEQ_ACC_NONE    (-1)

void seq_set_accent(int a);    /* one of SEQ_ACC_* */
/*  ---- COLOUR: WHAT AN ACCENT IS MADE OF, 0 to 100.
 *
 *  One end brighter, the other ringing longer.
 *
 *  SEQ_ACC_COL_HOME IS 50, the middle of the knob, and it is the power-up
 *  value: it is the fixed mix the accent had before there was a knob, so an
 *  instrument out of the box and a preset saved without a COLOUR byte both
 *  sound as they did.
 *
 *  HOW IT MOVES. Brightness and ring are the two big parts of an accent (see
 *  seq_accent_parts). At 50 both are at the depth chosen by ear. At 0 the
 *  brightness is still full and the RING difference has gone, so an accent is
 *  purely a brighter strike and every step rings as DECAY says. At 100 the
 *  ring difference is full and the BRIGHTNESS has gone, so an accent is purely
 *  a step that rings on while the others are damped. Neither part is ever
 *  pushed past the depth it has at 50 - the knob takes one away rather than
 *  adding to the other - so COLOUR cannot make an accent louder or harsher,
 *  only decide which of the two it is.
 *
 *  THE LEVEL TERM IS NOT TOUCHED by it: the 1.9 dB is what makes an accent an
 *  accent rather than a filter sweep, and it is the same at every COLOUR.  */
#define SEQ_ACC_COL_HOME 50
/*  HOW FAR THE SHAPE GOES, 0 to 100. At 0 every shape is flat - the accent
    is made by holding the OTHER steps down, never by pushing above the
    sequence's LEVEL, so at 0 there is nothing to pull down by.  */
void seq_set_accent_amt(int a);
int  seq_accent_amt(void);
/*  SHUFFLE's scatter. RECAST on the accent page deals a new one.  */
void seq_recast_accent(uint32_t seed);
int  seq_accent(void);
/*  THE GAIN of the step now firing, 0 to 4096 - read inside the strike
    callback. 4096 is the LEVEL knob exactly and nothing ever exceeds it.  */
int  seq_fire_accent(void);
/*  the accent's three parts for a step of weight w_q12
    (0 .. 4096, what seq_fire_accent() returns) at AMOUNT amt (0 .. 100).

      lev_q12    the level, in 4096ths. Never below -3 dB of 4096.
      tilt_mdb   MILLIBELS PER OCTAVE on the overtones, signed: positive
                 brightens an accented step, negative dulls an unaccented
                 one. The note itself is never touched.
      ring_q12   a multiplier on the decay TIME, in 4096ths, at most 4096 -
                 so a step can be damped short but never rung longer than
                 DECAY.

    col        COLOUR, 0 to 100 - which of the two big parts an accent is
               made of. SEQ_ACC_COL_HOME is today's mix.

    Any of the three may be NULL. At amt 0, or at w SEQ_ACC_NONE (or any
    negative w), all three come back neutral: 4096, 0, 4096.

    NOT AT w 4096: 4096 is the MOST emphasised step of the shape and takes
    the full brightness lift. Only lev and ring are neutral there, which is
    what makes it easy to mistake for neutral. "There is no accent" is
    SEQ_ACC_NONE.  */
void seq_accent_parts(int w_q12, int amt, int col, int *lev_q12,
                      int *tilt_mdb, int *ring_q12);

/*  THE CLOCK STEP, which is what the hockets must count
    their swung delay from - NOT seq_pos(). seq_pos() is the pattern position
    after the direction and ROTATE; the swing is on the clock. The two agree
    only under Forward with ROTATE 0 and an even length. -1 when stopped.  */
int  seq_grid_step(void);

/*  SHUFFLE's order, the same every pass until this deals a new one.
    RECAST on the Sequence page's second page calls it.  */
void seq_recast_shuffle(uint32_t seed);
/*  RECAST on that page re-rolls which steps DENSITY drops, and nothing else */
void seq_recast_density(uint32_t seed);

/* ---- playing ----------------------------------------------------------- */
void seq_play(int on);         /* PLAY. Starting plays from step 0 */
int  seq_playing(void);
/*  MIDI CONTINUE and MIDI STOP. seq_play(0) is not stop -
    it zeroes the position with play_on, so a continue after it would start
    from the top. These two keep the position.  */
void seq_resume(void);         /* MIDI CONTINUE: play on from where it stopped */
void seq_pause(void);          /* MIDI STOP: stop where it is */
/*  AND THE PULSE RATE, FROM OUTSIDE. 0 goes back to BPM * SEQ_PPQ. The units
    are the internal ones - den = bpm * SEQ_PPQ - so there is one accumulator
    and not two; see EXT_DEN in gb_seq.c for why the rate is slaved and the
    pulse is not.  */
void seq_set_den(uint32_t den);
uint32_t seq_den(void);        /* what it is using, internal or external */

/* ---- the clock --------------------------------------------------------- */
void seq_set_sr(uint32_t hz);  /* the rate the frames below are counted in */
void seq_set_tempo(int bpm);   /* 40 to 240 */
void seq_set_swing(int pct);   /* 0 to 75: how late the off-beats are */
void seq_set_rate(int div);    /* an index into DIVNAMES: 1/4, 1/8, 1/16 ... Changing it
                                  WHILE PLAYING re-anchors the grid on the current
                                  position: the next step falls one NEW step from now,
                                  and no catch-up strikes are fired. */
int  seq_get_rate(void);
const char *seq_rate_name(void);

/*  n frames have passed. Calls strike(bar) for each step that falls due in
    them, in order, and never for a rest. Call it from wherever the frames are
    counted - the render, for exact time, or the UI frame, for a few
    milliseconds of jitter and no work in the audio interrupt.  */
void seq_advance(uint32_t n, void (*strike)(int bar));

/*  THE OCTAVE OF THE NOTE BEING STRUCK RIGHT NOW, read from INSIDE the strike
    callback - the same way seq_fire_accent() is read, and latched in the same
    place for the same reason. It is per NOTE and not per step, so a two-note
    chord of two octaves answers twice with two different numbers. Outside a
    strike it is whatever the last one left.  */
int  seq_fire_oct(void);

/* ---- what the screen shows --------------------------------------------- */
int  seq_len(void);            /* steps in the pattern */
int  seq_pos(void);            /* the step playing, or the one being recorded into */
int  seq_at(int i);            /* the FIRST bar at step i, or SEQ_REST */
int  seq_at_n(int i, int k);   /* bar k of step i, or SEQ_REST */
int  seq_oct_at(int i, int k); /* and the octave it was played at, 0 outside */
int  seq_notes_at(int i);      /* how many notes step i holds, 0 for a rest */
int  seq_full(void);           /* 1: recording stopped because 128 was reached */

/*  the whole pattern out and back in, so it can be saved
    and restored. dst must have room for SEQ_MAX * SEQ_NOTES bytes; the
    return is how many steps are in use, and seq_load_pattern() takes that
    count back. Loading stops a recording in progress.  */
int  seq_save_pattern(int8_t *dst, int max);
void seq_load_pattern(const int8_t *src, int n);
/*  AND THE OCTAVE PLANE BESIDE IT, the same SEQ_MAX * SEQ_NOTES shape, one
    signed octave a note. Two calls and not one because the two planes are
    saved into two places in the record - the bars where they have always
    been, the octaves in the bytes version 20 appended - and because
    seq_load_pattern() ON ITS OWN MUST GO ON MEANING "octaves 0": that is what
    makes a record written before version 20 load and sound as it did.  */
int  seq_save_octs(int8_t *dst, int max);
void seq_load_pattern_o(const int8_t *bars, const int8_t *octs, int n);
uint32_t seq_pulse(void);      /* pulses since PLAY: a step fires at most once in one */
