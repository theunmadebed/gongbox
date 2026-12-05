/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  HOCKET - the second player. See gb_hock.h for what it is and why it is
 *  this small; this file is the four maps, a queue of answers waiting, and an
 *  integer clock with its remainder carried.
 *
 *  THE DELAY. Free is the default - 150 ms, which is no division of 120 BPM -
 *  and a division is there for when the answer should be locked to the tempo.
 *  A division's length in frames is
 *
 *      sr * 60 * DIVTICKS[div] / (tempo * STEP_TICKS)
 *
 *  which is the same expression the sequencer's step uses, because an answer
 *  a sixteenth late and a step a sixteenth long had better be the same
 *  sixteenth.
 *
 *  AND EACH ANSWER IS 8 PER CENT WRONG, one way or the other - HOCK_JIT -
 *  which is what stops two players sounding like one with an echo. It
 *  is drawn from a counter and not from a clock, so a run is repeatable: the
 *  same notes at the same tempo give the same answers, which is what lets
 *  tools/hock_check.py check the timing at all.
 */

#ifndef GB_HOCK_EMBED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
#include "gb_hock.h"
/*  for SEQ_ACC_NONE alone, so that "no accent" is ONE number and not a -1
    written out twice. A header of #defines and prototypes costs nothing at
    link time - no symbol of gb_seq.c is referenced here, and hock_check still
    builds this file on its own. A CALL from one engine file into another is
    the thing to avoid; a shared constant is not that.  */
#include "gb_seq.h"
/*  and it has to be negative, or the queue clamp below silently turns "no
    accent" into the most unaccented step there is  */
typedef char gb_accw_none_is_negative[(SEQ_ACC_NONE < 0) ? 1 : -1];

/*  an answer waiting: how many frames until it is due, which bar, how loud  */
/*  an answer waiting: when it is due, on which bar, how loud, how many
    octaves the mode shifted it, and WHICH PLAYER it is answering (1 the
    sequencer, 0 the keys) - which the layer above needs so that the answer
    comes out in that player's own register.  */
/*  gpos is the answer's own HALF-STEP grid position, so
    a hocket answering this answer counts its delay from where this one
    actually landed instead of being told there is no grid.  */
/*  and accw is the ACCENT of the note being answered, so that an answer to an
    accented note is accented by the same amount - through Hocket 2 answering
    Hocket 1 as well. It is carried SEPARATELY from vel, which is this
    hocket's own LEVEL knob, for a reason worth writing down: with the accent
    folded into vel, Hocket 2 answering Hocket 1 would end up at
    LEVEL2 x LEVEL1 x accent, so turning Hocket 1 down would quietly turn
    Hocket 2 down with it. Kept apart, the accent passes through a chain
    unchanged and each hocket's LEVEL stays its own.

    IT IS A WEIGHT AND NOT A GAIN, and this file applies it to nothing. An
    accent is three things - brightness, ring and level - so what has to reach
    the strike is the SHAPE'S RANK, and the caller turns that into three
    numbers with seq_accent_parts(). This file carries it and hands it back,
    nothing more. A multiply here would scale every answer twice and silence
    an unaccented one, because the caller applies the level itself.  */
/*  AND `noct`: THE OCTAVE OF THE NOTE BEING ANSWERED, which from version 20
    a recorded note carries of its own. It is kept apart from `oct` - the
    mode's own shift and its fold - because the two are different numbers from
    different places and summing them into one field here is how a check that
    asserts the mode's shift would quietly start reading something else. The
    app adds them at the strike, where it already adds the sequence's OCTAVE
    and the keys'. 0 for every answer to a key.  */
typedef struct { int32_t due; int32_t gpos; int16_t bar; int16_t vel;
                 int16_t oct; int16_t src; int16_t accw;
                 int16_t noct; int16_t rep; } Answer;   /* rep: 0 the first */

/*  ONE HOCKET'S WORTH OF STATE. Everything a hocket decides
    for itself is in here and there are HOCK_N of them. What is NOT in here is
    deliberate: the sample rate, the tempo, the swing and the step length are
    the instrument's clock, and the board is its tuning. Two hockets on
    different tempos would not be two hockets, it would be two machines.  */
typedef struct {
	Answer   q[HOCK_MAX];
	int      n_q;
	int      MODE;
	int      DLY, LEVEL_Q12, ANSWERS, HUMAN_PCT;
	/*  ---- the second page's four --------------------------------------
	    OCT    -2..+2 octaves, applied ONCE and not per repeat
	    SHIFT  -7..+7 scale steps, and it STACKS: the first answer is one
	           SHIFT away, the next two, the next three
	    CHANCE 0..100, rolled SEPARATELY for every answer including each
	           repeat, so a lost roll leaves a hole and the others still
	           land at their own time, pitch and level
	    REPS   0..3 extra answers after the first, each quieter
	    At 0 / 0 / 100 / 0 these four do nothing: one answer, no shift, no
	    octave, always sounding.  */
	int      OCT, SHIFT, CHANCE, REPS;
	uint32_t ANSWER_N;             /* the jitter's own counter */
	uint32_t CHANCE_N;             /* and the chance roll's, kept apart so
	                                  turning CHANCE cannot move the timing */
	long     n_answers, n_lost;
} Hock;

static Hock     HK[HOCK_N];
/*  THE ONE THE BODIES BELOW ARE ACTING ON. It is `hcur` and not `h`
    because two functions below already have a local called h. Every public
    from its own index before doing anything, so it can never be stale, and
    nothing re-enters: an answer goes straight to the pool and never back
    through hock_note(). The field names are macros onto it, which is what
    lets the whole of the code below stay exactly as it was - the two hockets
    are the same instructions reading different memory, not two listings that
    have to be kept in step.  */
static Hock    *hcur = &HK[0];
#define q          (hcur->q)
#define n_q        (hcur->n_q)
#define MODE       (hcur->MODE)
#define DLY        (hcur->DLY)
#define LEVEL_Q12  (hcur->LEVEL_Q12)
#define ANSWERS    (hcur->ANSWERS)
#define HUMAN_PCT  (hcur->HUMAN_PCT)
#define ANSWER_N   (hcur->ANSWER_N)
#define H_OCT      (hcur->OCT)
#define H_SHIFT    (hcur->SHIFT)
#define H_CHANCE   (hcur->CHANCE)
#define H_REPS     (hcur->REPS)
#define CHANCE_N   (hcur->CHANCE_N)
#define n_answers  (hcur->n_answers)
#define n_lost     (hcur->n_lost)

