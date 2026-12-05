/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  HOCKET - the second player. It answers both the sequence and the keys, and
 *  it has an off, which is how the unit starts.
 *
 *  WHAT IT IS HERE, AND WHY IT IS SMALL. The second player could have been a
 *  bank of sixteen voices with its own alloy, pan, STRANGE, DECAY and HUMAN -
 *  a second instrument. The keys, the sequence and hocket share ONE sound
 *  instead, which leaves the thing itself: A DELAYED STRIKE ON A DIFFERENT
 *  BAR, a fixed amount under, slightly late each time like a person.
 *
 *  THE FIRST FOUR MODES ARE FOUR MAPS OVER KEY POSITIONS:
 *
 *      Echo        your note again, by the other player
 *      Interlock   the next bar UP by position, wrapping from 16 to 1
 *      Shadow      the next bar DOWN, wrapping from 1 to 16
 *      Pair        the bar in the same place on the other hand, 17 - n,
 *                  so 1 answers 16 and 8 answers 9
 *
 *  They count KEYS and never pitches, and Pair never answers a bar with its
 *  own note. Counting keys is what makes each layout give the same mode a
 *  different shape, and that is the design: it is not to be tidied into pitch
 *  order.
 *
 *  AN ANSWER IS NEVER ANSWERED. Only a note the player or the sequencer
 *  played goes through hock_note(); what falls due comes out of the callback
 *  and goes straight to the pool, so there is no feedback to run away.
 *
 *  IT MAKES NO SOUND and knows nothing about the pool, exactly as the
 *  sequencer does not: tools/hock_check.py drives it against an independent
 *  model of the four maps and of the clock. INTEGER THROUGHOUT, with the
 *  remainder carried, because the chip emulates doubles in software and the
 *  build refuses an image that links one - velocities are in 4096ths.
 */
#pragma once
#include <stdint.h>
#include "gb_divisions.h"

#define HOCK_MAX   32          /* answers in flight at once */
/*  A SECOND HOCKET: the same code run with its own settings, not a second
    implementation. So there is one gb_hock.c and two sets of the values it
    reads. The plain calls below act on hocket 0, which is what ref/gb_ref.c
    and every test written against one hocket expect; the _i calls take the
    instance. The CLOCK and the BOARD are shared, because the tempo, the
    swing, the step length and the tuning belong to the instrument and not to
    a hocket.  */
#define HOCK_N 2
#define HOCK_NK    16          /* bars */

/*  THE DELAY IS IN STEPS, and never milliseconds, so that it follows both
 *  TEMPO and the sequence's RATE.
 *
 *  THAT IS WHY. The default is half a step, so that the answer lands in the
 *  gap, and an absolute note value puts it in the middle of the gap at ONE
 *  rate only - a 1/32 is half of a 1/16 step but a quarter of a 1/8 one.
 *  Counted in steps, half a step is the middle of the gap at every rate and
 *  every tempo, which is what kotekan wants.
 *
 *      1/2   1     1 1/2   2     3     4     steps
 *        1   2       3     4     6     8     HALVES of a step
 *
 *  The list is held in halves so that 1 1/2 needs no fractions. A step's own
 *  length comes from the layer above through hock_set_step(), in the same
 *  sixteenths-of-a-beat ticks the division list uses - hocket does not need to
 *  know the sequencer exists, only how long a step is.
 *
 *  AND THE KEYS USE THE SAME STEP: there is one step length, and a key and a
 *  sequencer step are answered at the same multiple of it.
 */
#define HOCK_NDLY  6
/*  ---- the second page's four ---------------------------------------------
    OCTAVE  -2..+2, applied once and not per repeat
    SHIFT   -7..+7 SCALE STEPS, stacking on each repeat, folded by octaves
            if it runs off the end so the answer stays in key
    CHANCE  0..100, rolled separately for every answer including each repeat
    REPEATS 0..3 extra answers, each 7/10 the level of the one before  */
