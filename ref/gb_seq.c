/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  THE SEQUENCER. Read ref/gb_seq.h first.
 *
 *  THE CLOCK, which is the only part of this file with any thought in it.
 *
 *  A pulse is 1/960 of a beat. Frames come in, pulses come out, and the
 *  conversion carries its remainder:
 *
 *      rem += frames * (bpm * 960);
 *      while (rem >= sr * 60) { rem -= sr * 60; pulse++; }
 *
 *  which is exact: a pulse is sr*60 / (bpm*960) frames, the remainder is kept
 *  to the frame, and nothing drifts however long it runs. The numbers stay
 *  inside 32 bits on purpose - at the widest, 128 frames at 240 bpm is 29.5
 *  million - because a 64-bit multiply on this chip is a library call and the
 *  build's own check watches for one beside a load.
 *
 *  A step falls due at an absolute pulse count:
 *
 *      target(k) = k * pps + (k odd ? swing : 0)
 *      pps       = 960 * DIVTICKS[rate] / STEP_TICKS     (240 at 1/16)
 *      swing     = pps * pct / 200
 *
 *  so SWING at 75 % puts the off-beat 37.5 % of a step late - a hard shuffle,
 *  not a stumble - and a pair of steps still takes exactly two steps, so the
 *  bar does not move. The parity is the ABSOLUTE step's, not the pattern's, so
 *  a pattern with an odd number of steps keeps its swing against the beat
 *  instead of flipping every time round.
 *
 *  THE GRID HAS AN ANCHOR. target() is reckoned from (base_step, base_pulse)
 *  rather than from step 0, and a change of step length while the pattern
 *  runs moves the anchor to the clock's present position. Without it,
 *  changing RATE from a long division to a short one leaves `pulse` where the
 *  old division carried it while every target shrinks, and fire_due's `while`
 *  discharges every step it is behind on in ONE block - dozens of strikes on
 *  a single sample, in the audio interrupt. TEMPO needs no anchor: it changes
 *  how fast pulses arrive, not where the targets are, and 128 frames at
 *  240 bpm is 11 pulses against a step of 240 at the fastest division. SWING
 *  needs none either: it moves only the odd steps' offset, by at most 0.375
 *  of a step, so it can bring at most the one pending step forward.
 *  tools/seq_check.py measures all three.
 *
 *  WHAT HAPPENS AT STEP 128. It stops recording and says so - seq_full() -
 *  rather than wrapping round and writing over step 1, because a player who
 *  runs off the end of a 128-step pattern has lost their place and quietly
 *  eating the beginning of it would be the worse of the two surprises.
 */
#ifndef GB_SEQ_EMBED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
#include "gb_seq.h"

/*  SEQ_NOTES A STEP, which is two. Unused notes hold SEQ_REST, and a rest
    step is SEQ_REST in all of them - so "is this a rest" is still the one
    test it always was, on note 0. The count is named and not written out
    here, because it has already changed once: this comment said FOUR until
    the load limit took it to two.  */
static int8_t   pat[SEQ_MAX][SEQ_NOTES];
/*  ---- AND THE OCTAVE EACH OF THEM WAS PLAYED AT.
 *
 *  A PLANE BESIDE THE BARS AND NOT A WIDER pat[], which is the one decision
 *  in here worth writing down. Every loop in this file that walks a step
 *  tests `pat[i][k] == SEQ_REST`, and a rest is a rest whatever octave is
 *  beside it - so the bars keep their own array, their own rest code and
 *  every test that already reads them, and the octave is a second array
 *  indexed the same way. Packing the two into one byte would have made
 *  "is this a rest" a mask and touched every one of those tests.
 *
 *  WHAT THE NUMBER IS: the keys' octave LESS the sequence's own OCTAVE at the
 *  moment the note went in, clamped to SEQ_OCT_LO..SEQ_OCT_HI. ZERO IS "AT
 *  THE OCTAVE KNOB" - so a pattern from before version 20 reads 0 everywhere
 *  and sounds exactly as it did, and the conversion is the absence of bytes
 *  rather than arithmetic over them. See gb_seq.h for the ruling it comes
 *  from.
 *
 *  256 bytes, and 256 more for the undo copy.  */
static int8_t   poc[SEQ_MAX][SEQ_NOTES];
static int16_t  n_steps;
/*  AND ONE SPARE COPY OF BOTH, for the one level of undo - see seq_mark()
    and seq_undo() far below, where the pattern's own editing lives. They are
    declared up here only because seq_init() clears them.  */
static int8_t   und[SEQ_MAX][SEQ_NOTES];
static int8_t   und_poc[SEQ_MAX][SEQ_NOTES];
static int16_t  und_len;
static uint8_t  und_have;
/*  ---- AND ONE BIT A NOTE: "DO NOT SOUND THIS ONE THE FIRST TIME THE
 *  SEQUENCER ARRIVES AT IT".
 *
 *  THE RULE IS THE OWNER'S: he hears only what he plays. A note added to a
 *  step the sequencer has NOT yet reached this pass would otherwise be struck
 *  twice over - once by the key, and again a moment later when the clock got
 *  to the step it snapped to. So the sequencer does not sound a note during
 *  the pass in which it was recorded; it plays it from the next time round.
 *
 *  AND THE RULE IS WRITTEN WITHOUT THE WORD "PASS", because five of the nine
 *  directions have no such thing: Random and Drunk never come round, they
 *  just arrive. "Hold it until the sequencer next ARRIVES at that step" says
 *  the same thing on all nine and needs no lap counter.
 *
 *  ONLY A FORWARD SNAP IS HELD. A note snapped BACKWARDS went into a step the
 *  clock has already left, so the sequencer cannot reach it again until the
 *  walk comes round - it was never going to sound twice, and holding it would
 *  cost it a whole lap of silence instead. seq_snap_step_d() is what reports
 *  which of the two happened, and it knows because forwards is the peek and
 *  backwards is the latched answer.
 *
 *  THE BITS ARE NOT SAVED. They describe this pass and not the pattern, so
 *  pat_pack() never sees them and no save version moves. 32 bytes.
 */
static uint8_t  hld[(SEQ_MAX * SEQ_NOTES + 7) / 8];

static int hld_at(int i, int k)
{
	int b = i * SEQ_NOTES + k;
	return (hld[b >> 3] >> (b & 7)) & 1;
}

static void hld_put(int i, int k, int on)
{
	int b = i * SEQ_NOTES + k;
	if (on) { hld[b >> 3] |= (uint8_t)(1u << (b & 7)); }
	else    { hld[b >> 3] &= (uint8_t)~(1u << (b & 7)); }
}

/*  AN OCTAVE ON ITS WAY IN. The panel is trusted for nothing here: the
    difference it hands over is the difference between two clamped dials, so
    it cannot be outside the range - and it is clamped anyway, because the
    MIDI record tool and a preset off another unit reach the same array.  */
static int oct_fit(int o)
{
	return o < SEQ_OCT_LO ? SEQ_OCT_LO : (o > SEQ_OCT_HI ? SEQ_OCT_HI : o);
}

/*  EVERY HOLD DROPPED. Called wherever the pattern or the clock is replaced
    under them - a new pattern, PLAY from the top, a grow, the undo - because
    a bit left behind would silence a note the player never added.  */
static void hld_none(void)
{
	unsigned i;
	for (i = 0; i < sizeof hld; i++) { hld[i] = 0u; }
}

/*  ---- STEPS, DENSITY AND DIRECTION --------------------------------------
 *
 *  THREE THINGS THAT SHAPE WHAT IS PLAYED WITHOUT TOUCHING WHAT WAS
 *  RECORDED: shortening must not lose the recorded steps, and turning it back
 *  up must bring them back. None of them writes to pat[] - they are read at
 *  the moment a step fires.
 *
 *  STEPS plays only the first N of what was recorded. 0 means all of it.
 *
 *  DENSITY drops whole steps, and it MUST BE MONOTONIC: turning it up never
 *  removes a step that was playing and turning it down never adds one. That
 *  is why it is NOT per-step probability, which would re-roll every pass and
 *  could do either. Every step gets ONE fixed value, rolled once and kept,
 *  and the knob is a threshold against it - so the same steps drop every
 *  pass, and moving the knob can only ever cross a step in one direction.
 *  A two-note chord is one step and is dropped or kept whole, because the
 *  decision is made per step and not per note.
 *
 *  DIRECTION walks the steps forward, backward, or back-and-forth. The
 *  back-and-forth turn does not repeat the end steps: with four steps it is
 *  0 1 2 3 2 1 and round again, which is a six-step cycle.  */
/*  NINE DIRECTIONS. The first three keep the numbers they had when there were
    only three, so a saved record and a test script still mean what they
    said.  */
#define SEQ_DIR_FWD    0
#define SEQ_DIR_BACK   1
#define SEQ_DIR_PING   2   /* back-and-forth */
#define SEQ_DIR_CONV   3   /* converge: first, last, second, second-last... */
#define SEQ_DIR_DIV    4   /* diverge: from the middle outward */
#define SEQ_DIR_ODDEVEN 5  /* odds then evens */
#define SEQ_DIR_DRUNK  6   /* one step forward or back at random */
#define SEQ_DIR_SHUF   7   /* a scrambled order, the same every pass */
#define SEQ_DIR_RAND   8   /* a fresh draw every step */
#define SEQ_NDIR       9
static uint8_t den_v[SEQ_MAX];      /* one fixed value a step, 0..255     */
static int     DENSITY = 100;       /* the threshold, 0 to 100            */
static int     STEPS = 0;           /* play the first N; 0 is all of them */
static int     DIR = SEQ_DIR_FWD;
/*  ROTATE shifts which recorded step is played first, and
    ACCENT marks every Nth step louder - 0 off, else every 2nd, 3rd or 4th.  */
static int     ROT = 0;
static int     ACC = 0;
/*  HUMAN on the sequence's own timing, the same law and range as the hockets'
    HUMAN: a draw of +/- 8 per cent scaled by the knob.  */
static int     HUMANP = 0;
/*  THE ACCENT IS A SHAPE AND AN AMOUNT, not one of a few fixed divisions.
    ACC holds the shape (SEQ_ACC_*) and ACCAMT
    how far it goes, 0 to 100. SHUFFLE's scatter is one draw a step, dealt
    from a seed so the same seed gives the same pattern every pass.  */