/*  the clock and the tuning, shared by both  */
static uint32_t SR;
static int      TEMPO, STEP_T, HSWING;

static Hock *pick(int i)
{
	hcur = &HK[(i < 0 || i >= HOCK_N) ? 0 : i];
	return hcur;
}

static const char *const MODENAMES[HOCK_NMODE] = {
	"Off", "Echo", "Interlock", "Shadow", "Pair",
	"Step up", "Step down", "Third up", "Third down",
	"Octave up", "Octave down"
};

/*  THE BOARD, pushed down from the layer above: the pitch index under each
    key, and the tuning's notes per octave. Until it is pushed the board is
    taken to be the plain climb, which is what Ladder is - so a test that
    never sets it still gets sensible pitch answers.  */
static int BOARD[HOCK_NK] = { 0, 1, 2, 3, 4, 5, 6, 7,
                              8, 9, 10, 11, 12, 13, 14, 15 };
static int NOCT = 5;                   /* a five-note tuning, the factory default */

void hock_set_board(const int *pitch_of_key, int notes_per_octave)
{
	int i;
	if (pitch_of_key) {
		for (i = 0; i < HOCK_NK; i++) { BOARD[i] = pitch_of_key[i]; }
	}
	if (notes_per_octave >= 1 && notes_per_octave <= 12) {
		NOCT = notes_per_octave;
	}
}

/*  the delay list, in HALVES of a step, so that 1 1/2 needs no fractions  */
const char *const HOCK_DLYNAMES[HOCK_NDLY] = {
	"1/2 step", "1 step", "1 1/2 steps", "2 steps", "3 steps", "4 steps"
};
const int HOCK_DLYHALVES[HOCK_NDLY] = { 1, 2, 3, 4, 6, 8 };

/*  EVERY HOCKET, not just the one h happens to point at. Off is how the unit
    starts, and that applies to both hockets, so there is nothing
    special-cased here.  */
void hock_init(void)
{
	int inst;
	for (inst = HOCK_N - 1; inst >= 0; inst--) {
	pick(inst);
	n_q = 0;
	MODE = HOCK_OFF;                  /* off is how the unit starts */
	SR = 44100u;
	TEMPO = 120;
	DLY = HOCK_DLY_DEFAULT;           /* half a step: the middle of the gap */
	STEP_T = HOCK_STEP_DEFAULT;       /* a 1/16, until the panel says otherwise */
	LEVEL_Q12 = 2900;                 /* 3 dB under */
	ANSWERS = HOCK_FROM_BOTH;         /* the middle of the knob */
	HUMAN_PCT = 100;                  /* the full 8 per cent, as 1.15 has it */
	/*  and the second page's four at the values at which they do nothing
	    (see HOCK_*_HOME in gb_hock.h).  */
	H_OCT = 0;
	H_SHIFT = 0;
	H_CHANCE = 100;                   /* 100 never rolls at all */
	H_REPS = 0;
	CHANCE_N = 0;
	HSWING = 0;                        /* straight, until the panel says otherwise */
	ANSWER_N = 0;
	n_answers = 0;
	n_lost = 0;
	}
	pick(0);
}

static void clear_(void) { n_q = 0; }

static void set_mode_(int m)
{
	if (m < 0 || m >= HOCK_NMODE) { return; }
	/*  turning it off drops what was waiting, so the answers to notes you
	    played before you reached for the button do not arrive afterwards -
	    AND TURNING IT ON STARTS FROM AN EMPTY QUEUE. 1.10.
	    The guard in note_() means nothing can be banked while a hocket is
	    off any more, so this second half cannot fire today; it is here
	    because "turning a hocket on starts from an empty queue" is the
	    promise, and a promise that rests on another function keeping its
	    own is the kind that breaks quietly. advance_() is itself gated on
	    the mode, so a queue left over from an off hocket would not even
	    have its delays counted down: every answer in it goes overdue where
	    it sits and they all fire together the moment it is turned on.  */
	if (m == HOCK_OFF || MODE == HOCK_OFF) { n_q = 0; }
	MODE = m;
}
static int mode_(void) { return MODE; }
const char *hock_mode_name(int m)
{
	return MODENAMES[(m < 0 || m >= HOCK_NMODE) ? 0 : m];
}

void hock_set_sr(uint32_t hz)   { if (hz >= 8000u) { SR = hz; } }
void hock_set_tempo(int bpm)
{
	TEMPO = bpm < 40 ? 40 : (bpm > 240 ? 240 : bpm);
}
static void set_delay_(int i)
{
	DLY = (i < 0) ? 0 : (i >= HOCK_NDLY ? HOCK_NDLY - 1 : i);
}
static int get_delay_(void) { return DLY; }
static const char *delay_name_(void) { return HOCK_DLYNAMES[DLY]; }

void hock_set_step(int ticks)
{
	STEP_T = ticks < 1 ? 1 : (ticks > 256 ? 256 : ticks);
}
int hock_get_step(void) { return STEP_T; }

static void set_level_(int q12)
{
	LEVEL_Q12 = q12 < 0 ? 0 : (q12 > 4096 ? 4096 : q12);
}
static int get_level_(void) { return LEVEL_Q12; }

static void set_answers_(int from)
{
	ANSWERS = (from < 0 || from >= HOCK_NFROM) ? HOCK_FROM_BOTH : from;
}
static int get_answers_(void) { return ANSWERS; }

static void set_human_(int pct)
{
	HUMAN_PCT = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
}
static int get_human_(void) { return HUMAN_PCT; }

void hock_set_swing(int pct)
{
	HSWING = pct < 0 ? 0 : (pct > 75 ? 75 : pct);
}
int hock_get_swing(void) { return HSWING; }

/*  the delay in whole frames, before the jitter  */
/*  the delay in whole frames, before the jitter. A step is STEP_T sixteenths
    of a beat and the answer is HOCK_DLYHALVES[DLY] halves of a step, so the
    whole thing is in halves of a sixteenth - which is where the 2 in the
    divisor comes from.

    32 BITS IS ENOUGH and 64 would not pass the build, which refuses an image
    with a 64-bit multiply inlined beside a load. The worst case is the
    slowest tempo with the longest step and the longest delay: SR * 60 is
    about 2.65 million, times 64 ticks times 8 halves is 1.36 thousand
    million - under a third of what a uint32 holds.  */
/*  one step, in whole frames  */
static int32_t step_frames(void)
{
	return (int32_t)(SR * 60u * (uint32_t)STEP_T
	                 / ((uint32_t)TEMPO * (uint32_t)STEP_TICKS));
}