#define HOCK_OCT_MAX   2
#define HOCK_SHIFT_MAX 7
#define HOCK_REPS_MAX  3
/*  THE FOUR POWER-UP VALUES, NAMED.
 *
 *  At 0 / 0 / 100 / 0 these four do nothing at all - no octave, no shift,
 *  always sounding, no repeats - which is how a hocket behaves when they are
 *  not set. They are named in one place rather than three because THREE
 *  pieces of code have to agree on them: app_init(), which sets the panel at
 *  boot; sv_unpack(), which fills them in when it reads a record older than
 *  the four fields; and pre_read()'s restride, which fills them into an older
 *  bank's slots. An old preset only loads sounding as it did if all three use
 *  the same numbers, and a literal 100 written out three times is how that
 *  stops being true.  */
#define HOCK_OCT_HOME    0
#define HOCK_SHIFT_HOME  0
#define HOCK_CHANCE_HOME 100
#define HOCK_REPS_HOME   0
#define HOCK_DLY_DEFAULT 0     /* half a step: the middle of the gap */
#define HOCK_STEP_DEFAULT 4    /* a 1/16, the sequencer's own default */
extern const char *const HOCK_DLYNAMES[HOCK_NDLY];
extern const int HOCK_DLYHALVES[HOCK_NDLY];

/*  WHICH SOURCE IT ANSWERS - the ANSWERS knob: fully left the keys only,
 *  middle both, fully right the sequence only.  */
enum { HOCK_FROM_KEYS = 0, HOCK_FROM_BOTH, HOCK_FROM_SEQ, HOCK_NFROM };

/*  ELEVEN MODES, which fills the Hocket page's black keys exactly. The first
 *  five count KEY POSITIONS; the six after them count PITCH, which is a
 *  different thing on every layout.
 *
 *      Off
 *      Echo         your note again
 *      Interlock    the next bar UP by position, wrapping
 *      Shadow       the next bar DOWN, wrapping
 *      Pair         the bar opposite, 17 - n
 *      Step up      the next NOTE of the scale
 *      Step down    the note below
 *      Third up     two scale notes up
 *      Third down   two scale notes down
 *      Octave up    the same bar, an octave higher
 *      Octave down  and lower
 *
 *  WHAT HAPPENS OUTSIDE THE SIXTEEN NOTES.
 *  A pitch index p and p + (notes in an octave) are the same note an octave
 *  apart, so a target off either end of the board is FOLDED BACK BY OCTAVES
 *  until it is on the board, and the answer is struck that many octaves away.
 *  Step up from the top note is therefore struck on a key an octave BELOW
 *  and shifted an octave up, so it sounds at its own true pitch - the right
 *  note, not silence and not a wrong one. Only if no key
 *  holds the folded pitch at all is the answer dropped, which happens on
 *  Twins, where eight pitches cover the sixteen keys; hock_lost() counts it.
 *
 *  Octave up and down need no pitch on the board: at SHIFT 0 they are the same
 *  bar with the frequency doubled or halved, which is always available. WITH A
 *  SHIFT they move along the scale FROM that octave and fold like any other
 *  mode - Octave up with SHIFT +1 answers the next scale note an octave up,
 *  and the repeats climb a degree at a time. The mode's own octave and the
 *  OCTAVE knob are each added once and never stack on a repeat.
 */
enum { HOCK_OFF = 0, HOCK_ECHO, HOCK_INTERLOCK, HOCK_SHADOW, HOCK_PAIR,
       HOCK_STEP_UP, HOCK_STEP_DN, HOCK_THIRD_UP, HOCK_THIRD_DN,
       HOCK_OCT_UP, HOCK_OCT_DN, HOCK_NMODE };

void hock_init(void);
void hock_clear(void);                 /* drop every answer waiting */

/* ---- what it is doing -------------------------------------------------- */
void hock_set_mode(int m);             /* HOCK_OFF .. HOCK_PAIR */
int  hock_mode(void);
const char *hock_mode_name(int m);