static int     ACCAMT = 0;
/*  SPAN. Its power-up value is ALL, which is the span the ramps behave as
    though they have when there is no span knob at all.

    COLOUR IS NOT HERE, and deliberately: it is an ARGUMENT to
    seq_accent_parts() rather than a setting this file holds, because that
    function is a pure mapping that the panel and tools/accent_check.py both
    call and neither of them should have to push a value into the engine
    first in order to get the right answer out of it. The panel keeps COLOUR in
    gb.seq_acccol and hands it over at the strike, which is also what lets
    the hockets' own HOCKET knob pass a different AMOUNT through the same
    mapping. SEQ_ACC_COL_HOME, in gb_seq.h, is where the power-up value
    lives.  */
static int     ACCSPAN = SEQ_ACC_SPAN_ALL;
static uint8_t accv[SEQ_MAX];
/*  SHUFFLE's order, dealt once and the same every pass until RECAST.
    It is a permutation of the whole table and is FILTERED to the steps in
    play, so shortening the pattern with STEPS keeps the same relative order
    instead of dealing a different one.  */
static uint8_t shuf[SEQ_MAX];
/*  DRUNK IS A WALK AND A WALK HAS STATE, where every other direction is a
    pure function of the step number. It is memoised on the step number
    instead: step_at() is called BOTH by seq_pos() - which asks about the
    current step, repeatedly, without advancing - and by fire_due(), which
    asks once and then increments. So the only patterns of access are "the
    same t again" and "the next t", and those are the two this handles. A
    jump re-seeds from the forward position rather than pretending to know
    where a walk that never happened would have got to.  */
static uint32_t drunk_t = 0xFFFFFFFFu;
static uint32_t drunk_p;
/*  the GAIN of the step now firing, 0 to 4096, latched by fire_due(). A gain
    and not a flag, because the shapes are continuous.  */
static int32_t fire_acc = 4096;
/*  THE CLOCK STEP THE FIRING NOTE SITS ON, latched the same way - and it is
    what the hockets must be told, for two reasons.

    ONE: THE SWING IS ON THE CLOCK, NOT ON THE PATTERN. target() makes step k
    late when `k & 1`, and k is sstep - the count of steps since PLAY.
    seq_pos() is the PATTERN POSITION after the direction and ROTATE have had
    their way with it, and the two agree only under Forward, with ROTATE 0,
    and an even pattern length. Under Backward, Converge, Random or any of the
    nine, with an odd STEPS, or with an odd ROTATE, a hocket handed seq_pos()
    is told the wrong parity and takes the long gap for the short one.

    TWO: seq_pos() WOULD BE OFF BY ONE. fire_due() increments sstep BEFORE it
    calls the strike callback, and seq_pos() recomputes from sstep - so what
    the hocket read would be the NEXT step and not the one it is answering.

    Latched here, before the increment, so it is the firing step's own.  */
static int32_t fire_step = -1;
/*  and the PATTERN step that clock step landed on - see fire_due()  */
static int32_t fire_pos = -1;

/*  one draw, from a step number and a salt - the same hash the roll uses  */
static uint32_t seq_hash(uint32_t a, uint32_t b)
{
	uint32_t h = a * 0x9E3779B1u + b * 0x85EBCA77u;
	h ^= h >> 15; h *= 0x2545F491u; h ^= h >> 13; h *= 0x9E3779B1u;
	h ^= h >> 16;
	return h;
}

/*  how many steps are in play: the recorded length, or the first N of it  */
static int in_play(void)
{
	int n = n_steps;
	if (STEPS > 0 && STEPS < n) { n = STEPS; }
	return n;
}

/*  WHICH STEP A TURN NUMBER LANDS ON, which is the whole of DIRECTION. The
    back-and-forth cycle is 2n-2 long for n > 1, and the two ends appear
    once each rather than twice.  */
static uint32_t step_at(uint32_t t, int n)
{
	uint32_t m, i, k;
	int j;
	if (n <= 1) { return 0; }
	switch (DIR) {
	case SEQ_DIR_BACK:
		return (uint32_t)(n - 1) - t % (uint32_t)n;
	case SEQ_DIR_PING:
		m = t % (uint32_t)(2 * n - 2);
		return m < (uint32_t)n ? m : (uint32_t)(2 * n - 2) - m;
	case SEQ_DIR_CONV:
		/*  first, last, second, second-last... With an odd n the middle
		    step is reached once, by the last pair's first half.  */
		m = t % (uint32_t)n;
		return (m & 1u) ? (uint32_t)(n - 1) - m / 2u : m / 2u;
	case SEQ_DIR_DIV:
		/*  from the middle outward: the mirror of converge, so it is the
		    same walk read from the far end.  */
		m = (uint32_t)(n - 1) - t % (uint32_t)n;
		return (m & 1u) ? (uint32_t)(n - 1) - m / 2u : m / 2u;
	case SEQ_DIR_ODDEVEN:
		/*  ODDS THEN EVENS, counting the steps as a player does - the 1st,
		    3rd, 5th and so on, then the 2nd, 4th, 6th. So it is the EVEN
		    INDICES first (0, 2, 4...) and the odd ones after.  */
		m = t % (uint32_t)n;
		k = (uint32_t)((n + 1) / 2);         /* how many odd-numbered steps */
		return m < k ? m * 2u : (m - k) * 2u + 1u;
	case SEQ_DIR_DRUNK:
		if (t == drunk_t) { return drunk_p; }
		if (t != drunk_t + 1u) {
			drunk_t = t;
			drunk_p = t % (uint32_t)n;
			return drunk_p;
		}
		/*  one step forward or back, and never standing still: the low bit
		    of a fresh draw picks the sign.  */
		if (seq_hash(t, 0x5EEDu) & 1u) {
			drunk_p = (drunk_p + 1u) % (uint32_t)n;
		} else {
			drunk_p = (drunk_p + (uint32_t)n - 1u) % (uint32_t)n;
		}
		drunk_t = t;
		return drunk_p;
	case SEQ_DIR_SHUF:
		/*  the dealt order, filtered to the steps in play. O(SEQ_MAX) and
		    called at step rate and by seq_pos(), which at SEQ_MAX is
		    nothing - and it is what keeps the order stable when STEPS
		    shortens the pattern.  */
		m = t % (uint32_t)n;
		i = 0;
		for (j = 0; j < SEQ_MAX; j++) {
			if ((int)shuf[j] < n) {
				if (i == m) { return (uint32_t)shuf[j]; }
				i++;
			}
		}
		return m;                            /* unreachable: i reaches n */
	case SEQ_DIR_RAND:
		return seq_hash(t, 0xA11Du) % (uint32_t)n;
	default:
		return t % (uint32_t)n;
	}
}

/*  ROTATE, applied AFTER the direction. The direction says which
    position in the walk this step is; rotate says which recorded step sits at
    position 0. Doing it in this order means rotate shifts the pattern under
    every direction, instead of only making sense under Forward.  */
static uint32_t step_rot(uint32_t t, int n)
{
	uint32_t s = step_at(t, n);
	if (n <= 1 || ROT == 0) { return s; }
	return (s + (uint32_t)ROT) % (uint32_t)n;
}

/*  THE SAME ANSWER, ASKED WITHOUT CHANGING ANYTHING. Snapping a played note
 *  has to ask which step the clock is ABOUT to reach, and under Drunk that
 *  question has a side effect: step_at() keeps the walk's own position in
 *  drunk_t and drunk_p, and asking about t = drunk_t + 1 takes a step for it.
 *  Ask twice and the walk has moved twice; ask once and the note lands where
 *  the sequence is no longer going.
 *
 *  SO THE STATE IS SAVED AND PUT BACK, rather than the arithmetic being
 *  written out a second time here. A second copy of the drunk walk would be a
 *  second thing to keep in step with the first, and the first missed update
 *  would put notes on steps the pattern does not play. Every other direction
 *  is a pure function of t and is unaffected either way.  */
static uint32_t step_rot_peek(uint32_t t, int n)
{
	uint32_t kt = drunk_t, kp = drunk_p, s;
	s = step_rot(t, n);
	drunk_t = kt;
	drunk_p = kp;
	return s;
}

void seq_set_steps(int n)      { STEPS = n < 0 ? 0 : n; }
int  seq_steps(void)           { return STEPS; }
void seq_set_density(int pct)  { DENSITY = pct < 0 ? 0 : (pct > 100 ? 100 : pct); }
int  seq_density(void)         { return DENSITY; }
void seq_set_dir(int d)
{
	DIR = (d < 0 || d >= SEQ_NDIR) ? 0 : d;
	/*  a direction change re-seeds the walk rather than carrying a position
	    from a different direction into it  */
	drunk_t = 0xFFFFFFFFu;
}
int  seq_dir(void)             { return DIR; }

/*  ROTATE  */
void seq_set_rot(int r)        { ROT = r < 0 ? 0 : r; }
int  seq_rot(void)             { return ROT; }
void seq_set_human(int pct)    { HUMANP = pct < 0 ? 0 : (pct > 100 ? 100 : pct); }
int  seq_human(void)           { return HUMANP; }
void seq_set_accent(int a)     { ACC = (a < 0 || a >= SEQ_NACC) ? 0 : a; }
int  seq_accent(void)          { return ACC; }
/*  anything outside the knob's travel is ALL, which is the
    power-up value - the same rule seq_set_accent() follows for the shape.  */
void seq_set_accent_span(int s)
{
	ACCSPAN = (s < SEQ_ACC_SPAN_MIN || s > SEQ_ACC_SPAN_ALL)
	          ? SEQ_ACC_SPAN_ALL : s;
}
int  seq_accent_span(void)     { return ACCSPAN; }
void seq_set_accent_amt(int a) { ACCAMT = a < 0 ? 0 : (a > 100 ? 100 : a); }
int  seq_accent_amt(void)      { return ACCAMT; }

/*  RECAST on the accent page deals SHUFFLE's scatter and nothing else.  */
void seq_recast_accent(uint32_t seed)
{
	uint32_t x = seed ? seed : 1u;
	int i;
	for (i = 0; i < SEQ_MAX; i++) {
		x = x * 1664525u + 1013904223u;
		accv[i] = (uint8_t)(x >> 24);
	}
}