/*  THE DELAY, WORKED OUT ON THE SWUNG GRID.
 *
 *  THE RULE: a whole number of steps lands on the swung step k+m; an extra
 *  half step lands a plain half step - fs/2 - AFTER that swung step. So the
 *  answer inherits the swing of the step it is counted from and is shifted by
 *  a constant: the hocket copies the sequence's shuffle, shifted.
 *
 *  AND NOT IN THE MIDDLE OF THE GAP, which is the obvious rule and is wrong
 *  as arithmetic rather than as taste. With a step of `fs` and the off-beats
 *  `sw` late, the steps fall at 0, fs+sw, 2fs, 3fs+sw, ... and the MIDPOINTS
 *  of those gaps fall at (fs+sw)/2, (3fs+sw)/2, (5fs+sw)/2 ... - spaced
 *  exactly `fs` apart. The midpoints of a swung grid are a STRAIGHT grid, so
 *  a half-step delay aimed at them plays dead straight against a swung
 *  sequence, which is the one thing a hocket must never do.
 *
 *  AND THE POSITION IS IN HALF STEPS, NOT STEPS. Hocket 1's answer is handed
 *  straight to Hocket 2, and a hand-on of step -1 - "no grid" - would make
 *  Hocket 2 take the plain unswung delay and not swing at all when it answers
 *  Hocket 1. The incoming position is a HALF-STEP grid position, 2*step +
 *  half, so an answer that landed half a step after a swung step can say so
 *  and the next hocket can count from exactly there. -1 still means there is
 *  no grid, because the sequence is not running.
 *
 *  `land` comes back as the answer's OWN half-step position, so it can be
 *  carried on the queue and handed to the next hocket. It is the IDEAL
 *  landing and not the jittered one, so HUMAN cannot walk the grid away.
 */
/*  the half-count is a PARAMETER, so repeat r lands at
    (r + 1) times DELAY and follows exactly the swing rule the first answer
    follows - the same arithmetic, a bigger h, and nothing special-cased.  */
static int32_t delay_frames_h(int gpos, int h, int32_t *land)
{
	int32_t fs = step_frames();
	/*  no 64-bit anywhere: fs is at most 264,600 and times 75 is 19.8
	    million, a tenth of what an int32 holds  */
	int32_t sw = fs * HSWING / 200;
	int step, halfk, total, m, halfl;
	int32_t t0, tL;
	if (gpos < 0) {
		if (land) { *land = -1; }
		return fs * h / 2;
	}
	step = gpos >> 1;
	halfk = gpos & 1;
	/*  how many halves past step k's own slot the answer falls  */
	total = halfk + h;
	m = total / 2;
	halfl = total & 1;
	if (land) { *land = (int32_t)((step + m) * 2 + halfl); }
	if (HSWING <= 0) { return fs * h / 2; }
	t0 = ((step & 1) ? sw : 0) + (halfk ? fs / 2 : 0);
	tL = (int32_t)m * fs + ((((step + m) & 1)) ? sw : 0)
	     + (halfl ? fs / 2 : 0);
	return tL - t0;
}

/* ---- THE ELEVEN MAPS ---------------------------------------------------
 *
 *  The first five count KEY POSITIONS, which is why each layout gives the
 *  same mode a different shape. The next four count PITCH - the next NOTE of
 *  the scale, wherever the layout has put it - and the last two are the same
 *  bar an octave away.
 *
 *  THE OCTAVE FOLD is what happens to a note outside the sixteen.
 *  A pitch index and that index plus the tuning's notes-per-octave
 *  are the same note an octave apart, so a target off either end is folded
 *  back by octaves until the board reaches it and the answer is struck that
 *  many octaves away. Step up from the top note is the note above it an
 *  octave down: the right note, not silence and not a wrong one.
 */
static int key_of_pitch(int p)
{
	int i;
	for (i = 0; i < HOCK_NK; i++) { if (BOARD[i] == p) { return i; } }
	return -1;
}

/*  `shift` is SCALE STEPS added to whatever the mode
    answers, so the answer is always in the current scale and layout - it is
    added to the board position, which is already a scale degree, and not to
    a frequency.

    A SHIFTED NOTE THAT RUNS OFF THE END FOLDS BY OCTAVES, which is the
    behaviour the pitch modes have always had three lines below and is the
    one choice that keeps the answer IN KEY: the alternatives are to drop it
    (a hole the player cannot predict) or to clamp it to the end bar (two
    different shifts giving the same note, so the knob stops doing anything).
    Folding keeps every shift distinct and every answer in the scale; what it
    costs is that a long climb comes back round an octave lower, which is
    audible and is the honest thing for a 16-bar instrument to do.  */