/* ---- the clock and the amount ------------------------------------------ */
void hock_set_sr(uint32_t hz);         /* the rate the frames are counted in */
void hock_set_tempo(int bpm);          /* 40 to 240 */
void hock_set_delay(int i);            /* 0 to HOCK_NDLY-1, in steps */
int  hock_get_delay(void);
const char *hock_delay_name(void);
/*  how long a STEP is, in sixteenths of a beat - DIVTICKS[rate] from the
    layer above. Changing the sequence's rate changes the answer's delay with
    it, which is the point of counting in steps.  */
void hock_set_step(int ticks);
int  hock_get_step(void);
/*  the answer's own level, in 4096ths of the note that caused it. 0 is
    silent, so fully down really does turn the second player off.  */
void hock_set_level_q12(int q12);
int  hock_get_level_q12(void);
/*  which source it answers, and how much timing wobble: 0 is exactly on the
    grid, 100 is the full 8 per cent either way.  */
void hock_set_answers(int from);
int  hock_get_answers(void);
void hock_set_human(int pct);
int  hock_get_human(void);

/*  SWING, and the answers ride the same swung grid as the sequence.
 *
 *  A delay counted as a fixed number of frames cannot do that: against a
 *  swung grid a whole-step answer does not land on the next step and a
 *  half-step answer is nowhere near the middle of the gap. At SWING 75, a
 *  1/16 rate and 120 bpm the gaps alternate 7579 and 3445 frames, and a fixed
 *  delay puts a half step after an ODD step at 80 per cent of the actual gap -
 *  nearly on top of the next note - while a whole step after an odd step
 *  OVERSHOOTS the next step by 60 per cent of a gap.
 *
 *  So the landing is worked out ON the grid:
 *
 *    a WHOLE number of steps lands exactly where that later swung step falls;
 *    a HALF step lands in the true middle of the ACTUAL gap, long or short.
 *
 *  It needs to know which step of the grid the note belongs to, because the
 *  swing depends on whether that step is an odd one - see hock_note().  */
void hock_set_swing(int pct);
int  hock_get_swing(void);

/* ---- playing ----------------------------------------------------------- */
/*  THE BOARD, which the pitch modes need and the engine owns: the pitch index
    under each of the sixteen keys, and how many notes the tuning has in an
    octave. Pushed by the layer above whenever the board is rebuilt.  */
void hock_set_board(const int *pitch_of_key, int notes_per_octave);

/*  WHICH BAR this mode answers bar `bar` with, and how many octaves away:
    1 if there is an answer, 0 if there is none. Pure, so a test and the
    screen can both ask without playing a note.  */
int  hock_answer(int bar, int *abar, int *aoct);
/*  the same thing for the five position modes, kept because it reads well in
    a test: the bar alone, or -1. It returns -1 for the pitch modes, whose
    answer depends on the board.  */
int  hock_answer_of(int bar);
/*  a note the player or the sequencer played. `from_seq` is 1 for a step the
    sequencer fired and 0 for a key, and the ANSWERS knob decides which of
    those get answered.

    `step` is which step of the swung grid the note belongs to - the
    sequencer's own step for a step it fired, and the step the clock is in for
    a key played by hand, so that a key is answered on the same swung grid.
    Pass -1 when no grid is running, and the delay is then the plain unswung
    one.  */
/*  the third argument is a HALF-STEP grid position - 2*step, or 2*step+1 for
    something that fell half a step after a swung step - and -1 when the
    sequence is not running. It is doubled rather than a plain step number so
    that an answer which landed on a half step can say so, which is what
    Hocket 2 needs when it answers Hocket 1.  */
void hock_note(int bar, int from_seq, int gpos);
/*  the same, carrying the ACCENT of the note that caused
    it in 4096ths. 4096 is no accent and is what hock_note() passes, so the
    keys are unchanged. The gain rides the queue beside the hocket's own LEVEL
    rather than being folded into it, so a chain of hockets passes one accent
    through instead of multiplying their LEVEL knobs together.  */