/*  HOW LOUD THE STEP NOW FIRING IS, 0 to 4096.
 *
 *  THE ACCENT IS MADE BY HOLDING THE OTHER STEPS DOWN and never by pushing
 *  above the sequence's LEVEL. So this returns AT MOST 4096: an accented
 *  step is the LEVEL knob exactly and everything else is pulled under it by
 *  AMOUNT. At AMOUNT 0 every shape is flat because there is nothing to pull
 *  down by, which falls out of the arithmetic rather than being a special
 *  case.
 *
 *  THE SHAPES THAT FOLLOW THE PASS - the two ramps, Peak and Valley - are
 *  worked out from HOW FAR THROUGH THE PASS this step is, not from its
 *  position in the pattern. That is what makes them follow the sequence as it
 *  actually plays: STEPS shortens the pass and the ramp shortens with
 *  it; ROTATE moves which recorded step comes first and the ramp still
 *  starts at the start; a direction reads the steps in another order and the
 *  ramp still rises from the beginning of the pass to its end; and a step
 *  DENSITY drops still takes its place in the count, so the shape keeps its
 *  timing instead of bunching up.
 */
/*  IT RETURNS THE SHAPE'S OWN WEIGHT, and AMOUNT is not folded in here. An
    accent is three things - brightness, ring and level - graded by AMOUNT at
    different depths, so the thing that has to travel from the shape to the
    strike is the SHAPE'S RANK, 0 for "not emphasised" and 4096 for "most
    emphasised", with AMOUNT applied at the end by seq_accent_parts().

    It also means the hockets carry one number and not three, and that a
    player turning AMOUNT while an answer is in the air gets the new depth -
    which is the same rule the hocket's own LEVEL knob follows.  */
static int32_t acc_weight_q12(uint32_t t, int n)
{
	int32_t w;
	uint32_t m, half, d;
	/*  SEQ_ACC_NONE and not 4096. 4096 is the most emphasised step of a
	    shape and takes the full brightness lift, so returning it for "there
	    is no shape" brightens every step of everything - see the note on
	    SEQ_ACC_NONE in gb_seq.h.  */
	if (ACC == SEQ_ACC_OFF || ACCAMT <= 0 || n <= 0) { return SEQ_ACC_NONE; }
	/*  ---- THE SPAN, AND IT IS ONE LINE.
	 *
	 *  `n` arrives as in_play() - the sequence as it actually plays, after
	 *  STEPS, the direction, ROTATE and DENSITY - and that is what ALL
	 *  means, so ALL is the case that changes nothing. Any other span simply
	 *  replaces it, and everything below is unchanged: the two ramps, Peak
	 *  and Valley go on being worked out from how far through `n` this step
	 *  is, and Shuffle goes on reading the first `n` of its dealt table. So
	 *  one assignment turns "across the pass" into "across the span" for
	 *  every shape at once.
	 *
	 *  AND THE DRIFT IS FREE. `t` is the CLOCK step, which counts on past
	 *  the end of the pattern and is never reset to fit it, so a span that
	 *  does not divide the sequence walks its accents through the pattern
	 *  instead of landing on the same steps, which is the point of a span
	 *  that does not divide.
	 *
	 *  ONE DEGENERATE POSITION, and it is written down rather than hidden:
	 *  AT SPAN 2 PEAK AND VALLEY ARE FLAT. A triangle over two steps has no
	 *  middle, so Peak holds every step at its quiet end and Valley at its
	 *  loud end. Leaving span 2 changes the sound at once, so the knob still
	 *  does something there; it is the arithmetic of a two-step shape and
	 *  not a fault. The formulae themselves are untouched by SPAN, because a
	 *  preset saved with Peak at ALL has to come back sounding the same.  */
	if (ACCSPAN != SEQ_ACC_SPAN_ALL) { n = ACCSPAN; }
	m = t % (uint32_t)n;
	half = (uint32_t)n / 2u;
	d = (m <= half) ? m : (uint32_t)n - 1u - m;
	switch (ACC) {
	/*  PULSE: the first step of each span - m is the position WITHIN the
	    span. With the span at 2, 3 or 4 this is Every 2nd, Every 3rd and
	    Every 4th as well, which is why those are not separate shapes.  */
	case SEQ_ACC_PULSE: w = (m == 0u) ? 4096 : 0; break;
	/*  LAST: the last step of each span. At span 2 that is every second step
	    counting from the second, which is what Offbeats was.  */
	case SEQ_ACC_LAST:  w = (m == (uint32_t)n - 1u) ? 4096 : 0; break;
	case SEQ_ACC_UP:
		w = (n > 1) ? (int32_t)(m * 4096u / (uint32_t)(n - 1)) : 4096;
		break;
	case SEQ_ACC_DOWN:
		w = (n > 1) ? 4096 - (int32_t)(m * 4096u / (uint32_t)(n - 1))
		            : 4096;
		break;
	case SEQ_ACC_PEAK:
		w = half ? (int32_t)(d * 4096u / half) : 4096;
		break;
	case SEQ_ACC_VALLEY:
		w = half ? 4096 - (int32_t)(d * 4096u / half) : 4096;
		break;
	/*  SHUFFLE: a scattered pattern as long as the span, which loops,
	    because m runs 0..span-1 and the table is read at m. AT SPAN ALL it
	    is as long as the sequence as it plays and loops with it. EDIT deals a
	    new one over the WHOLE table, so a new deal changes every span length
	    at once.  */
	default:              /* SEQ_ACC_SHUF */
		w = accv[m % SEQ_MAX] < 128u ? 0 : 4096;
		break;
	}
	if (w < 0) { w = 0; }
	if (w > 4096) { w = 4096; }
	return w;
}

/*  ---- THE ACCENT'S THREE PARTS, graded by AMOUNT.
 *
 *    BRIGHTNESS, the main part. Accented steps get more of their upper
 *      overtones and the others a little less, SPLIT EITHER SIDE of where
 *      TILT is set - so this comes back as a signed dB per octave that is
 *      positive at the accented end and negative at the other. No new
 *      overtones, so nothing is spent.
 *    RING. Accented steps ring as DECAY says; the others are cut shorter, as
 *      if damped by hand. It comes back as a multiplier at or below 1, so an
 *      accent can never stretch the budget.
 *    LEVEL, the small part. Capped so an unaccented step is never more than
 *      ACC_LEV_DB below an accented one at ANY amount, which is what makes
 *      AMOUNT 100 an accent and not a gate.
 *
 *  IT IS HERE, IN THE ENGINE'S OWN FILE, and not in the panel, because two
 *  things need the same answer: the panel, which strikes with it, and
 *  tools/accent_check.py, which measures whether it can be heard. A copy in
 *  each is a copy that drifts.
 *
 *  THE DEPTHS WERE PICKED BY EAR from renders. They are named constants so
 *  that one can be moved without reading the arithmetic.
 */
void seq_accent_parts(int w_q12, int amt, int col, int *lev_q12,
                      int *tilt_mdb, int *ring_q12)
{
	/*  the depth of each part at AMOUNT 100, chosen by ear  */
	/*  BR_UP AND BR_DN ARE MILLIBELS and the first draft wrote decibels in
	    them: 4500 is 45 dB an octave, which on a partial three octaves up
	    is +135 dB. The check caught it as a 40 dB "brightness" difference
	    that was really the note being torn apart. 450 is 4.5 dB an octave,
	    against a TILT knob whose whole range is 12 either way.  */
	const int32_t BR_UP   = 300;    /* 3.0 dB/oct ADDED, fully accented    */
	const int32_t BR_DN   = 200;    /* 2.0 dB/oct off an unaccented step   */
	const int32_t RING_DN = 2250;   /* so an unaccented step rings 0.45    */
	const int32_t LEV_DN  = 819;    /* 0.20, which is 1.9 dB - the SMALL   */
	int32_t w, a, up, c, fb, fr;
	/*  NO ACCENT IS FLAT IN ALL THREE, and it arrives here as a negative
	    weight. Clamped to 0 instead - the most UNaccented step there is - it
	    would damp every note to 0.45 of DECAY and dull it by 2 dB an octave.
	    This is the one place that answers a negative weight.  */
	if (w_q12 < 0) {
		if (lev_q12)  { *lev_q12  = 4096; }
		if (tilt_mdb) { *tilt_mdb = 0; }
		if (ring_q12) { *ring_q12 = 4096; }
		return;
	}
	w = w_q12 > 4096 ? 4096 : w_q12;
	a = amt < 0 ? 0 : (amt > 100 ? 100 : amt);
	up = 4096 - w;                  /* how UNaccented this step is         */
	/*  ---- COLOUR, AS TWO FADERS THAT CROSS IN THE MIDDLE.
	 *
	 *  fb and fr are how much of the brightness and of the ring is in play,
	 *  in 100ths. The pair is built so that:
	 *
	 *    COLOUR 50   both 100 - the depths the accent has with no COLOUR
	 *                knob at all, so the power-up accent and a preset saved
	 *                without a COLOUR byte are bit-for-bit unchanged
	 *    COLOUR 0    brightness 100, ring 0 - a brighter strike, every step
	 *                ringing as DECAY says
	 *    COLOUR 100  brightness 0, ring 100 - a step that rings on while the
	 *                others are damped, with no tone difference at all
	 *
	 *  NEITHER IS EVER PUSHED ABOVE 100. Doubling the far part instead of
	 *  holding it makes 2 x RING_DN 4,500 against a 4,096 scale, which comes
	 *  out NEGATIVE and damps an unaccented step to silence - a gate, where
	 *  the unaccented notes just fade away, arriving by the back door of a
	 *  new knob. So COLOUR takes one part away rather than adding to the
	 *  other, and the accent can never be harsher than it is at 50.
	 *
	 *  WHICH MAKES EVERY CLICK DO SOMETHING: below the middle the ring is
	 *  moving, above it the brightness is, and at no point are both standing
	 *  still.  */
	c = col < 0 ? 0 : (col > 100 ? 100 : col);
	fb = c * 2 > 100 ? (100 - c) * 2 : 100;      /* brightness, 0..100 */
	fr = c * 2 < 100 ? c * 2 : 100;              /* ring,       0..100 */
	if (lev_q12) {
		/*  NOT SCALED BY COLOUR. It is the 1.9 dB that makes this an accent
		    rather than a filter sweep, and it is the same at every
		    COLOUR.  */
		*lev_q12 = 4096 - (int32_t)((int64_t)up * LEV_DN * a / (4096 * 100));
	}
	if (ring_q12) {
		*ring_q12 = 4096 - (int32_t)((int64_t)up * RING_DN * a * fr
		                             / (4096 * 100 * 100));
	}
	if (tilt_mdb) {
		/*  SPLIT EITHER SIDE: w scales the lift, up scales the cut, so a
		    shape's middle comes out near zero and the two ends move in
		    opposite directions from where TILT is set.  */
		*tilt_mdb = (int32_t)(((int64_t)w * BR_UP - (int64_t)up * BR_DN)
		                      * a * fb / (4096 * 100 * 100));
	}
}
/*  THE SHAPE'S WEIGHT FOR THE STEP NOW FIRING, 0 to 4096, read inside the
    app's strike callback. A WEIGHT and not a gain - 0 is the least emphasised
    step of the shape and 4096 the most, with AMOUNT applied by
    seq_accent_parts(). AT SHAPE OFF IT IS SEQ_ACC_NONE, which is the only
    value that comes out flat in all three parts; 4096 there would be the most
    emphasised step of a shape, so "Off" would brighten everything instead of
    doing nothing.  */