static int answer_sh(int bar, int shift, int *abar, int *aoct)
{
	int p, t, oct = 0, k, guard;
	if (abar) { *abar = -1; }
	if (aoct) { *aoct = 0; }
	if (bar < 0 || bar >= HOCK_NK) { return 0; }
	/*  AND OFF ANSWERS NOTHING HERE TOO, so every caller gets it and not
	    only note_() - hock_answer_i(), answer_of_() and the harness
	    included. 1.10.
	    Without it the shift branch below took Off into its switch: Off is
	    mode 0, under HOCK_STEP_UP, and the switch has no case for it, so
	    `default: break` - whose comment reads "Echo: the same bar" - made
	    an off hocket answer like Echo whenever SHIFT was not zero. The
	    `default` is reachable only by Echo now, which is what it says.  */
	if (MODE == HOCK_OFF) { return 0; }
	/*  SHIFT applies to every mode, not only the pitch ones. A
	    position mode answers a BAR, so the shift is applied to that bar's
	    own scale degree below through the same fold - which is why these
	    five fall through to the pitch path when SHIFT is not zero instead
	    of returning their bar directly. The two OCTAVE modes do the same, in
	    the switch below: they answer a bar too, and a shift on it is a shift
	    along the scale from the octave.  */
	if (shift != 0 && MODE < HOCK_STEP_UP) {
		p = BOARD[bar] + shift;
		switch (MODE) {
		case HOCK_INTERLOCK: p = BOARD[(bar + 1) % HOCK_NK] + shift; break;
		case HOCK_SHADOW:
			p = BOARD[(bar + HOCK_NK - 1) % HOCK_NK] + shift; break;
		case HOCK_PAIR:      p = BOARD[HOCK_NK - 1 - bar] + shift; break;
		default: break;                      /* Echo: the same bar */
		}
		for (guard = 0; p < 0 && guard < 8; guard++)        { p += NOCT; oct--; }
		for (guard = 0; p >= HOCK_NK && guard < 8; guard++) { p -= NOCT; oct++; }
		if (p < 0 || p >= HOCK_NK) { return 0; }
		k = key_of_pitch(p);
		if (k < 0) { return 0; }
		if (abar) { *abar = k; }
		if (aoct) { *aoct = oct; }
		return 1;
	}
	switch (MODE) {
	case HOCK_ECHO:      if (abar) { *abar = bar; } return 1;
	case HOCK_INTERLOCK: if (abar) { *abar = (bar + 1) % HOCK_NK; } return 1;
	case HOCK_SHADOW:    if (abar) { *abar = (bar + HOCK_NK - 1) % HOCK_NK; }
	                     return 1;
	case HOCK_PAIR:      if (abar) { *abar = HOCK_NK - 1 - bar; } return 1;
	/*  THE TWO OCTAVE MODES, AND SHIFT MOVES THEM TOO - the answer is a scale
	    degree away FROM the octave, and each repeat is one degree further,
	    because note_() passes H_SHIFT * (r + 1) exactly as it does to every
	    other mode.

	    AT SHIFT 0 THEY STILL RETURN HERE, and that is not tidiness: the pitch
	    path below finds its key with key_of_pitch(), which answers the FIRST
	    key holding a pitch, and on Twins two keys share one - so a shift-0
	    answer routed through the board could come back on the OTHER key of a
	    pair instead of the bar that was played. The early return keeps "the
	    same bar, an octave away" exact.

	    WITH A SHIFT it takes the pitch path with t 0 and the mode's own
	    octave added ONCE, here, so it cannot climb on the repeats; the fold
	    below carries whatever further octaves the shift runs into.  */
	case HOCK_OCT_UP:
	case HOCK_OCT_DN:
		if (shift == 0) {
			if (abar) { *abar = bar; }
			if (aoct) { *aoct = (MODE == HOCK_OCT_UP) ? 1 : -1; }
			return 1;
		}
		t = 0;
		oct += (MODE == HOCK_OCT_UP) ? 1 : -1;
		break;
	case HOCK_STEP_UP:   t = 1;  break;
	case HOCK_STEP_DN:   t = -1; break;
	case HOCK_THIRD_UP:  t = 2;  break;
	case HOCK_THIRD_DN:  t = -2; break;
	default:             return 0;              /* Off */
	}
	/*  a pitch mode: the note t steps away, folded into the board  */
	p = BOARD[bar] + t + shift;
	for (guard = 0; p < 0 && guard < 8; guard++)        { p += NOCT; oct--; }
	for (guard = 0; p >= HOCK_NK && guard < 8; guard++) { p -= NOCT; oct++; }
	if (p < 0 || p >= HOCK_NK) { return 0; }
	k = key_of_pitch(p);
	if (k < 0) { return 0; }    /* Twins: eight pitches, so some are not there */
	if (abar) { *abar = k; }
	if (aoct) { *aoct = oct; }
	return 1;
}

static int answer_(int bar, int *abar, int *aoct)
{
	return answer_sh(bar, 0, abar, aoct);
}

static int answer_of_(int bar)
{
	int b = -1, o = 0;
	if (!answer_(bar, &b, &o)) { return -1; }
	/*  the five position modes answer in the same octave; a pitch mode's
	    answer is not a bar on its own, so it is not reported here  */
	return (MODE >= HOCK_STEP_UP) ? -1 : b;
}

/*  THE CHANCE ROLL, on the same generator HUMAN uses, so that it behaves the
    same in the simulator and on the unit. It is that hash with its own
    COUNTER - sharing one counter would mean turning CHANCE moved the timing
    and turning HUMAN moved which answers sound.  */
static uint32_t hock_hash(uint32_t n)
{
	uint32_t h = n * 2654435761u + 0x9E3779B9u;
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	return h;
}

/*  1 if this answer sounds. At 100 it never rolls at all, so a hocket at the
    power-up CHANCE is exactly what it is with no CHANCE knob, not nearly.  */
static int chance_ok(void)
{
	if (H_CHANCE >= 100) { return 1; }
	if (H_CHANCE <= 0)   { return 0; }
	return (int)(hock_hash(CHANCE_N++) % 100u) < H_CHANCE;
}

/*  8 per cent either way, from the answer's own number so a run repeats  */
static int32_t jitter(int32_t f, uint32_t n)
{
	/*  THE HUMAN KNOB scales the whole band, and at 0 there is no draw
	    at all: zero is exactly on the grid, exactly and not nearly, so the
	    hash is not even consulted.  */
	if (HUMAN_PCT <= 0) { return f; }
	/*  THE ODD CONSTANT IS NOT DECORATION. A multiplicative hash maps 0 to
	    0, so without it the FIRST answer of every run came out at exactly
	    -8 per cent - the bottom of the band, every time, on every division
	    and every tempo. tools/hock_check.py found that, which is what an
	    independent model is for: the code and a model written from the code
	    would have agreed with each other and both been wrong.  */
	uint32_t h = n * 2654435761u + 0x9E3779B9u;
	int32_t pct;
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	pct = (int32_t)(h % 161u) - 80;            /* -80 .. +80, in tenths */
	pct = pct * HUMAN_PCT / 100;               /* and the knob over it */
	return f + f * pct / 1000;
}

/*  how much quieter each repeat is. Seven tenths a time, so
    three repeats run 100, 70, 49, 34 per cent - a fall you can hear without
    the last one vanishing.  */
#define HOCK_REP_FALL_NUM 7
#define HOCK_REP_FALL_DEN 10