void hock_note_a(int bar, int from_seq, int gpos, int accw_q12);
/*  n frames have passed: calls strike(bar, vel, oct, from_seq) for each answer
    that falls due. Call it from the render, beside the sequencer.

    oct is the octave shift the mode asked for. from_seq says WHAT IS BEING
    ANSWERED - 1 a step the sequencer fired, 0 a key - and it is carried all
    the way from hock_note() to here because a hocket answers in the REGISTER
    of what it is answering: an answer to a key sits in the keys' octave, an
    answer to a sequence note sits in the sequence's own OCTAVE knob. The
    register belongs to the layer above - hocket knows nothing about octaves
    beyond its own two modes - so all this file has to do is remember which
    player it is answering, and say so.  */
void hock_advance(uint32_t n,
                  void (*strike)(int bar, int vel_q12, int oct, int from_seq));

/* ---- what the screen shows --------------------------------------------- */
/*  THE SAME CALLS, ON A CHOSEN HOCKET. hock_note_i(1, ...) hands a note to
    hocket 2; hock_advance_i(1, ...) runs its clock. An index outside 0 and
    HOCK_N-1 is clamped to 0 rather than running off the end.  */
void hock_clear_i(int i);
void hock_set_mode_i(int i, int m);
int  hock_mode_i(int i);
void hock_set_delay_i(int i, int d);
int  hock_get_delay_i(int i);
const char *hock_delay_name_i(int i);
void hock_set_level_q12_i(int i, int q12);
int  hock_get_level_q12_i(int i);
void hock_set_answers_i(int i, int from);
int  hock_get_answers_i(int i);
void hock_set_human_i(int i, int pct);
void hock_set_oct_i(int i, int v);     /* -HOCK_OCT_MAX .. +HOCK_OCT_MAX */
void hock_set_shift_i(int i, int v);   /* scale steps, -7 .. +7 */
void hock_set_chance_i(int i, int v);  /* 0 .. 100 */
void hock_set_reps_i(int i, int v);    /* 0 .. HOCK_REPS_MAX */
int  hock_oct_i(int i);
int  hock_shift_i(int i);
int  hock_chance_i(int i);
int  hock_reps_i(int i);
int  hock_get_human_i(int i);
void hock_note_i(int i, int bar, int from_seq, int gpos);
void hock_note_ai(int i, int bar, int from_seq, int gpos, int accw_q12);
/*  AND WITH THE ANSWERED NOTE'S OWN OCTAVE, which a recorded sequence note
    carries from save version 20. It is CARRIED AND NOT APPLIED: this file
    adds nothing to it, hock_answer_noct() hands it back at the strike, and
    the app adds it to the mode's own shift and the sequence's OCTAVE there -
    the one place that already knows what the keys are doing. The pairs
    without it pass 0.  */
void hock_note_ao(int bar, int from_seq, int gpos, int accw_q12, int noct);
void hock_note_aoi(int i, int bar, int from_seq, int gpos, int accw_q12,
                   int noct);

/*  the half-step grid position of the answer being struck right now, read
    INSIDE the strike callback. -1 when there is no grid. This is what the app
    hands to Hocket 2 so that it can answer an answer on the grid.  */
int32_t hock_answer_gpos(void);
/*  the accent WEIGHT of the answer being struck right now - read inside the
    strike callback and handed to the next hocket. A weight, not a gain: this
    file applies it to nothing.  */
int32_t hock_answer_accw(void);
/*  and the OCTAVE OF THE NOTE BEING ANSWERED, read the same way and for the
    same reason: an answer to a recorded note sits in that note's register,
    and the app hands this straight on when it feeds Hocket 2 so the chain
    keeps it. 0 for an answer to a key.  */
int32_t hock_answer_noct(void);
void hock_advance_i(int i, uint32_t n,
                    void (*strike)(int bar, int vel_q12, int oct,
                                   int from_seq));
int  hock_pending_i(int i);
long hock_answers_i(int i);
long hock_lost_i(int i);
int  hock_answer_i(int i, int bar, int *abar, int *aoct);

int  hock_pending(void);               /* answers waiting */
long hock_answers(void);               /* and how many it has made */
long hock_lost(void);                  /* and dropped, the queue being full */