int  seq_fire_accent(void)     { return fire_acc; }
/*  and the octave of the note being struck right now - see fire_due()  */
static int8_t fire_oct;
int  seq_fire_oct(void)        { return fire_oct; }


/*  SHUFFLE's order. Dealt from the seed it is handed, so the same
    seed always gives the same scramble - a Fisher-Yates over the whole table,
    which step_at() then filters to the steps in play.  */
void seq_recast_shuffle(uint32_t seed)
{
	uint32_t x = seed ? seed : 1u;
	int i, j;
	for (i = 0; i < SEQ_MAX; i++) { shuf[i] = (uint8_t)i; }
	for (i = SEQ_MAX - 1; i > 0; i--) {
		uint8_t tmp;
		x = x * 1664525u + 1013904223u;
		j = (int)((x >> 16) % (uint32_t)(i + 1));
		tmp = shuf[i]; shuf[i] = shuf[j]; shuf[j] = tmp;
	}
	drunk_t = 0xFFFFFFFFu;
}

/*  RECAST ON THIS PAGE RE-ROLLS WHICH STEPS DENSITY DROPS AND NOTHING ELSE.
    One draw a step from the seed it is handed, so the same seed always gives
    the same pattern of drops.  */
void seq_recast_density(uint32_t seed)
{
	int i;
	uint32_t x = seed ? seed : 1u;
	for (i = 0; i < SEQ_MAX; i++) {
		x = x * 1664525u + 1013904223u;
		den_v[i] = (uint8_t)(x >> 24);
	}
}

/*  is this step played at all? DENSITY 100 plays every one.  */
static int step_on(uint32_t s)
{
	if (DENSITY >= 100) { return 1; }
	if (DENSITY <= 0) { return 0; }
	/*  the threshold, in the same 0..255 the values are drawn in. `<` and
	    not `<=` so that DENSITY 0 really is silence and no value can sneak
	    through at the bottom.  */
	return (int)den_v[s % SEQ_MAX] < DENSITY * 255 / 100;
}

/*  THE STEP BEING BUILT. -1 when none is open. While a step is open every
    white key joins it; it closes when the last key lifts, when a black key
    asks for a rest, or when REC is let go.  */
static int16_t  open_step = -1;
static uint8_t  rec_on, rec_armed, play_on, was_full;
static uint8_t  RATE = 7;              /* 1/16, the last on the list */
static uint16_t BPM = 120;
static uint8_t  SWING;                 /* 0 to 75 % */
static uint32_t SR = 44100;
static uint32_t rem;                   /* frames not yet turned into pulses */
static uint32_t pulse;                 /* pulses since PLAY */
static uint32_t sstep;                 /* steps since PLAY, counted absolutely */
/*  THE GRID'S ANCHOR. base_step falls due at base_pulse and the steps after
 *  it follow at one pps each. At PLAY both are zero, which reduces to
 *  `target(k) = k * pps`. A RATE change while playing moves them to HERE AND
 *  NOW, so the grid picks up from the current position instead of leaving
 *  every target behind the clock.  */
static uint32_t base_pulse;            /* the pulse base_step falls due at */
static uint32_t base_step;             /* the first step on the current grid */
/*  ---- THE PULSE RATE, DRIVEN FROM OUTSIDE.
 *
 *  WHAT IS SLAVED IS THE RATE, NOT THE PULSE: the 960 ppq accumulator below
 *  is untouched - `rem += n * den` and a pulse every time it passes `num` -
 *  and all that changes is where `den` comes from, BPM * SEQ_PPQ when this is
 *  0 and the follower's figure when it is not. So swing and HUMAN keep their
 *  full resolution, and the phase correction stays bounded.
 *
 *  WHY NOT STEP THE PULSE 40 AT A TIME (one MIDI clock is exactly 40 of
 *  these, 960 / 24): target() works out swing as p * SWING / 200 and HUMAN as
 *  a fraction of p, both in PULSES. On a grid that only ever advanced 40 at a
 *  time, a 50 % swing at 1/16 - 60 pulses - would land at 80, and both
 *  controls would quantise to a 24th of a beat. That is about 21 ms at
 *  120 bpm, and it would be plainly audible.
 *
 *  THE UNITS ARE THE INTERNAL ONES ON PURPOSE, so there is one accumulator
 *  and not two: den = BPM * SEQ_PPQ, so 120 bpm is 115,200 either way. The
 *  follower computes 2,400,000,000 / (the clock period in microseconds),
 *  which comes to 115,201 at 120 bpm - a part in 115,000, and the phase
 *  correction takes care of the rest.  */
static uint32_t EXT_DEN;               /* 0: internal, BPM * SEQ_PPQ */

static uint32_t den_now(void)
{
	return EXT_DEN ? EXT_DEN : (uint32_t)BPM * (uint32_t)SEQ_PPQ;
}

static uint32_t pps(void)              /* pulses in one step */
{
	return (uint32_t)SEQ_PPQ * (uint32_t)DIVTICKS[RATE] / (uint32_t)STEP_TICKS;
}

/*  HOW LATE HUMAN MAKES STEP k.
 *
 *  THE GRID IS THE EARLIEST A STEP CAN BE, and HUMAN only ever pushes it
 *  LATER. A two-sided jitter reads more natural on paper, but a step that
 *  fired before its own grid position could overtake the one in front of it
 *  - and target() is an unsigned pulse count, so an early step 0 would wrap
 *  rather than go negative. Late-only cannot do either, and against a swung
 *  grid it is the same thing a player does anyway.
 *
 *  The band is the hockets' own: 8 per cent at the knob's top, drawn from
 *  the same hash, so the two HUMANs feel like one control.
 */
static uint32_t human_late(uint32_t k, uint32_t p)
{
	uint32_t h;
	if (HUMANP <= 0) { return 0u; }
	h = seq_hash(k, 0x4A17u) % 161u;        /* 0 .. 160, tenths of a % */
	return p * h * (uint32_t)HUMANP / 100000u;
}

/*  THE GRID STEP k SITS ON, swing included and HUMAN not.
 *
 *  It is split out of target() because SNAPPING A PLAYED NOTE MUST NOT
 *  QUANTISE AGAINST HUMAN. HUMAN's lateness is hashed off the ABSOLUTE clock
 *  step, so it is a different amount every pass; quantising to it would move
 *  the boundary between one step and the next on every lap, for no musical
 *  gain - the player is aiming at the grid, and the step the note lands on
 *  gets humanised afterwards like any other.
 *
 *  SWING IS IN, because swing is not jitter: at 75 the gaps really do run
 *  1.375 and 0.625 of a step, and the nearest step is the nearest step the
 *  player HEARD.
 *
 *  k is never below base_step: fire_due only ever asks about sstep, a
 *  re-anchor sets base_step to sstep, and snap_grid() below refuses to ask
 *  about a step behind the anchor. So the subtraction cannot wrap.  */
static uint32_t grid_at(uint32_t k)
{
	uint32_t p = pps();
	return base_pulse + (k - base_step) * p
	       + ((k & 1u) ? p * (uint32_t)SWING / 200u : 0u);
}

static uint32_t target(uint32_t k)     /* the pulse step k falls on */
{
	return grid_at(k) + human_late(k, pps());
}

/*  RE-ANCHOR: the grid starts again from the clock's present position, with
 *  the next step one NEW step away. Called when the step length changes under
 *  a running pattern. It fires nothing itself, and because base_pulse is in
 *  the future by a whole step, the first fire_due after it can match at most
 *  once - which is what the "no burst" check measures.  */
static void regrid(void)
{
	if (!play_on) { return; }
	base_step  = sstep;
	base_pulse = pulse + pps();
}

void seq_init(void)
{
	seq_clear();
	rec_on = play_on = was_full = 0;
	RATE = 7;
	BPM = 120;
	SWING = 0;
	SR = 44100;
	rem = pulse = sstep = 0;
	fire_step = fire_pos = -1;
	base_pulse = base_step = 0;
	/*  the page's own three start where they do nothing - the full
	    length, every step, forward - so an instrument nobody has touched
	    plays exactly what was recorded  */
	STEPS = 0;
	DENSITY = 100;
	DIR = SEQ_DIR_FWD;
	seq_recast_density(20261127u);
	/*  and no undo to put back: a unit that has just powered up has nothing
	    a hold on REC could restore, and seq_have_undo() is what the panel
	    reads to say so  */
	und_len = 0;
	und_have = 0u;
}

void seq_clear(void)
{
	int i;
	for (i = 0; i < SEQ_MAX; i++) {
		int k;
		for (k = 0; k < SEQ_NOTES; k++) {
			pat[i][k] = (int8_t)SEQ_REST;
			poc[i][k] = 0;
		}
	}
	n_steps = 0;
	open_step = -1;
	was_full = 0;
	hld_none();
}

/*  REC. Starting a recording clears the pattern, which is the JX-3P's own
    behaviour: there is no insert and no overdub, you play the part again.  */