static void note_(int bar, int from_seq, int gpos, int accw_q12, int noct)
{
	int r, vel = LEVEL_Q12;
	/*  OFF ANSWERS NOTHING AND QUEUES NOTHING, whatever SHIFT, OCTAVE,
	    CHANCE and REPEATS are set to. 1.10.
	    It returns HERE, above the ANSWERS knob and above the loop, because
	    chance_ok() and ANSWER_N are inside it: an off hocket that fell
	    through would quietly advance the runs that decide which answers
	    sound and when, so how long it had been off would change what you
	    heard afterwards. Off is inert, not merely silent.  */
	if (MODE == HOCK_OFF) { return; }
	/*  the ANSWERS knob: the keys only, both, or the sequence only  */
	if (ANSWERS == HOCK_FROM_KEYS && from_seq) { return; }
	if (ANSWERS == HOCK_FROM_SEQ && !from_seq) { return; }
	/*  ---- ONE ANSWER, THEN THE REPEATS ------------------------------
	 *
	 *  The first answer and every repeat each get their own roll. Each lands
	 *  at (r + 1) times DELAY, is SHIFT scale steps further than the one
	 *  before, and is quieter. An answer
	 *  that loses its roll is simply not queued: the others keep their own
	 *  time, pitch and level exactly as if it had been, which is what makes
	 *  CHANCE 50 a different broken piece of the same climb each time
	 *  rather than a shorter climb.
	 *
	 *  THE ROLL IS TAKEN FOR EVERY ANSWER even when it loses, so the run of
	 *  numbers does not depend on which ones sounded.
	 */
	for (r = 0; r <= H_REPS; r++) {
		int a = -1, oct = 0, sounds = chance_ok();
		int32_t d, land = -1;
		if (!answer_sh(bar, H_SHIFT * (r + 1), &a, &oct) || a < 0) {
			vel = vel * HOCK_REP_FALL_NUM / HOCK_REP_FALL_DEN;
			continue;
		}
		if (!sounds) {
			vel = vel * HOCK_REP_FALL_NUM / HOCK_REP_FALL_DEN;
			ANSWER_N++;            /* the jitter's run does not move either */
			continue;
		}
		if (n_q >= HOCK_MAX) { n_lost++; return; }
		d = jitter(delay_frames_h(gpos, HOCK_DLYHALVES[DLY] * (r + 1), &land),
		           ANSWER_N++);
		if (d < 1) { d = 1; }
		q[n_q].due = d;
		q[n_q].bar = (int16_t)a;
		/*  OCTAVE is applied ONCE and not per repeat  */
		q[n_q].vel = (int16_t)vel;
		oct += H_OCT;
		/*  clamped here rather than trusted - except that a NEGATIVE
		    weight is SEQ_ACC_NONE, no accent at all, and it has to cross
		    unchanged. Clamped to 0 it would be the most UNaccented step
		    there is, so every hocket answer would be damped to 0.45 of
		    DECAY and dulled, in the one case where the player has asked
		    for no accent.  */
		q[n_q].accw = (int16_t)(accw_q12 < 0 ? SEQ_ACC_NONE
		                        : (accw_q12 > 4096 ? 4096 : accw_q12));
		q[n_q].oct = (int16_t)oct;
		q[n_q].src = (int16_t)(from_seq ? 1 : 0);
		/*  the answered note's own octave, carried and not applied: see the
		    note on the struct  */
		q[n_q].noct = (int16_t)noct;
		/*  the answer's own half-step grid position, carried so that a
		    hocket answering THIS answer counts from where it actually
		    landed.

		    AND IT IS -1 FOR EVERY REPEAT AFTER THE FIRST, which is how
		    Hocket 2 is held to answering Hocket 1's first answer only and
		    never its repeats: a repeat carries no grid position, so there
		    is nothing for a second hocket to count from.  */
		q[n_q].gpos = (r == 0) ? land : -1;
		q[n_q].rep = (int16_t)r;
		n_q++;
		vel = vel * HOCK_REP_FALL_NUM / HOCK_REP_FALL_DEN;
	}
}

/*  the grid position of the answer being struck right now, read by
    the app INSIDE the strike callback - the same shape as the sequencer's
    seq_fire_accent(). -1 when there is no grid.  */
static int32_t fire_gpos = -1;
int32_t hock_answer_gpos(void) { return fire_gpos; }

/*  and the accent of the answer being struck right now, on the same footing
    and for the same reason - the app reads it inside the callback and hands
    it on to Hocket 2, so an accent survives the chain. It is the SHAPE'S
    WEIGHT, and 4096 means "most emphasised", which is also what a note with
    no accent at all carries, because at shape Off every step is 4096 and
    seq_accent_parts() turns 4096 into neutral.  */
static int32_t fire_accw = 4096;
int32_t hock_answer_accw(void) { return fire_accw; }

/*  and the OCTAVE OF THE NOTE BEING ANSWERED, on the same footing as the two
    above: latched here, read by the app inside the strike callback, and
    handed on to Hocket 2 so an answer to a low note stays low however many
    hockets it passes through. 0 for an answer to a key.  */
static int32_t fire_noct;
int32_t hock_answer_noct(void) { return fire_noct; }

static void advance_(uint32_t n,
                     void (*strike)(int bar, int vel_q12, int oct, int from_seq))
{
	int i;
	/*  due first, so that two answers landing in one block come out in the
	    order they were owed and not in the order they were queued  */
	for (;;) {
		int best = -1;
		for (i = 0; i < n_q; i++) {
			if (q[i].due > (int32_t)n) { continue; }
			if (best < 0 || q[i].due < q[best].due) { best = i; }
		}
		if (best < 0) { break; }
		if (strike) {
			/*  THE CALLBACK MAY COME BACK INTO THIS FILE. Since 26 November
			    hocket 1's answer can be fed straight to hocket 2, and
			    hock_note_i() repoints `hcur` to do it - which would leave
			    the rest of THIS loop counting answers and compacting the
			    queue of the wrong hocket. It did exactly that the first
			    time it ran: one key gave 1045 answers. The instance is
			    therefore taken back the moment the callback returns, and
			    the values the callback needs are read out BEFORE it.  */
			Hock *keep = hcur;
			int32_t keepg = fire_gpos, keepa = fire_accw;
			int32_t keepn = fire_noct;
			int kb = (int)q[best].bar, kv = (int)q[best].vel;
			int ko = (int)q[best].oct, ks = (int)q[best].src;
			/*  AND NOTHING IS APPLIED HERE. The accent is three things and
			    the caller makes all three out of the weight, level
			    included - so a multiply here would be the level applied
			    twice.  */
			/*  and the landing position goes out with it, saved
			    and restored for the same reason hcur is - the callback can
			    come back into this file.  */
			fire_gpos = q[best].gpos;
			fire_accw = (int32_t)q[best].accw;
			fire_noct = (int32_t)q[best].noct;
			strike(kb, kv, ko, ks);
			hcur = keep;
			fire_gpos = keepg;
			fire_accw = keepa;
			fire_noct = keepn;
		}
		n_answers++;
		q[best] = q[n_q - 1];
		n_q--;
	}
	for (i = 0; i < n_q; i++) { q[i].due -= (int32_t)n; }
}

static int pending_(void) { return n_q; }
static long answers_(void) { return n_answers; }
static long lost_(void)    { return n_lost; }

/* ---- the host side, left out of the firmware -------------------------- */

/*  THE MACROS STOP HERE. They are very short names - q, MODE, ANSWERS - and
    the pool app is built as one translation unit, so anything included after
    this file would otherwise find its own locals rewritten. One of them is
    the PNG writer in base/host/plat_host.c, whose `q` is a byte pointer; it
    failed to compile within a minute of these going in, which is the sort of
    thing a macro of this shape does. They have done their job by here: every
    function that reads a hocket's own state is above.  */