/*  REC ARMS; IT DOES NOT CLEAR. The old sequence is replaced only when the
 *  first step of a new one is entered, and a bare tap on REC changes nothing.
 *
 *  So starting a recording only arms it, and the pattern is cleared by the
 *  FIRST step that actually goes in. Hold REC, play nothing, let go, and the
 *  old pattern is still there and still playing - which is what a player
 *  wants when they reach for REC and change their mind, and what clearing on
 *  the button-down would take away.
 */
void seq_rec(int on)
{
	if (on && !rec_on) { rec_armed = 1u; }
	rec_on = on ? 1u : 0u;
	/*  letting REC go closes whatever was being built, so a chord still held
	    when REC is released is kept and not lost  */
	if (!on) { rec_armed = 0u; seq_rec_lift(); }
}

int seq_recording(void) { return rec_on; }

/*  A STEP OF ITS OWN, closed at once: a rest, and the host's one-note-per-
    character pattern string.  */
static void rec_put(int bar)
{
	if (!rec_on) { return; }
	/*  the first step of a new recording is what replaces the old pattern  */
	if (rec_armed) {
		seq_clear();
		rec_armed = 0u;
	}
	if (n_steps >= SEQ_MAX) { return; }
	pat[n_steps][0] = (int8_t)bar;
	poc[n_steps][0] = 0;
	n_steps++;
	if (n_steps >= SEQ_MAX) {          /* the ceiling: stop, and say so */
		rec_on = 0;
		was_full = 1;
	}
}

/*  A WHITE KEY. It opens a step if none is open, and joins the open one if
    there is. The step is counted in n_steps the moment it opens, so the
    screen and seq_pos() see it being built; seq_rec_lift() only closes it.  */
void seq_rec_key(int bar) { seq_rec_key_o(bar, 0); }

void seq_rec_key_o(int bar, int oct)
{
	int k;
	int o = oct_fit(oct);
	if (bar < 0 || bar > 15) { return; }
	if (!rec_on) { return; }
	if (rec_armed) {
		seq_clear();
		rec_armed = 0u;
	}
	if (open_step < 0) {
		if (n_steps >= SEQ_MAX) { return; }
		open_step = n_steps;
		n_steps++;
		pat[open_step][0] = (int8_t)bar;
		poc[open_step][0] = (int8_t)o;
		if (n_steps >= SEQ_MAX) {      /* the ceiling: stop, and say so */
			rec_on = 0;
			was_full = 1;
			open_step = -1;
		}
		return;
	}
	/*  the open step: the first free note takes it, and a key OVER THE LIMIT
	    IS IGNORED rather than stealing one of the notes already in the step
	    or opening a step of its own. The limit is SEQ_NOTES, which is 2 from
	    27 November - so this is where a third key on one step is dropped.  */
	for (k = 0; k < SEQ_NOTES; k++) {
		if (pat[open_step][k] == (int8_t)SEQ_REST) {
			pat[open_step][k] = (int8_t)bar;
			poc[open_step][k] = (int8_t)o;
			return;
		}
		/*  ALREADY IN MEANS THE SAME KEY AT THE SAME OCTAVE. The same white
		    key an octave apart is two notes and makes a chord of the step -
		    which is the whole point of the octave being stored: without the
		    second half of this test the upper note would be thrown away as a
		    repeat and the player would hear it go in and never come back.  */
		if (pat[open_step][k] == (int8_t)bar
		    && poc[open_step][k] == (int8_t)o) { return; }
	}
}

/*  THE LAST KEY LIFTED. Safe to call when nothing is open, which is what lets
    app.c call it on every release without knowing whether one was.  */
void seq_rec_lift(void) { open_step = -1; }

/*  A BLACK KEY IS STILL A REST, and it closes a chord first: a rest is a step
    of its own and cannot join one.  */
void seq_rec_rest(void)
{
	seq_rec_lift();
	rec_put(SEQ_REST);
}

void seq_play(int on)
{
	play_on = (on && n_steps > 0) ? 1u : 0u;
	rem = pulse = sstep = 0;           /* from the top, every time */
	fire_step = fire_pos = -1;         /* and no step has fired */
	base_pulse = base_step = 0;        /* and step 0 is due at pulse 0 */
	/*  and no note is held over: the pass a hold belonged to is gone. PAUSE
	    and CONTINUE do NOT do this, because they resume the same pass - a
	    note still ahead of the clock is still ahead of it.  */
	hld_none();
}

int seq_playing(void) { return play_on; }

/*  ---- WHAT MIDI START, CONTINUE AND STOP NEED.
 *
 *  seq_play(1) is START: from the top, every time. The other two are these:
 *
 *    seq_resume()   MIDI CONTINUE: play again from exactly where it stopped.
 *    seq_pause()    MIDI STOP: stop where it is, keeping the position.
 *
 *  seq_play(0) CANNOT serve as stop, which is the thing to know here: it
 *  zeroes rem, pulse, sstep and the grid anchor along with play_on, so a stop
 *  followed by a continue would resume from the top and the continue would be
 *  a second start.  */
void seq_resume(void)
{
	if (n_steps > 0) { play_on = 1u; }
}

void seq_pause(void) { play_on = 0u; }

void seq_set_den(uint32_t den) { EXT_DEN = den; }
uint32_t seq_den(void) { return den_now(); }

void seq_set_sr(uint32_t hz)  { if (hz) { SR = hz; } }
void seq_set_tempo(int bpm)   { BPM = (uint16_t)(bpm < 40 ? 40 : bpm > 240 ? 240 : bpm); }
void seq_set_swing(int pct)   { SWING = (uint8_t)(pct < 0 ? 0 : pct > 75 ? 75 : pct); }
/*  CHANGING RATE UNDER A RUNNING PATTERN, which is why the grid is anchored.
 *  Moving RATE on its own leaves `pulse` where the old division took it while
 *  every `target()` shrinks with the new one, and the `while` in fire_due then
 *  fires every step it is suddenly behind on - about fifteen times the steps
 *  already played, going 1 bar to 1/16 - as one burst of strikes on a single
 *  sample, inside the audio interrupt: a missed block and a very loud glitchy
 *  note. So: re-anchor, and pick up from here.  */
void seq_set_rate(int div)
{
	uint8_t was = RATE;
	RATE = (uint8_t)(div < 0 ? 0 : div >= NDIV ? NDIV - 1 : div);
	if (RATE != was) { regrid(); }
}
int  seq_get_rate(void)       { return RATE; }
uint32_t seq_pulse(void)      { return pulse; }
const char *seq_rate_name(void) { return DIVNAMES[RATE]; }

int seq_len(void) { return n_steps; }
int seq_full(void) { return was_full; }

int seq_pos(void)
{
	/*  the step the player is ON, which is where the walk has got
	    to - so a reversed or shortened sequence reads back as it sounds  */
	if (play_on && n_steps > 0) { return (int)step_rot(sstep, in_play()); }
	if (rec_on) { return n_steps; }
	return 0;
}

/*  the CLOCK step the hockets should count from.

    Read inside the strike callback it is the firing step's own. Read from a
    KEY PRESS - where there is no firing step - it is the last step the clock
    fired, which is the right grid reference for a note played between steps:
    the swing of the gap a key falls in is the swing of the step that opened
    it. -1 when the sequence is not running, which is the hocket's "no grid".  */
int  seq_grid_step(void)       { return play_on ? (int)fire_step : -1; }

/*  THE PATTERN, OUT AND BACK IN, so that a recorded sequence can survive
 *  power-off as part of the automatic save. Reading it out a step at a time
 *  is seq_at_n(); without a way to put one BACK, a saved pattern could be
 *  written and never restored.
 *
 *  THE FORM IS THE PATTERN'S OWN: SEQ_NOTES bars a step, SEQ_REST where
 *  there is no note, so what goes out is what comes back with no
 *  interpretation in between. A step of two notes is two bytes; a rest is
 *  SEQ_REST in both.
 *
 *  LOADING STOPS A RECORDING, because a half-built step whose keys are still
 *  down would otherwise close into the pattern that has just replaced it.
 */
int seq_save_pattern(int8_t *dst, int max)
{
	int i, k, n = n_steps;
	if (!dst || max < SEQ_MAX * SEQ_NOTES) { return 0; }
	for (i = 0; i < SEQ_MAX; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			dst[i * SEQ_NOTES + k] = (int8_t)(i < n ? pat[i][k]
			                                        : SEQ_REST);
		}
	}
	return n;
}

/*  AND THE OCTAVE PLANE, the same shape and the same step count. The steps
    past the end go out as 0 rather than as anything meaning "none": there is
    no rest code in this plane, because the BARS say where the rests are and
    one place deciding that is the point of the two planes.  */
int seq_save_octs(int8_t *dst, int max)
{
	int i, k, n = n_steps;
	if (!dst || max < SEQ_MAX * SEQ_NOTES) { return 0; }
	for (i = 0; i < SEQ_MAX; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			dst[i * SEQ_NOTES + k] = (int8_t)(i < n ? poc[i][k] : 0);
		}
	}
	return n;
}

void seq_load_pattern(const int8_t *src, int n)
{
	seq_load_pattern_o(src, 0, n);
}

/*  `octs` MAY BE NULL AND THAT IS THE CONVERSION. A record written before
    version 20 carries bars and no octaves; it comes through here with octs 0,
    every note reads "at the OCTAVE knob", and the pattern sounds exactly as
    it did on the firmware that wrote it. There is no other converter and no
    arithmetic to get wrong.  */
void seq_load_pattern_o(const int8_t *src, const int8_t *octs, int n)
{
	int i, k;
	if (!src || n < 0) { return; }
	if (n > SEQ_MAX) { n = SEQ_MAX; }
	rec_on = rec_armed = 0;
	open_step = -1;
	for (i = 0; i < SEQ_MAX; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			pat[i][k] = (int8_t)(i < n ? src[i * SEQ_NOTES + k]
			                           : SEQ_REST);
			poc[i][k] = (int8_t)(i < n && octs
			                     ? oct_fit(octs[i * SEQ_NOTES + k]) : 0);
		}
	}
	n_steps = n;
	was_full = 0;
	hld_none();
	/*  the clock starts again from the top: a pattern that has just been
	    replaced must not be read at a step index the old one reached  */
	rem = pulse = sstep = 0;
	fire_step = fire_pos = -1;
	drunk_t = 0xFFFFFFFFu;
}

int seq_at(int i)
{
	if (i < 0 || i >= n_steps) { return SEQ_REST; }
	return pat[i][0];
}

int seq_at_n(int i, int k)
{
	if (i < 0 || i >= n_steps) { return SEQ_REST; }
	if (k < 0 || k >= SEQ_NOTES) { return SEQ_REST; }
	return pat[i][k];
}

/*  AND ITS OCTAVE. 0 - "at the OCTAVE knob" - for a step or a note that is
    not there, so a reader that does not check the bar first gets the harmless
    answer rather than a stale one.  */
int seq_oct_at(int i, int k)
{
	if (i < 0 || i >= n_steps) { return 0; }
	if (k < 0 || k >= SEQ_NOTES) { return 0; }
	return poc[i][k];
}

int seq_notes_at(int i)
{
	int k, n = 0;
	if (i < 0 || i >= n_steps) { return 0; }
	for (k = 0; k < SEQ_NOTES; k++) {
		if (pat[i][k] != (int8_t)SEQ_REST) { n++; }
	}
	return n;
}

/*  ---- ADDING TO A PATTERN THAT IS ALREADY PLAYING --------------------
 *
 *  Three calls, and between them they are the whole of it: which step a note
 *  played NOW belongs to, how a note joins that step, and how the loop is
 *  made longer. The pattern and its length are the recorder's own, so they
 *  are here and not in the panel - a second note store would be a second
 *  thing to save, and the first missed update would lose a note the player
 *  heard go in.
 */

/*  WHICH PATTERN STEP A NOTE PLAYED NOW BELONGS TO, by the NEAREST step of
 *  the swung grid - early or late. -1 when nothing is running.
 *
 *  THE TWO CANDIDATES ARE THE STEP JUST HEARD AND THE ONE COMING: fire_due()
 *  leaves fire_step on the clock step it last fired and sstep on the next, so
 *  there is nothing to search. Both are measured on grid_at(), which leaves
 *  HUMAN out for the reason written there.
 *
 *  AN EXACT TIE GOES FORWARD, to the step not yet sounded. It has to go one
 *  way or the other and a rule that says which is testable; "nearest" on its
 *  own is not.
 *
 *  THE GUARD ON base_step IS NOT DECORATION. A RATE change re-anchors the
 *  grid to here and now, which leaves fire_step BEHIND base_step - and
 *  grid_at() of a step behind the anchor subtracts upwards through zero on an
 *  unsigned count. In that one window the step coming is the only candidate,
 *  which is also musically right: the grid the player can hear is the new
 *  one.
 */
/*  AND WHICH OF THE TWO IT WAS. `forward` comes back 1 when the answer is the
    step COMING - the peek - and 0 when it is the step just heard, the latched
    one. The panel needs it to decide whether the note has to be held for the
    rest of this pass: see hld above. It is an out-parameter and not a flag
    latched for later reading, because a latched answer read one call too late
    is exactly the kind of fault this file keeps finding.  */
int seq_snap_step_d(int *forward)
{
	int n = in_play();
	if (forward) { *forward = 0; }
	if (!play_on || n <= 0) { return -1; }
	if (fire_step >= 0 && (uint32_t)fire_step >= base_step) {
		uint32_t a = grid_at((uint32_t)fire_step);
		uint32_t b = grid_at(sstep);
		/*  a has fired, so a <= pulse; b has not, but HUMAN can hold a step
		    past its own grid, so b may be behind pulse too. Both differences
		    are clamped at 0 rather than allowed to wrap.  */
		uint32_t da = pulse > a ? pulse - a : 0u;
		uint32_t db = b > pulse ? b - pulse : 0u;
		/*  BACKWARDS IS THE LATCHED ANSWER and not a recomputed one: the
		    walk cannot be asked about a step it has already left. Forwards
		    it is the peek, which is exact because the step has not been
		    taken yet and every direction's draw is a function of the step
		    number.  */
		if (da < db && fire_pos >= 0 && fire_pos < n) {
			return (int)fire_pos;
		}
	}
	if (forward) { *forward = 1; }
	return (int)step_rot_peek(sstep, n);
}

int seq_snap_step(void) { int f; return seq_snap_step_d(&f); }

/*  A NOTE INTO A STEP THAT IS ALREADY THERE.
 *
 *    an empty step (a rest counts as empty)   the note goes in
 *    one note there                           it becomes a two-note chord
 *    two already                               the OLDER one is replaced
 *
 *  SLOT 0 IS ALWAYS THE OLDER, which is the invariant everything here turns
 *  on. seq_rec_key() fills slot 0 then slot 1 and never rewrites, so a
 *  recorded step has it by construction; replacing the older would break it
 *  if the new note simply overwrote slot 0, so the step SHIFTS - slot 1's
 *  note moves down to slot 0 and the new note takes slot 1. Nothing extra is
 *  stored to remember which is which, and pat_pack() in the panel keeps slot
 *  order, so it survives a save.
 *
 *  Reordering two notes of one step is inaudible: fire_due() strikes both in
 *  the same instant and the clock has already decided when.
 *
 *  A KEY ALREADY IN THE STEP IS IGNORED, exactly as seq_rec_key() ignores
 *  it: playing a note that is already there should not churn the ages or
 *  turn a chord back into one note.
 */
/*  AND `hold`: 1 keeps the new note silent until the sequencer next ARRIVES
    at this step, which is what stops a forward-snapped note sounding twice in
    the pass it went in. The bit travels WITH the note through the chord
    shift below - slot 1's note moves down to slot 0 and must take its hold
    with it, or a note added earlier in the same pass would lose its hold the
    moment a second one joined the step.  */
void seq_add_note_h(int i, int bar, int hold)
{
	seq_add_note_ho(i, bar, hold, 0);
}

/*  AND THE OCTAVE TRAVELS EXACTLY AS THE HOLD DOES. Three things move
    together through the chord shift now - the bar, its hold and its octave -
    and they are read into first/last in one pass so that none of them can be
    carried while another is left behind. That pairing is the whole of the
    care needed here: a note whose octave got left behind would come back in
    the wrong register the moment a second note joined its step.  */
void seq_add_note_ho(int i, int bar, int hold, int oct)
{
	int k, have = 0, first = SEQ_REST, last = SEQ_REST;
	int hfirst = 0, hlast = 0;
	int ofirst = 0, olast = 0;
	int o = oct_fit(oct);
	if (i < 0 || i >= n_steps) { return; }
	if (bar < 0 || bar > 15) { return; }
	for (k = 0; k < SEQ_NOTES; k++) {
		if (pat[i][k] == (int8_t)SEQ_REST) { continue; }
		/*  already in: the same key AT THE SAME OCTAVE - see seq_rec_key_o()
		    for why the octave is half of the test  */
		if (pat[i][k] == (int8_t)bar && poc[i][k] == (int8_t)o) { return; }
		if (have == 0) {
			first = pat[i][k];
			hfirst = hld_at(i, k);
			ofirst = poc[i][k];
		}
		last = pat[i][k];
		hlast = hld_at(i, k);
		olast = poc[i][k];
		have++;
	}
	/*  written out of first/last rather than shuffled in place, so a step
	    that somehow holds its one note in slot 1 comes back in order too  */
	pat[i][0] = (int8_t)(have >= SEQ_NOTES ? last : (have ? first : bar));
	pat[i][1] = (int8_t)(have ? bar : SEQ_REST);
	poc[i][0] = (int8_t)(have >= SEQ_NOTES ? olast : (have ? ofirst : o));
	poc[i][1] = (int8_t)(have ? o : 0);
	hld_put(i, 0, have >= SEQ_NOTES ? hlast : (have ? hfirst : hold));
	hld_put(i, 1, have ? hold : 0);
}

void seq_add_note(int i, int bar) { seq_add_note_h(i, bar, 0); }

/*  AND THIS ONE IS WRITTEN FOR TWO SLOTS, where every other loop in this file
    runs to SEQ_NOTES. "Replace the OLDER" is a two-note rule: with three
    slots a step would have to remember which of three is oldest, which is a
    byte a step and a decision nobody has made. So the number is asserted
    rather than assumed - change SEQ_NOTES and the build stops here instead of
    quietly keeping two of three.  */
typedef char gb_add_two_slots[(SEQ_NOTES == 2) ? 1 : -1];

/*  THE LOOP, LONGER, BY REPEATING ITSELF FROM THE START.
 *
 *  8 to 16 is the loop twice; 8 to 12 is the loop plus its first four steps.
 *  Under Forward with ROTATE 0 and DENSITY 100 that sounds exactly as it did,
 *  only longer, because step t of the longer pattern holds what step
 *  t % loop held.
 *
 *  THE LOOP IS GIVEN AND IS NOT n_steps, and that is the whole of why this
 *  takes two arguments. The knob grows ONE STEP A CLICK, so going 4 to 8 is
 *  four calls - and a call that repeated the CURRENT length would copy step 4
 *  from step 0, then step 5 from step 0 again (5 % 5), then 6 from 0, then 7
 *  from 0: four steps of the first note instead of the loop twice. The caller
 *  passes the length the loop had when adding started, so every call rebuilds
 *  the same repeat from the same base and the clicks agree with each other.
 *
 *  IT DOES NOT SOUND THE SAME UNDER EVERYTHING, and that is accepted rather
 *  than hidden: DENSITY's drop values are one per INDEX, so the copied half
 *  drops different steps; an accent SPAN of ALL counts the whole sequence, so
 *  it doubles with it; and the eight directions that are not Forward walk a
 *  longer pattern in a different shape.
 *
 *  AND IT LEAVES THE CLOCK ALONE - no pulse, no sstep, no anchor, no
 *  fire_step. seq_load_pattern() cannot serve here for exactly that reason:
 *  it zeroes all four, so a pattern grown while playing would jump back to
 *  the top of the bar.
 */
void seq_grow(int n, int loop)
{
	int i, k;
	if (loop <= 0 || loop > SEQ_MAX) { loop = n_steps; }
	if (loop <= 0 || n <= n_steps) { return; }
	if (n > SEQ_MAX) { n = SEQ_MAX; }
	for (i = n_steps; i < n; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			pat[i][k] = pat[i % loop][k];
			/*  and the octave with it: a repeat of the loop is the loop,
			    registers included  */
			poc[i][k] = poc[i % loop][k];
		}
	}
	n_steps = (int16_t)n;
	/*  AND EVERY HOLD GOES. A grown copy is a step the player has not heard,
	    so it must not inherit a hold from the step it was copied from; and a
	    note still held in the base loop is now held in a pattern of a
	    different length, which is not the pass it was added in. Dropping the
	    lot is the one answer that cannot be subtly wrong - the cost is that a
	    note added a moment before the knob turned sounds on this pass after
	    all, which is a turn of the knob the player made.  */
	hld_none();
}