#undef q
#undef n_q
#undef MODE
#undef DLY
#undef LEVEL_Q12
#undef ANSWERS
#undef HUMAN_PCT
#undef ANSWER_N
#undef n_answers
#undef n_lost

/* ---- the two faces of each call -----------------------------------------
 *
 *  The plain name acts on hocket 0, which is what ref/gb_ref.c and every
 *  test written before 26 November already expect and is why none of them
 *  had to change. The _i name takes the instance. Both set `h` before doing
 *  anything, so whichever was called last cannot leave the other pointing at
 *  the wrong hocket.
 */
void hock_clear(void)              { pick(0); clear_(); }
void hock_clear_i(int i)           { pick(i); clear_(); }
void hock_set_mode(int m)          { pick(0); set_mode_(m); }
void hock_set_mode_i(int i, int m) { pick(i); set_mode_(m); }
int  hock_mode(void)               { pick(0); return mode_(); }
int  hock_mode_i(int i)            { pick(i); return mode_(); }
void hock_set_delay(int d)         { pick(0); set_delay_(d); }
void hock_set_delay_i(int i, int d){ pick(i); set_delay_(d); }
int  hock_get_delay(void)          { pick(0); return get_delay_(); }
int  hock_get_delay_i(int i)       { pick(i); return get_delay_(); }
const char *hock_delay_name(void)  { pick(0); return delay_name_(); }
const char *hock_delay_name_i(int i) { pick(i); return delay_name_(); }
void hock_set_level_q12(int lv)    { pick(0); set_level_(lv); }
void hock_set_level_q12_i(int i, int lv) { pick(i); set_level_(lv); }
int  hock_get_level_q12(void)      { pick(0); return get_level_(); }
int  hock_get_level_q12_i(int i)   { pick(i); return get_level_(); }
void hock_set_answers(int f)       { pick(0); set_answers_(f); }
void hock_set_answers_i(int i, int f) { pick(i); set_answers_(f); }
int  hock_get_answers(void)        { pick(0); return get_answers_(); }
int  hock_get_answers_i(int i)     { pick(i); return get_answers_(); }
void hock_set_human(int p)         { pick(0); set_human_(p); }
void hock_set_human_i(int i, int p){ pick(i); set_human_(p); }
/*  the second page's four, clamped here rather than trusted,
    the same way every other setter in this file is.  */
void hock_set_oct_i(int i, int v)
{
	pick(i);
	H_OCT = v < -HOCK_OCT_MAX ? -HOCK_OCT_MAX
	        : (v > HOCK_OCT_MAX ? HOCK_OCT_MAX : v);
}
void hock_set_shift_i(int i, int v)
{
	pick(i);
	H_SHIFT = v < -HOCK_SHIFT_MAX ? -HOCK_SHIFT_MAX
	          : (v > HOCK_SHIFT_MAX ? HOCK_SHIFT_MAX : v);
}
void hock_set_chance_i(int i, int v)
{
	pick(i);
	H_CHANCE = v < 0 ? 0 : (v > 100 ? 100 : v);
}
void hock_set_reps_i(int i, int v)
{
	pick(i);
	H_REPS = v < 0 ? 0 : (v > HOCK_REPS_MAX ? HOCK_REPS_MAX : v);
}
int hock_oct_i(int i)    { pick(i); return H_OCT; }
int hock_shift_i(int i)  { pick(i); return H_SHIFT; }
int hock_chance_i(int i) { pick(i); return H_CHANCE; }
int hock_reps_i(int i)   { pick(i); return H_REPS; }
int  hock_get_human(void)          { pick(0); return get_human_(); }
int  hock_get_human_i(int i)       { pick(i); return get_human_(); }
int  hock_answer(int bar, int *abar, int *aoct)
                                   { pick(0); return answer_(bar, abar, aoct); }
int  hock_answer_i(int i, int bar, int *abar, int *aoct)
                                   { pick(i); return answer_(bar, abar, aoct); }
int  hock_answer_of(int bar)       { pick(0); return answer_of_(bar); }
void hock_note(int bar, int from_seq, int gpos)
                             { pick(0); note_(bar, from_seq, gpos, 4096, 0); }
void hock_note_i(int i, int bar, int from_seq, int gpos)
                             { pick(i); note_(bar, from_seq, gpos, 4096, 0); }
/*  the same two calls with the accent of the causing note. The
    plain pair above stay, passing 4096, so every caller that has nothing to
    do with the accent - the keys, and the harness - reads as it did.  */
void hock_note_a(int bar, int from_seq, int gpos, int accw_q12)
                         { pick(0); note_(bar, from_seq, gpos, accw_q12, 0); }
void hock_note_ai(int i, int bar, int from_seq, int gpos, int accw_q12)
                         { pick(i); note_(bar, from_seq, gpos, accw_q12, 0); }
/*  and the same two WITH THE ANSWERED NOTE'S OWN OCTAVE. The four above pass
    0 - "at the OCTAVE knob" - so every caller that has nothing to do with a
    recorded octave, the keys and the harness included, reads as it did.  */
void hock_note_ao(int bar, int from_seq, int gpos, int accw_q12, int noct)
                      { pick(0); note_(bar, from_seq, gpos, accw_q12, noct); }
void hock_note_aoi(int i, int bar, int from_seq, int gpos, int accw_q12,
                   int noct)
                      { pick(i); note_(bar, from_seq, gpos, accw_q12, noct); }
void hock_advance(uint32_t n,
                  void (*strike)(int bar, int vel_q12, int oct, int from_seq))
                                   { pick(0); advance_(n, strike); }
void hock_advance_i(int i, uint32_t n,
                    void (*strike)(int bar, int vel_q12, int oct,
                                   int from_seq))
                                   { pick(i); advance_(n, strike); }
int  hock_pending(void)            { pick(0); return pending_(); }
int  hock_pending_i(int i)         { pick(i); return pending_(); }
long hock_answers(void)            { pick(0); return answers_(); }
long hock_answers_i(int i)         { pick(i); return answers_(); }
long hock_lost(void)               { pick(0); return lost_(); }
long hock_lost_i(int i)            { pick(i); return lost_(); }

#ifndef GB_HOCK_EMBED

/*  the host's own print. The fourth field is WHICH PLAYER is being answered;
    it is appended, so a check that reads the first three parses the line as
    it did.  */