/*  ---- ONE LEVEL OF UNDO, kept where the pattern is -------------------
 *
 *  A copy of the notes and the length, taken when adding starts and put back
 *  on demand. ONE level and no stack: the gesture is "that went wrong, give
 *  me back what I had", and a second level is a second thing to explain on an
 *  instrument with no screen to explain it on.
 *
 *  THE COPY OUTLIVES THE ADDING. It is replaced when adding next starts and
 *  at no other time, so HOLD REC still works after adding has been switched
 *  off - which is when a player notices what they did.
 *
 *  Putting it back leaves the clock alone for the same reason seq_grow()
 *  does. sstep is absolute and every walk takes it modulo the length, so a
 *  pattern that gets shorter again cannot be read off its end.
 */
void seq_mark(void)
{
	int i, k;
	for (i = 0; i < SEQ_MAX; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			und[i][k] = pat[i][k];
			und_poc[i][k] = poc[i][k];
		}
	}
	und_len = n_steps;
	und_have = 1u;
}

int seq_undo(void)
{
	int i, k;
	if (!und_have) { return 0; }
	for (i = 0; i < SEQ_MAX; i++) {
		for (k = 0; k < SEQ_NOTES; k++) {
			pat[i][k] = und[i][k];
			poc[i][k] = und_poc[i][k];
		}
	}
	n_steps = und_len;
	open_step = -1;
	/*  and the holds, which belong to notes that have just been taken away  */
	hld_none();
	return 1;
}

int seq_have_undo(void) { return und_have ? 1 : 0; }

/*  Every step the clock has reached, in order. `while` and not `if`: a fast
    rate at a slow block could put two steps in one pulse, and a step that has
    fallen due must not be held over to the next one.  */
static void fire_due(void (*strike)(int bar))
{
	while (pulse >= target(sstep)) {
		int np = in_play();
		uint32_t s = step_rot(sstep, np);
		int k, skip[SEQ_NOTES];
		/*  IS THIS STEP ACCENTED - every 2nd, 3rd or 4th, off at 0.
		    It counts the STEPS THAT FIRE and not the pattern position, so
		    the accent is a steady pulse whatever the direction does: under
		    Random or Drunk a pattern-position accent would jump around and
		    stop being a pulse at all. Latched here so the app's strike
		    callback reads the step that is firing, the same way TRANSPOSE
		    is read at the moment a step fires.  */
		/*  a GAIN and not a flag - the shapes are continuous, and "every
		    second step" is only one of them.  */
		fire_acc = acc_weight_q12(sstep, np);
		/*  and the CLOCK step, before the increment  */
		fire_step = (int32_t)sstep;
		/*  AND THE PATTERN STEP IT LANDED ON, which snapping needs and
		    cannot work out for itself. Under Drunk the walk remembers only
		    where it IS: ask step_at() about a step already past and it falls
		    through to t % n, which is not where that step was - so a note
		    snapped BACKWARDS went into the wrong step, silently, on one of
		    the nine directions. The answer is kept at the moment it is
		    known instead of being recomputed later.

		    SET BEFORE THE DENSITY TEST, so a step DENSITY dropped is still
		    the step the clock last reached: a note snapped to it goes in and
		    waits for DENSITY to come back up.  */
		fire_pos = (int32_t)s;
		sstep++;
		/*  THE HOLDS ARE CONSUMED ON ARRIVAL, AND BEFORE THE DENSITY TEST.
		    This is the step's turn whether or not DENSITY lets it sound, so
		    a note added to a step that DENSITY happens to be dropping this
		    lap plays from the NEXT arrival and not the one after it. Set
		    before the test for the same reason fire_pos is.  */
		{
			int kk;
			for (kk = 0; kk < SEQ_NOTES; kk++) {
				skip[kk] = hld_at((int)s, kk);
				if (skip[kk]) { hld_put((int)s, kk, 0); }
			}
		}
		if (!step_on(s)) { continue; }
		/*  EVERY NOTE OF THE STEP, in the order they were played in. They are
		    one event at one instant: the clock has already decided when, so
		    there is nothing here to spread them out and nothing should.  */
		for (k = 0; k < SEQ_NOTES; k++) {
			int bar = pat[s][k];
			/*  THE NOTE'S OWN OCTAVE, LATCHED BEFORE THE STRIKE and read
			    back by seq_fire_oct() from inside the callback - the same
			    arrangement the accent has, and for the same reason: the
			    callback takes a bar and nothing else, so nine directions'
			    worth of callers and every check that parses a STEP line stay
			    as they are. It is set per NOTE, inside this loop, because a
			    chord can hold two octaves.  */
			fire_oct = pat[s][k] == (int8_t)SEQ_REST ? 0 : poc[s][k];
			/*  a note held for this one arrival is silent AND UNANSWERED:
			    the strike callback is what feeds the hockets, so skipping it
			    skips the answer too. The step did not sound, so nothing
			    answers it.  */
			if (skip[k]) { continue; }
			if (bar != SEQ_REST && strike) { strike(bar); }
		}
	}
}

void seq_advance(uint32_t n, void (*strike)(int bar))
{
	uint32_t den, num;
	if (!play_on || n_steps <= 0) { return; }
	den = den_now();
	num = SR * 60u;
	/*  BEFORE the frames, not after them: step 0 falls on pulse 0, so PLAY
	    strikes the first step at once rather than one pulse into the bar.  */
	fire_due(strike);
	rem += n * den;
	while (rem >= num) {
		rem -= num;
		pulse++;
		fire_due(strike);
	}
}

/* ---- the host side, left out of the firmware -------------------------- */
#ifndef GB_SEQ_EMBED

static uint32_t t_frame;              /* where the run has got to */
/*  THE PULSE IS THE THIRD FIELD, and it is what the no-burst check reads: two
    steps that share a pulse are two strikes on one sample. The first two
    fields are unchanged, so the older checks parse it as they did.  */
static void say(int bar)
{
	/*  the CLOCK step and the PATTERN position, both, so
	    tools/seq_check.py can hold them apart. The hockets take their swung
	    delay from the clock step, and the two agree only under Forward with
	    ROTATE 0 and an even length.  */
	/*  and a SIXTH field, the accent gain this step fired with, in
	    4096ths. A new field goes on the END so that a check which reads
	    fields 1 to 5 parses the line unchanged.  */
	printf("STEP %u %d %u %d %d %d\n", (unsigned)t_frame, bar,
	       (unsigned)seq_pulse(), seq_grid_step(), seq_pos(),
	       seq_fire_accent());
}

static void usage(void)
{
	int i;
	printf(
"gb_seq - the sequencer on its own, for tools/seq_check.py\n"
"\n"
"  --sr N          the sample rate the frames are counted in (44100)\n"
"  --tempo N       40 to 240 (120)\n"
"  --swing N       0 to 75 (0)\n"
"  --rate i        an index into the division list (7, which is 1/16)\n"
"  --rec LIST      record it: bars 0..15 and `r` for a rest, comma separated\n"
"                  a bar may carry the OCTAVE it was played at: 5@-1\n"
"  --block N       frames a call to seq_advance (128, the device's block)\n"
"  --run N         play for N frames, printing STEP <frame> <bar> <pulse>\n"
"  --at F,WHAT,V   mid-run, at frame F, one of:\n"
"                    rate V, swing V, tempo V, density V\n"
"                    key V      play bar V into the running pattern:\n"
"                               snap to the nearest step, then add\n"
"                               V may carry an octave too: key 5@1\n"
"                    grow V     the loop repeated out to V steps\n"
"                    mark       take the undo copy\n"
"                    undo       put it back\n"
"                  up to sixteen, in any order\n"
"  --dump          print the pattern BEFORE the run\n"
"  --dumpend       and after it, which is where adding shows up\n"
"                  a dump prints PAT lines, then POCT per step if any note\n"
"                  is away from the OCTAVE knob\n"
"\n"
"the division list:\n");
	for (i = 0; i < NDIV; i++) { printf("  %d %s\n", i, DIVNAMES[i]); }
}

/*  a mid-run change: at frame `f`, set `what` to `v`  */
/*  SIXTEEN AND NOT EIGHT. A snap check plays a note into each half of
    several gaps, which is one --at each, and eight ran out inside the first
    test that mattered.  */
#define AT_MAX 16
typedef struct { long f; int what; int v; int o; } At;
static At at[AT_MAX];
static int n_at;
static int grow_loop;                  /* the length the first grow started from */
/*  WHAT a change is, by name, in one table the parser and the applier share:
    two lists of the same names, one of them a chain of ternaries inside a
    printf, is how a seventh entry gets printed as the sixth.  */
enum { AT_RATE = 0, AT_SWING, AT_TEMPO, AT_DENSITY, AT_KEY, AT_GROW,
       AT_MARK, AT_UNDO, AT_NWHAT };
static const char *const AT_NAME[AT_NWHAT] = {
	"rate", "swing", "tempo", "density", "key", "grow", "mark", "undo"
};

static int at_parse(const char *s)
{
	char w[16];
	long f;
	int k = 0, v;
	if (n_at >= AT_MAX) { return 0; }
	f = atol(s);
	while (*s && *s != ',') { s++; }
	if (*s != ',') { return 0; }
	s++;
	while (*s && *s != ',' && k < 15) { w[k++] = *s++; }
	w[k] = 0;
	/*  mark and undo take no value, so the third field is optional for them
	    and a missing one is 0  */
	v = (*s == ',') ? atoi(s + 1) : 0;
	at[n_at].f = f;
	at[n_at].v = v;
	/*  AND AN OPTIONAL OCTAVE after an @, so a key played into a running
	    pattern can be played at the octave the OCT buttons were on. Absent
	    means 0, which is "at the OCTAVE knob" - so every --at ever written
	    means what it meant.  */
	at[n_at].o = 0;
	if (*s == ',') {
		const char *q = s + 1;
		while (*q && *q != '@') { q++; }
		if (*q == '@') { at[n_at].o = atoi(q + 1); }
	}
	for (k = 0; k < AT_NWHAT; k++) {
		if (!strcmp(w, AT_NAME[k])) { break; }
	}
	if (k >= AT_NWHAT) { return 0; }
	if (k < AT_KEY && *s != ',') { return 0; }   /* those three need a value */
	at[n_at].what = k;
	n_at++;
	return 1;
}