static void say(int bar, int vel, int oct, int from_seq)
{
	/*  a FIFTH field, the accent weight this answer carries. It goes on
	    the end, so a check that reads the first four parses the line as it
	    did.  */
	printf("A %d %d %d %d %d\n", bar, vel, oct, from_seq,
	       (int)hock_answer_accw());
}

/*  THE CHAIN - hocket 1 answering hocket 0, driven EXACTLY as
    firmware/pool/app.c drives it. The app's line is

        hock_note_i(1, bar, from_seq, (int)hock_answer_gpos());

    and passing -1 there - "no grid" - makes hocket 1 take the plain unswung
    delay however much the sequence swings, so Hocket 2 does not swing when it
    answers Hocket 1. hock_answer_gpos() is the half-step grid position of the
    answer being struck right now, so this is the same call the instrument
    makes and not a model of it.  */
static int chain;

static void say1(int bar, int vel, int oct, int from_seq)
{
	printf("B %d %d %d %d %d\n", bar, vel, oct, from_seq,
	       (int)hock_answer_accw());
}

static void say_chain(int bar, int vel, int oct, int from_seq)
{
	printf("A %d %d %d %d %d\n", bar, vel, oct, from_seq,
	       (int)hock_answer_accw());
	if (chain) {
		/*  hock_note_gi AND hock_answer_gain(), which is exactly the call
		    app.c's hock_fire() makes. The harness is only worth anything
		    while it is the same two lines as the instrument: with the
		    plain hock_note_i() here, Hocket 1's answers scale with the
		    accent and Hocket 2's do not, and the check passes a firmware
		    it is not testing.

		    AND THE ANSWERED NOTE'S OCTAVE GOES DOWN THE CHAIN TOO, because
		    that is what app.c does from save version 20. Every note this
		    harness plays is at octave 0, so it changes no output it has ever
		    produced - it is here so the two stay the same lines, which is
		    the only thing that makes this harness worth anything.  */
		hock_note_aoi(1, bar, from_seq, (int)hock_answer_gpos(),
		              (int)hock_answer_accw(), (int)hock_answer_noct());
	}
}

static void usage(void)
{
	int i;
	printf("gb_hock - Gongbox's second player\n\n"
	       "  --mode n         0 off, then:");
	for (i = 1; i < HOCK_NMODE; i++) { printf(" %d %s", i, MODENAMES[i]); }
	printf("\n  --delay n        0..%d, in STEPS and never milliseconds:",
	       HOCK_NDLY - 1);
	for (i = 0; i < HOCK_NDLY; i++) { printf(" %d %s", i, HOCK_DLYNAMES[i]); }
	printf("\n  --step n         how long a step is, in sixteenths of a beat"
	       " (a 1/16 is 4)");
	printf("\n"
	       "  --tempo n        40 to 240, which the delay follows\n"
	       "  --level q12      0 to 4096: the answer's level, 0 silent\n"
	       "  --accw q12       the accent WEIGHT every note carries\n"
	       "  --answers n      0 keys only, 1 both, 2 the sequence only\n"
	       "  --hhuman n       0 to 100: the timing wobble, 0 dead on the grid\n"
	       "  --swing n        0 to 75: the answers ride the swung grid\n"
	       "  --step-at n      which grid step the notes belong to, -1 none\n"
	       "  --shift n        the second page's SHIFT, -7 to +7 scale steps\n"
	       "  --oct n          the second page's OCTAVE, -2 to +2\n"
	       "  --reps n         the second page's REPEATS, 0 to 3 more answers\n"
	       "  --sr n           the frame rate\n"
	       "  --map            which bar each of the sixteen is answered by\n"
	       "  --note t:bar,... notes played on the KEYS, at these frames\n"
	       "  --seqnote t:b,.. and notes the SEQUENCER fired\n"
	       "  --run n          run n frames, printing every answer\n"
	       "  --block n        frames a call; 128 is the device's\n"
	       "  --at f,what,v    mid-flight, at frame f, set what (delay, step,\n"
	       "                   swing, tempo) to v; up to eight times\n");
}

#define NEXT ((i + 1 < argc) ? argv[++i] : "0")

/*  play the notes in `list` that fall inside [f, f+n), as from_seq or not  */
/*  the accent carried by every note the harness plays, in 4096ths. 4096 is no
    accent, which is what hock_note() passes, so a check that says nothing
    about the accent gets none.  */
static int NOTE_ACCW = 4096;
static void play_due(const char *list, long f, int n, int from_seq, int step)
{
	const char *p = list;
	if (!list) { return; }
	while (*p) {
		long t = atol(p);
		const char *c = p;
		while (*c && *c != ':') { c++; }
		if (*c == ':') {
			int bar = atoi(c + 1);
			if (t >= f && t < f + n) {
				printf("N %ld %d %s\n", t, bar, from_seq ? "seq" : "key");
				/*  half steps - see hock_note()  */
				/*  --gain is the ACCENT of the note,
				    in 4096ths, so a check can prove an accent reaches the
				    answers and survives a chain of hockets.  */
				hock_note_a(bar, from_seq, step < 0 ? -1 : step * 2,
				            NOTE_ACCW);
			}
		}
		while (*p && *p != ',') { p++; }
		if (*p == ',') { p++; }
	}
}

/*  a mid-flight change: at frame f, set what to v. The sequencer's one-block
 *  burst has to be checkable here too, because the app calls hock_set_step()
 *  whenever the sequence's RATE changes.  */
#define HAT_MAX 8
static struct { long f; int what; int v; } hat[HAT_MAX];   /* 0 delay 1 step 2 swing 3 tempo */
static int n_hat;

static int hat_parse(const char *s)
{
	char w[16];
	long f;
	int k = 0;
	if (n_hat >= HAT_MAX) { return 0; }
	f = atol(s);
	while (*s && *s != ',') { s++; }
	if (*s != ',') { return 0; }
	s++;
	while (*s && *s != ',' && k < 15) { w[k++] = *s++; }
	w[k] = 0;
	if (*s != ',') { return 0; }
	hat[n_hat].f = f;
	hat[n_hat].v = atoi(s + 1);
	if      (!strcmp(w, "delay")) { hat[n_hat].what = 0; }
	else if (!strcmp(w, "step"))  { hat[n_hat].what = 1; }
	else if (!strcmp(w, "swing")) { hat[n_hat].what = 2; }
	else if (!strcmp(w, "tempo")) { hat[n_hat].what = 3; }
	else { return 0; }
	n_hat++;
	return 1;
}

static void hat_apply(long f)
{
	int i;
	for (i = 0; i < n_hat; i++) {
		if (hat[i].f != f) { continue; }
		printf("SET %ld %s %d\n", f,
		       hat[i].what == 0 ? "delay" : hat[i].what == 1 ? "step"
		       : hat[i].what == 2 ? "swing" : "tempo", hat[i].v);
		if      (hat[i].what == 0) { hock_set_delay(hat[i].v); }
		else if (hat[i].what == 1) { hock_set_step(hat[i].v); }
		else if (hat[i].what == 2) { hock_set_swing(hat[i].v); }
		else                       { hock_set_tempo(hat[i].v); }
	}
}

int main(int argc, char **argv)
{
	const char *notes = NULL, *seqnotes = NULL;
	long run = 0;
	int i, block = 1, do_map = 0, hstep = -1;

	hock_init();
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if      (!strcmp(a, "--mode"))    { hock_set_mode(atoi(NEXT)); }
		else if (!strcmp(a, "--tempo"))   { hock_set_tempo(atoi(NEXT)); }
		else if (!strcmp(a, "--delay"))   { hock_set_delay(atoi(NEXT)); }
		else if (!strcmp(a, "--step"))    { hock_set_step(atoi(NEXT)); }
		else if (!strcmp(a, "--level"))   { hock_set_level_q12(atoi(NEXT)); }
		else if (!strcmp(a, "--answers")) { hock_set_answers(atoi(NEXT)); }
		else if (!strcmp(a, "--hhuman"))  { hock_set_human(atoi(NEXT)); }
		else if (!strcmp(a, "--swing"))   { hock_set_swing(atoi(NEXT)); }
		else if (!strcmp(a, "--step-at")) { hstep = atoi(NEXT); }
		/*  THE SECOND PAGE'S OWN THREE, so that a check can drive SHIFT,
		    OCTAVE and REPEATS from here instead of only reading the map at
		    SHIFT 0 - which is what left Octave up and Octave down ignoring
		    SHIFT for four rounds with every check passing. CHANCE is left at
		    its home 100: a check that rolled for every answer would be
		    asserting the roll and not the pitch.  */
		else if (!strcmp(a, "--shift"))   { hock_set_shift_i(0, atoi(NEXT)); }
		else if (!strcmp(a, "--oct"))     { hock_set_oct_i(0, atoi(NEXT)); }
		else if (!strcmp(a, "--reps"))    { hock_set_reps_i(0, atoi(NEXT)); }
		/*  the chain, and hocket 1's own settings  */
		else if (!strcmp(a, "--chain"))   { chain = 1; }
		else if (!strcmp(a, "--accw"))    { NOTE_ACCW = atoi(NEXT); }
		else if (!strcmp(a, "--mode2"))   { hock_set_mode_i(1, atoi(NEXT)); }
		else if (!strcmp(a, "--delay2"))  { hock_set_delay_i(1, atoi(NEXT)); }
		else if (!strcmp(a, "--answers2")) {
			hock_set_answers_i(1, atoi(NEXT));
		}
		/*  AND HOCKET 1 HAS ITS OWN HUMAN, which defaults to 100 - the full
		    8 per cent. --hhuman sets hocket 0's only, so a chained test that
		    did not set this measured hocket 1's delay through a 4 per cent
		    jitter and called the arithmetic wrong.  */
		else if (!strcmp(a, "--hhuman2")) {
			hock_set_human_i(1, atoi(NEXT));
		}
		/*  --board p,p,...:noct  the sixteen pitch indices and the tuning's
		    notes per octave, so the pitch modes are testable  */
		else if (!strcmp(a, "--board")) {
			const char *v2 = NEXT;
			int bd[HOCK_NK], nb = 0, noct = 5;
			while (*v2 && nb < HOCK_NK) {
				bd[nb++] = atoi(v2);
				while (*v2 && *v2 != ',' && *v2 != ':') { v2++; }
				if (*v2 == ',') { v2++; } else { break; }
			}
			while (*v2 && *v2 != ':') { v2++; }
			if (*v2 == ':') { noct = atoi(v2 + 1); }
			if (nb == HOCK_NK) { hock_set_board(bd, noct); }
		}
		else if (!strcmp(a, "--sr"))      { hock_set_sr((uint32_t)atol(NEXT)); }
		else if (!strcmp(a, "--map"))     { do_map = 1; }
		else if (!strcmp(a, "--note"))    { notes = NEXT; }
		else if (!strcmp(a, "--seqnote")) { seqnotes = NEXT; }
		else if (!strcmp(a, "--run"))     { run = atol(NEXT); }
		else if (!strcmp(a, "--block"))   { block = atoi(NEXT); }
		else if (!strcmp(a, "--at")) {
			if (!hat_parse(NEXT)) { usage(); return 2; }
		}
		else { usage(); return 2; }
	}

	/*  SHIFT, OCT and REPS go on the END of this line, so a check that reads
	    the fields before them parses it unchanged - and hock_check.py finds
	    every field by keyword rather than by position anyway.  */
	printf("MODE %d %s DELAY %s HALVES %d STEP %d LEVEL %d ANSWERS %d "
	       "HHUMAN %d SWING %d SHIFT %d OCT %d REPS %d\n",
	       hock_mode(), hock_mode_name(hock_mode()), hock_delay_name(),
	       HOCK_DLYHALVES[hock_get_delay()], hock_get_step(),
	       hock_get_level_q12(), hock_get_answers(), hock_get_human(),
	       hock_get_swing(), hock_shift_i(0), hock_oct_i(0),
	       hock_reps_i(0));
	if (do_map) {
		for (i = 0; i < HOCK_NK; i++) {
			int ab = -1, ao = 0, ok = hock_answer(i, &ab, &ao);
			printf("M %d %d %d %d\n", i, ok ? ab : -1, ao, ok);
		}
	}
	if (run > 0) {
		long f = 0;
		while (f < run) {
			int n = block;
			if (f + n > run) { n = (int)(run - f); }
			hat_apply(f);
			play_due(notes, f, n, 0, hstep);
			play_due(seqnotes, f, n, 1, hstep);
			printf("T %ld\n", f);
			/*  hocket 0 first - its callback feeds hocket 1 -
			    then hocket 1's own queue, which is the order app.c's
			    app_frame() runs them in.  */
			hock_advance_i(0, (uint32_t)n, chain ? say_chain : say);
			if (chain) { hock_advance_i(1, (uint32_t)n, say1); }
			f += n;
		}
		printf("PENDING %d ANSWERS %ld LOST %ld\n",
		       hock_pending(), hock_answers(), hock_lost());
	}
	if (!do_map && run <= 0) { usage(); return 2; }
	return 0;
}
#endif