static void at_apply(long done)                   /* everything due exactly here */
{
	int i;
	for (i = 0; i < n_at; i++) {
		if (at[i].f != done) { continue; }
		printf("SET %ld %s %d\n", done, AT_NAME[at[i].what], at[i].v);
		switch (at[i].what) {
		case AT_RATE:  seq_set_rate(at[i].v);  break;
		case AT_SWING: seq_set_swing(at[i].v); break;
		case AT_TEMPO: seq_set_tempo(at[i].v); break;
		/*  DENSITY mid-run, so that "a note on a dropped step goes in and is
		    SILENT UNTIL DENSITY RETURNS" can be measured in one run rather
		    than argued over two.  */
		case AT_DENSITY: seq_set_density(at[i].v); break;
		/*  A KEY PLAYED WHILE THE PATTERN RUNS, which is the whole of
		    adding: ask which step is nearest, then put the note in it. The
		    panel does exactly these two calls in this order. The step it
		    chose is printed so a check can assert the SNAP as well as the
		    note that came of it.  */
		case AT_KEY: {
			/*  AND THE DIRECTION OF THE SNAP IS PRINTED, as a seventh word,
			    because it is what decides whether the note is HELD for the
			    rest of this pass. The panel does exactly these two calls in
			    this order with exactly this argument, so a check that reads
			    `fwd` is reading the panel's own decision.  */
			int fwd = 0;
			int st = seq_snap_step_d(&fwd);
			/*  AND AN EIGHTH WORD, the octave it was played at. It goes on
			    the END, as the seventh did, so a reader of the first six or
			    seven parses the line unchanged - and seq_check.py's own
			    unpack is fixed-width, so it counts the fields it takes.  */
			printf("ADD %ld bar %d step %d pulse %u fwd %d oct %d\n", done,
			       at[i].v, st, (unsigned)seq_pulse(), fwd, at[i].o);
			if (st >= 0) { seq_add_note_ho(st, at[i].v, fwd, at[i].o); }
			break;
		}
		case AT_GROW:
			/*  THE LOOP IS THE LENGTH BEFORE THE FIRST GROW OF THE RUN,
			    which is what the panel passes: the length adding started
			    from. Taking it afresh each time would make four one-step
			    clicks copy step 0 four times over - see seq_grow().  */
			if (grow_loop <= 0) { grow_loop = seq_len(); }
			seq_grow(at[i].v, grow_loop);
			printf("GROW %ld len %d loop %d\n", done, seq_len(), grow_loop);
			break;
		case AT_MARK: seq_mark(); break;
		case AT_UNDO:
			printf("UNDO %ld was %d\n", done, seq_undo());
			break;
		default: break;
		}
	}
}

static long at_next(long done)                    /* the next change after `done` */
{
	long best = -1;
	int i;
	for (i = 0; i < n_at; i++) {
		if (at[i].f <= done) { continue; }
		if (best < 0 || at[i].f < best) { best = at[i].f; }
	}
	return best;
}

/*  THE PATTERN, PRINTED. It was inline in main() and is a function now
    because a check on ADDING has to read the pattern AFTER the run, where
    --dump has always printed it before: a note that went in at frame 9,000
    is invisible to a dump taken at frame 0.  */
static void dump(void)
{
	int i, k;
	printf("LEN %d FULL %d RATE %s\n", seq_len(), seq_full(),
	       seq_rate_name());
	for (i = 0; i < seq_len(); i++) {
		printf("PAT %d %d", i, seq_at(i));
		for (k = 1; k < SEQ_NOTES; k++) {
			if (seq_at_n(i, k) != SEQ_REST) { printf(" %d", seq_at_n(i, k)); }
		}
		printf("\n");
	}
	/*  AND THE OCTAVES, ON LINES OF THEIR OWN AND ONLY WHERE THERE IS ONE.
	    A line of its own rather than two more words on PAT, because PAT
	    already has a variable number of words - one for a single note, two
	    for a chord - so anything appended to it could not be told from a
	    second note. Printed only for a step that has a note away from the
	    OCTAVE knob, so every older expected output is byte for byte what it
	    was.  */
	for (i = 0; i < seq_len(); i++) {
		int any = 0;
		for (k = 0; k < SEQ_NOTES; k++) {
			if (seq_at_n(i, k) != SEQ_REST && seq_oct_at(i, k) != 0) {
				any = 1;
			}
		}
		if (!any) { continue; }
		printf("POCT %d", i);
		for (k = 0; k < SEQ_NOTES; k++) {
			if (seq_at_n(i, k) != SEQ_REST) { printf(" %d", seq_oct_at(i, k)); }
		}
		printf("\n");
	}
}

int main(int argc, char **argv)
{
	long run = 0, block = 128;
	int i, do_dump = 0, do_dumpend = 0;
	const char *rec = 0;
	seq_init();
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
#define NEXT (i + 1 < argc ? argv[++i] : "")
		if (!strcmp(a, "--sr")) { seq_set_sr((uint32_t)atol(NEXT)); }
		else if (!strcmp(a, "--tempo")) { seq_set_tempo(atoi(NEXT)); }
		else if (!strcmp(a, "--swing")) { seq_set_swing(atoi(NEXT)); }
		else if (!strcmp(a, "--rate")) { seq_set_rate(atoi(NEXT)); }
		/*  THE EXTERNAL RATE, so that whether swing lands where it does
		    on Internal can be answered to the PULSE and not by eye on a
		    screen. --den is what the clock follower
		    hands seq_set_den(); --den 115200 is 120 * SEQ_PPQ, which is
		    exactly 120 bpm, and --den 115201 is what the follower
		    actually computes from a 20,833 us clock. tools/seq_check.py
		    runs the same pattern three ways and compares the pulse every
		    step fired on.  */
		else if (!strcmp(a, "--den")) { seq_set_den((uint32_t)atol(NEXT)); }
		else if (!strcmp(a, "--rec")) { rec = NEXT; }
		/*  the three the second Sequence page holds  */
		else if (!strcmp(a, "--steps")) { seq_set_steps(atoi(NEXT)); }
		else if (!strcmp(a, "--density")) { seq_set_density(atoi(NEXT)); }
		else if (!strcmp(a, "--dir")) { seq_set_dir(atoi(NEXT)); }
		/*  ROTATE, ACCENT and the clock step  */
		else if (!strcmp(a, "--rot")) { seq_set_rot(atoi(NEXT)); }
		else if (!strcmp(a, "--accent")) { seq_set_accent(atoi(NEXT)); }
		/*  the accent shape and amount, and HUMAN  */
		else if (!strcmp(a, "--accamt")) { seq_set_accent_amt(atoi(NEXT)); }
		/*  SPAN, so tools/seq_check.py can measure what a
		    span does to each of the eight shapes. COLOUR is not here: it
		    does not touch the WEIGHT this program prints, only what
		    seq_accent_parts() makes of it, which is tools/accent_check.py's
		    own twenty-line program.  */
		else if (!strcmp(a, "--accspan")) {
			seq_set_accent_span(atoi(NEXT));
		}
		else if (!strcmp(a, "--accseed")) {
			seq_recast_accent((uint32_t)strtoul(NEXT, 0, 10));
		}
		else if (!strcmp(a, "--shuman")) { seq_set_human(atoi(NEXT)); }
		else if (!strcmp(a, "--shufseed")) {
			seq_recast_shuffle((uint32_t)strtoul(NEXT, NULL, 10));
		}
		else if (!strcmp(a, "--denseed")) {
			seq_recast_density((uint32_t)strtoul(NEXT, NULL, 10));
		}
		else if (!strcmp(a, "--block")) { block = atol(NEXT); }
		else if (!strcmp(a, "--run")) { run = atol(NEXT); }
		else if (!strcmp(a, "--at")) {
			if (!at_parse(NEXT)) { usage(); return 2; }
		}
		else if (!strcmp(a, "--dump")) { do_dump = 1; }
		else if (!strcmp(a, "--dumpend")) { do_dumpend = 1; }
		else { usage(); return a[0] == '-' ? 2 : 0; }
#undef NEXT
	}
	if (rec) {
		const char *p = rec;
		seq_rec(1);
		/*  "0 5 r 2+7+9" - a + joins notes into one step, which is the
		    pattern string's way of saying "played before the last key came
		    up". Anything else closes the step, so plain strings behave
		    exactly as they did.  */
		while (*p) {
			if (*p == 'r' || *p == 'R') { seq_rec_rest(); }
			else if (*p >= '0' && *p <= '9') {
				int b = 0, o = 0;
				while (*p >= '0' && *p <= '9') { b = b * 10 + (*p++ - '0'); }
				/*  "5@-1": the octave the key was played at. Without one it
				    is 0, so every pattern string ever written is unchanged.  */
				if (*p == '@') {
					int sg = 1;
					p++;
					if (*p == '-') { sg = -1; p++; }
					else if (*p == '+') { p++; }
					while (*p >= '0' && *p <= '9') { o = o * 10 + (*p++ - '0'); }
					o *= sg;
				}
				seq_rec_key_o(b, o);
				if (*p == '+') { p++; continue; }   /* the chord goes on */
				seq_rec_lift();
				continue;
			}
			p++;
		}
		seq_rec(0);
	}
	if (do_dump) { dump(); }
	if (run > 0) {
		long done = 0;
		seq_play(1);
		while (done < run) {
			/*  a block is cut short at a change, so the change lands on the
			    frame asked for and not at the start of the block holding it  */
			long nx = at_next(done);
			long nf = run - done < block ? run - done : block;
			if (nx > done && nx - done < nf) { nf = nx - done; }
			at_apply(done);
			t_frame = (uint32_t)done;
			seq_advance((uint32_t)nf, say);
			done += nf;
		}
	}
	if (do_dumpend) { dump(); }
	return 0;
}
#endif
