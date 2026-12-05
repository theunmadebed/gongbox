/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  THE POOL - Gongbox's device engine.
 *
 *  Read ref/gb_pool.h first: it says what this is and what it deliberately
 *  has not got. This file is the whole of it - the roll, the nine wavetables,
 *  the pool and its budget - and it is not a fork of ref/gb_ref.c. That file
 *  stays as it is: it is the Max patch's twin, the 32-case gate measures it,
 *  and the full instrument lives on there.
 *
 *  THE ROLL IS THE TEST PATCH'S, LINE FOR LINE. Every law below is
 *  gb_roll.js's TWEAK path - the four-knob bench - and tools/pool_parity.py
 *  holds the two to 1e-12 over every knob setting and all sixteen bars. Where
 *  a line here looks odd, it is because the js does it that way:
 *
 *    - pow(p, SPACING + BEND * ln p) and not exp(log(p) * x), because at
 *      SPACING 1 and BEND 0 pow(n, 1) is n to the bit and the other form is
 *      one bit out on nine of the fifteen;
 *    - the window's own ends go through the same law, so SPACING still moves
 *      the sound at full STRANGE;
 *    - the level law is three terms, OVERTONES - (slot-1) * RAMP plus TILT
 *      per OCTAVE of the overtone's own pitch, which is why it needs the
 *      ratio and cannot be worked out from the slot number;
 *    - the ring is DECAY / ratio^DAMP, floored at 5 ms;
 *    - the alloy's two nudges are 4 dB either way on the level and 30 %
 *      either way on the ring, and the fundamental gets neither.
 *
 *  THE PHASE IS AN INTEGER, which measures both cheaper and MORE accurate
 *  than a float phase: the wrap is the register overflowing, and the only
 *  error is quantising the increment once, at 2.3e-10 of a turn, where a
 *  float phase random-walks over the life of a ring. There is no float-phase
 *  build here - ref/gb_ref.c keeps one for bit-identity with the frozen
 *  reference, and this engine has nothing to be bit-identical to.
 */
/*  GB_POOL_EMBED: this file built INTO a firmware rather than as the host
    renderer - the same arrangement, and for the same reason, as gb_ref.c's
    GB_EMBED. The host half at the bottom (the WAV writer, the dumps, the
    benches and main()) is left out, and with it the five headers it needs:
    the firmware links no C library but fm1-base's own (bsp/chip/libc.c, which
    is memset, memcpy and memcmp and nothing else) and the toolchain's own
    headers are off its include path. What the ENGINE uses is maths alone, and
    every maths call goes through gb_real.h, which maps it to fm1-base's
    fastmath.h under GB_FASTMATH.  */
#ifndef GB_POOL_EMBED
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#endif
#include <stdint.h>
#include "gb_pool.h"
/*  GB_POOL marks this engine's zero-initialised state so the firmware can put
    it in the chip's .pool region (plat.h's PLAT_POOL) instead of its 96 KB of
    .bss. At the device's 1024-point tables the nine wavetables are 36,900 B of
    it and the pool itself 3,072 B at 96 slots. Only UNinitialised statics are
    marked: .pool is a zero-filled region, so anything with an initialiser
    stays where it is. Away from the firmware GB_POOL is nothing and this is
    the program it always was.  */
#ifndef GB_POOL
#define GB_POOL
#endif
/*  AND IT IS DEFINED UP HERE, ABOVE THE REVERB, not further down the file
    where it used to live. gb_rev.c marks its 152 KB of buffers with GB_POOL
    too - that is what keeps them out of .bss - and gb_rev.c is included
    BELOW, so a definition after the include is a definition that arrives too
    late. It cost eleven checks: on 27 November the device linked and ran
    while `cc -O2 ref/gb_pool.c` said "unknown type name 'GB_POOL'" five
    times over, because the device gets GB_POOL from pool_dev.c BEFORE this
    file is read and only the Mac falls back to the #ifndef. Anything that
    needs GB_POOL must now come after this point, and everything does.  */

/*  the reverb, on the final mix. See ref/gb_rev.c for what it is and why;
    the one thing to know here is WHERE it sits - summed into the mix BEFORE
    P_HEAD and before the limiter, which is the same place gb_ref.c calls
    space_run().  */
#include "gb_rev.h"
/*  AND ITS BODY, in this translation unit rather than beside it. The device
    builds ONE unit - firmware/pool/pool_dev.c includes gen/ref/gb_pool.c - so
    a second .c would never be compiled at all, and putting it here also lets
    the compiler inline the tank's inner loop, which is where the 223 issue
    slots an output sample were costed. Never compile gb_rev.c on its own.  */
#include "gb_rev.c"

#ifdef GB_POOL_EMBED
/*  The one qsort in this file - roll_bar's sort of the alloy's random draws -
    with no C library to call it in. It sorts plain gbreal values, so any
    correct sort leaves exactly the same bytes behind; the call site is not
    edited, only redirected, and the host build never sees this.  */
static void pool_sort_real(gbreal *a, int n)
{
	int i, j;
	for (i = 1; i < n; i++) {
		gbreal v = a[i];
		for (j = i - 1; j >= 0 && a[j] > v; j--) { a[j + 1] = a[j]; }
		a[j + 1] = v;
	}
}
#define qsort(base, nmemb, size, cmp) \
	pool_sort_real((gbreal *)(base), (int)(nmemb))
#endif

/* ---- the numbers the instrument is fixed at ---------------------------
 *
 *  Everything without a knob, at the Gong's own value. A preset may only set
 *  what a knob can reach, so these are the nine numbers no preset may touch.
 */
/*  TILT: dB per OCTAVE of the overtone's own pitch, and it is PER VOICE. One
    shared tilt is the one thing that keeps the Celesta and the Tine off the
    reference's levels - their ratios and rings are already exact - and it is
    worth -1.46 to -4.99 dB on the Celesta and -2.65 to -7.30 on the Tine,
    which on a Tine is most of its bark.

    The Gong keeps -1, which is the Gong chosen by ear: V_TILT[0] is P_TILT,
    so the Gong's arithmetic is the same instruction for the same value. The
    other two are 0, where a tilt of exactly 0 adds exactly 0 and the level
    law is the reference's own, to the bit.  */
#define P_TILT    GBK(-1.0)      /* the Gong's, and what it always was      */
#define P_ROUGHL  GBK(4.0)       /* how hard the alloy roughens the levels  */
#define P_ROUGHR  GBK(0.30)      /* and the rings                           */
#define P_WIN_LO  GBK(1.5)       /* the window STRANGE draws from, before   */
#define P_WIN_HI  GBK(13.0)      /* the spacing law stretches it            */
#define P_FLOOR   GBK(0.005)     /* the shortest ring a slot may be given   */

#define P_ATKMS   GBK(1.0)       /* the fade-in that stops the click        */
/*  THERE IS NO STRIKE GAIN. The old engine's BGAIN of 0.5 is the gain of
    the BURST PLUCK's noise transient and nothing else - reading it as the
    strike's own gain put this engine exactly 6 dB under ref/gb_ref.c on one
    partial, which tools/pool_ab.py measured before anyone listened.  */
#define P_DEADF   GBK(1e-5)      /* when a slot is handed back              */
/*  THE BACKSTOP'S TWO NUMBERS (pool_shed). A block that really did take
    over 90 % of its own time is a fault the model did not see, and what it
    sounds like is the sound breaking up. What is shed is the FAINT TAILS -
    every slot more than 36 dB under the loudest thing sounding - faded out
    over 4 ms rather than cut, so the backstop sounds like an instrument
    rather than like a fault. Why those two numbers: 36 dB under the peak of a
    gong is inaudible in a room, and 4 ms is the fade the formula-driven
    engine's own steal uses.  */
#define P_SHEDF   GBK(0.015625)  /* 1/64 of the loudest: the faint tails   */
#define P_SHEDMS  GBK(4.0)       /* and how long they are given to go      */
/* ---- THE OUTPUT LIMITER, which is the second net under the budget -----
 *
 *  THERE IS ALREADY A CEILING, and that is the point worth getting straight:
 *  the render ends in tanh(), so the output has never been able to go over
 *  full scale. What a loud note does is SATURATE it, and a saturated gong is
 *  loud and buzzy. A second hard ceiling after tanh does nothing at all.
 *
 *  So this is not a ceiling, it is a GAIN THAT GIVES WAY. When the mix would
 *  drive tanh past P_LIMT it pulls the whole mix down instead, fast, and lets
 *  go slowly. A loud moment then comes out loud and CLEAN rather than loud and
 *  broken, and nothing above the engine has to know.
 *
 *  IT CANNOT TOUCH THE SOUND AS IT STANDS. P_LIMT is 0.85 and the instrument
 *  plays at about 0.18 - sixteen gongs at once reach 0.35 - so the gain sits
 *  at exactly 1.0 and a multiply by exactly 1.0 is bit-identical.
 *  tools/pool_live.py proves that over the scores rather than asserting it.
 *  The limiter exists for the case nobody has accounted for.
 */
/*  THE HEADROOM, and it is a BUG FIX, not a new idea. gb_ref.c has always
    had `MASTER = 0.125` applied INSIDE its tanh and the hardware volume
    applied after it, so the full app's limiter knee sits 18 dB above where
    the instrument plays. This engine had neither: it multiplied the hardware
    volume in BEFORE tanh and had no headroom at all, so at a full MASTER pot
    a single ordinary strike - raw peak 1.40, measured - went in at 1.40 and
    came out at tanh(1.40) = 0.89, hard into the knee. The first-session image
    would have distorted at full volume on one note, and the host never showed
    it because the host's own default master was 0.125 and hid it.

    So: this fixed headroom before tanh, which is gb_ref's MASTER to the
    digit, and the player's volume AFTER tanh, which is gb_ref's arrangement
    too. The host's default master moves to 1.0 in the same change, so every
    render this project has made is bit-identical across the fix.  */
/*  the reverb's 12-bit stage, and it EXISTS ONLY IN THE HOST BUILD. On the
    device GB_POOL_EMBED is defined and this is a literal 0, so the compiler
    removes the whole branch in POOL_OUT and the firmware has no such code and
    no such switch. It is for renders only, and the preprocessor is what keeps
    it out of the unit rather than nobody turning it on.  */
#ifdef GB_POOL_EMBED
#define REV12 0
#else
static int rev12;
#define REV12 rev12
#endif

#define P_HEAD    GBK(0.125)     /* gb_ref.c's MASTER, which this lacked    */
#define P_LIMT    GBK(0.85)      /* where it starts to hold                 */
#define P_LIMATK  GBK(1.0)       /* ms to pull down                         */
#define P_LIMREL  GBK(250.0)     /* and to let go again                     */

#define P_LN1000  GBK(6.907755278982137)

/* ---- THE THREE VOICES -------------------------------------------------
 *
 *  Picking a voice sets what no knob reaches: the overtone loudness (first
 *  overtone and step), the overtone ping, and Tine's pickup. The knobs bend
 *  the sound freely afterwards.
 *
 *  These are the SAME FOUR COLUMNS gb_ref.c's voice bank holds, lifted entry
 *  for entry, which is why the sound is the reference's and not a new guess:
 *  V_OVT is -VLEV1, V_RAMP is VLEVD, V_PING is VPING, and the pickup's three
 *  are VMPIN, VMPDR and VMPAS. They are not preset values - a preset may only
 *  set the four knobs - they are what a voice IS.
 *
 *  AND IT IS WHY DAMP IS 1. Without the overtone ping, a voice's DAMP
 *  exponent has to be FITTED: the real ring law is dec1/ratio * VPING, a
 *  slope of -1 with VPING as an offset, and dec1/ratio^DAMP is a slope with
 *  no offset, so one cannot be the other - an exponent pivoted through the
 *  first overtone leaves the ones above it up to 74 % short. With the ping,
 *  the law here is dec1/ratio^DAMP * V_PING, which at DAMP 1 IS the
 *  reference's law. That is how all three voices can sit at DAMP 1 and still
 *  be three different voices.
 *
 *  WHAT A VOICE STILL DOES NOT SET, and it is the big one: the MODE SERIES.
 *  The reference gives each voice a fixed table of mode ratios - the
 *  Celesta's 2.7565, 5.4039, 8.9330 free-free bar, the Tine's 6.2669,
 *  17.5475, 34.3861 cantilever - and this engine has no mode tables at all: a
 *  ratio is p^SPACING blended with the alloy's window by STRANGE. So SPACING
 *  is what stands in for the series, and the two voices' home SPACING is the
 *  exponent that fits their table. tools/pool_voice.py measures how close
 *  that lands.
 *
 *  In the sound list's order: Gong, Celesta, Tine.
 */
/*  GB_NV is the generated table's count now - see gb_pool.h  */
/*  the names are the generated table's, so a voice cannot be renamed in one
    place and not the other  */
const char *const POOL_VOICENAMES[GB_NV] = GB_VOICE_NAMES_INIT;
/*  the first overtone, dB, signed and up is louder (gb_ref's -VLEV1)  */
/*  V_OVT, V_RAMP, V_PING, V_TILT and the three mode tables are NOT HERE: they
    live in ref/gb_voices.h, which tools/gen_voices.py writes. The generator
    derives Gong, Celesta and Tine from exactly the numbers above at each
    voice's home SPACING, so those three voices do not move - at STRANGE 0
    their ratios, levels and rings are bit-identical to what the formula gave.
    The other eight voices are the table's own.

    AND THERE IS NO SPACING KNOB: each voice's stretch is baked into its
    ratios. The mode tables ran to sixteen entries where the roll only ever
    used eight.  */
/*  THE PICKUP IS STILL THE TINE'S ALONE, and it is index 2 of the eleven.
    Every other voice takes render_plain() and never touches it.  */
static const int    V_PICK[GB_NV]  = { 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 };
static const gbreal V_PIN[GB_NV]   = {
	GBK(0.45), GBK(0.45), GBK(0.45), GBK(0.45), GBK(0.45), GBK(0.45),
	GBK(0.45), GBK(0.45), GBK(0.45), GBK(0.45), GBK(0.45) };
static const gbreal V_PDRV[GB_NV]  = {
	GBK(0.0), GBK(0.0), GBK(2.5), GBK(0.0), GBK(0.0), GBK(0.0),
	GBK(0.0), GBK(0.0), GBK(0.0), GBK(0.0), GBK(0.0) };
static const gbreal V_PASY[GB_NV]  = {
	GBK(0.0), GBK(0.0), GBK(0.2), GBK(0.0), GBK(0.0), GBK(0.0),
	GBK(0.0), GBK(0.0), GBK(0.0), GBK(0.0), GBK(0.0) };

/*  THE TINE'S PICKUP, with gb_ref.c's own numbers unchanged. A
    magnetic pickup in front of a vibrating steel tongue is not a linear
    microphone: it saturates, and it saturates LOPSIDEDLY, because the tine
    swings nearer to it on one side of its travel than the other. A cubic
    soft clip for the saturation, a squared term for the lopsidedness, both
    driven by how hard this strike was - which is the bark. The squared term
    makes a DC offset, and an offset would only thump, so a 20 Hz one-pole
    takes it straight back off.  */
#define TP_CLIP   GBK(1.5)       /* where the cubic saturates               */
#define TP_CUBE   GBK(6.75)      /* TP_CLIP^3/(TP_CLIP-1): CLIP maps to 1   */
#define TP_DCHZ   GBK(20.0)      /* and the DC blocker that follows it      */

/*  HUMAN's three nudges, the same numbers the old engine uses.  */
#define P_HLEVDB  GBK(6.0)
#define P_HCENTS  GBK(15.0)
#define P_HDEC    GBK(0.35)

/* ---- the roll's own randomness ---------------------------------------- */

static uint32_t hash32(uint32_t a, uint32_t b, uint32_t c)
{
	uint32_t h = 2166136261u;
	h = (h ^ a) * 16777619u;
	h = (h ^ b) * 16777619u;
	h = (h ^ c) * 16777619u;
	h ^= h >> 16;
	h *= 2246822507u;
	h ^= h >> 13;
	h *= 3266489909u;
	h ^= h >> 16;
	return h;
}

static gbreal uni(uint32_t alloy, int key, int partial, int j)
{
	return (gbreal)hash32(alloy, (uint32_t)(key * 256 + partial),
	                      (uint32_t)j) / GBK(4294967296.0);
}

/*  THERE IS NO cmpr() HERE. A STRANGE that draws its ratios from a random
    window has to sort them; this one pushes each overtone off its own place
    by a fraction of the gap to its neighbour and sorts nothing. See
    roll_bar().  */

/* ---- SPACING, AND THE THREE MODE SERIES ------------------------------
 *
 *  EACH VOICE MUST STAY DIFFERENT and no voice may be able to turn into
 *  another, so SPACING does not run on one absolute scale through all the
 *  voices: it stretches the chosen voice's OWN overtone pattern.
 *
 *  So each voice keeps the reference's mode ratios, to the digit, and the knob
 *  is an EXPONENT on them:
 *
 *      ratio = MODE[voice][slot] ^ SPACING
 *
 *  The fundamental is 1 and 1^x is 1, so the main note never moves whatever
 *  the knob does. At SPACING 1.00 the voice IS the reference's voice and not a
 *  fit to it. That is what the table buys: approximating the Celesta's series
 *  with a power law lands 23 cents out at the first overtone and 110 at the
 *  factory STRANGE, and a table has no approximation left to be out by.
 *
 *  AND THERE IS NO BEND CURVE. One exists only to fit each voice's series
 *  from one absolute SPACING scale - a monotone spline through the voices'
 *  fitted exponents - and a real table needs no fit. Such a curve is exactly
 *  0 below SPACING 1.0, which is why the Gong's own 0.70 does not depend on
 *  it: the Gong's series is 1, 2, 3, ... and p^0.70 is itself, to the bit.
 *
 *  NO TWO VOICES CAN MEET. An exponent stretches a shape, it cannot reshape
 *  one, and these three shapes differ: the exponent that would map the Tine's
 *  second partial onto the Celesta's is 0.552, and for the third it is 0.589,
 *  for the fourth 0.619. No single number satisfies them. Measured over the
 *  eight partials the device casts and over every pair of knob positions the
 *  panel allows, the closest two voices come is 276 cents RMS - over two
 *  semitones, on every partial at once. tools/pool_voice.py is that
 *  measurement, and it fails if a range is ever widened past it.
 *
 *  THE ENDS OF THE KNOB ARE THE PANEL'S, not this file's: see SPACING in
 *  firmware/pool/app.c, which holds one lo, one hi and one home per voice so
 *  they can be moved by ear. This clamp is only a guard against nonsense.
 */
#define GB_SP_MIN GBK(0.20)
#define GB_SP_MAX GBK(2.00)

/*  the reference's own mode series, lifted from gb_ref.c's voice bank entry
 *  for entry.
 *    Gong     the plain harmonic series - a struck plate's modes are not
 *             harmonic, and STRANGE is what makes it one;
 *    Celesta  a free-free bar left alone, the roots of cos x cosh x = +1 -
 *             the 2.7565 glockenspiel partial that makes a small struck
 *             plate sound like a bell;
 *    Tine     a clamped-free bar, a Rhodes tine: 6.267 and 17.547, which is
 *             why a tine is a thud with a bell a long way above it.
 */
/*  THE THREE 1.15 MODE SERIES HAVE MOVED to tools/gen_voices.py, which is
    where they are now read and baked at each voice's home stretch. They were
    sixteen entries long and the roll used eight.  */

/* ---- the state --------------------------------------------------------- */

static uint32_t ALLOY   = 141026;
static gbreal   K_DECAY = GBK(2.0);        /* the Gong */
static gbreal   K_DAMP  = GBK(1.0);
/*  SPACING IS NOT A KNOB. The voice sets it, baked into its ratios. K_SPACE
    exists only so that pool_set_spacing() can remain as a no-op while the Max
    side still calls it - the panel does not, and nothing reads it.  */
static gbreal   K_SPACE = GBK(1.0);
/*  STRANGE, 0 to 1, and NOT cubed any more - see pool_set_strange()  */
static gbreal   K_STRX  = GBK(0.0);
/*  TILT IS A KNOB, dB an octave, and it is an OFFSET on the
    voice's own home tilt rather than an absolute. 0 is the voice as it is.  */
static gbreal   K_TILT  = GBK(0.0);
static gbreal   K_WIDTH = GBK(1.0);
static gbreal   K_HUMAN = GBK(0.0);
static int      K_VOICE = 0;             /* 0 Gong, 1 Celesta, 2 Tine */
/*  the tuning the board was last built with, kept only so that
    pool_notes_per_octave() can answer - hocket's pitch modes need it  */
static int      K_TUNING = 0;
static int      K_NP    = 8;
static int      dirty   = 1;

/*  THE CAST TABLES, IN TWO SETS, and the reason is the sequencer.
 *
 *  With every strike coming from the UI frame, a rebuild and a strike cannot
 *  overlap: both run in the main loop. The sequencer breaks that - it has to
 *  be advanced from the render to keep musical time, because the UI frame is
 *  only 60 a second and a sixteenth at 120 bpm is 125 ms, so a step driven
 *  from the frame would land up to 16 ms out and unevenly.
 *
 *  Striking from the render means the AUDIO INTERRUPT CAN LAND IN THE MIDDLE
 *  OF A REBUILD: pool_settle() runs in the main loop, writes sixteen bars of
 *  sixteen slots, and the interrupt can arrive at any point in that. The
 *  strike would then read a row that is half old and half new. One odd gong,
 *  no crash - and exactly the sort of thing that is impossible to find later,
 *  so it is not going on the hardware.
 *
 *  So pool_settle() builds into the set that is NOT live and then makes it
 *  live with a single int write, which is atomic on this chip. A strike reads
 *  that int once, into a local, and uses one coherent set throughout. The cost
 *  is 3,072 B of the pool at single precision and nothing at all per sample.
 */
static GB_POOL gbreal t_ratio[2][GB_NK][GB_NPMAX];
static GB_POOL gbreal t_level[2][GB_NK][GB_NPMAX];
static GB_POOL gbreal t_decay[2][GB_NK][GB_NPMAX];
/*  THREE TABLES THAT ARE JUST THE THREE ABOVE, WITH THE STRIKE'S OWN
 *  TRANSCENDENTALS ALREADY TAKEN.
 *
 *  Taken at the strike instead, each one is PER PARTIAL: a pow() for the
 *  strike's level shape, a log() for the accent's brightness and an exp() for
 *  the decay coefficient - plus a cos() and a sin() for a pan position that is
 *  the same for every partial of the strike. Eight partials make that about
 *  fifty library calls in one block, in the audio interrupt.
 *
 *  All three inputs change only when roll_bar() runs, which is when a knob,
 *  the voice, the scale or the layout changes - never between two strikes. So
 *  they are taken there instead, and the strike reads them.
 *
 *  BIT-EXACT, WHICH IS THE WHOLE CONSTRAINT: gate_bitidentical holds this
 *  engine's sound to frozen hashes. The same function on the same input gives
 *  the same bits whenever it is called, and the strike's arithmetic ORDER is
 *  unchanged - t_logr is dropped into the expression exactly where log() was.
 *
 *  3,072 B of the pool at single precision, the same as the three above.  */
static GB_POOL gbreal t_lvs[2][GB_NK][GB_NPMAX];   /* pow(level, S_LPOW)    */
static GB_POOL gbreal t_logr[2][GB_NK][GB_NPMAX];  /* log(ratio)            */
static GB_POOL gbreal t_dmul[2][GB_NK][GB_NPMAX];  /* exp(-ln1000/(dt*SR))  */
/*  THE STRIKE'S LEVEL EXPONENT, which t_lvs above is pow()ed by. It lives
    here and not with the other five S_* tables because roll_bar() reads it
    and roll_bar() is above them - see the note where they are declared. The
    rows are in the voice table's own order.  */
static const gbreal S_LPOW[GB_NSTRIKE] = { GBK(1.35), GBK(0.70), GBK(1.0),
                                  GBK(1.0), GBK(1.0), GBK(1.0) };
static volatile int t_live = 0;      /* which set a strike should read */
static GB_POOL int b_index[GB_NK];              /* which pitch the alloy is cut at */
static GB_POOL gbreal b_hz[GB_NK];
static GB_POOL gbreal b_pan[GB_NK];

/*  THE PRESETS - a voice, and the four knob positions it jumps them to. A
    preset may only set what a knob can reach, and the knobs bend the sound
    freely afterwards.

    DAMP IS 1 IN ALL THREE. Without the overtone ping, the Celesta's and the
    Tine's DAMP have to be FITTED - 2.657 and 1.562 - because there is nowhere
    to put the offset, and the fit leaves the overtones above the first up to
    74 % short of the real voice's. With V_PING, dec1/ratio^DAMP * V_PING at
    DAMP 1 IS the reference's dec1/ratio * VPING, so the right answer is the
    plain 1.

    DECAY IS THE REFERENCE'S FACTORY DECAY TIMES THE VOICE'S VDECF, which is
    worth being able to check: the reference opens at DECAY 2.5 s, the
    Celesta's VDECF is 0.45 and 2.5 x 0.45 = 1.125, and the Tine's is 1.00, so
    2.5 stays 2.5. The Gong's 2 s is not that at all - it was chosen by ear.

    SPACING stands in for the reference's fixed mode series, which this engine
    has none of: it is the exponent whose p^SPACING best fits the voice's
    table, within 23 cents on the Celesta and 21 on the Tine.
    tools/pool_voice.py measures it rather than taking the claim on trust.

    THE PANEL DOES NOT USE THESE NUMBERS - it holds knob STEPS and jumps to
    the nearest one, so firmware/pool/app.c has the quantised row and
    tools/pool_voice.py measures what the rounding costs. These are the exact
    values, which is what the host renders and what the fit means.

      order: VOICE  SPACING  DAMP  DECAY  STRANGEX  */
static const int PRESET_V[3] = { 0, 1, 2 };
static const gbreal PRESET[3][4] = {
	{ GBK(0.7),          GBK(1.0),
	  GBK(2.0),                GBK(0.04287499999999999) },
	{ GBK(1.0),          GBK(1.0),
	  GBK(1.1249999999980254), GBK(0.04287499999999999) },
	{ GBK(1.0),          GBK(1.0),
	  GBK(2.499999999995612),  GBK(0.04287499999999999) },
};

/* ---- the roll ---------------------------------------------------------
 *
 *  One bar's sixteen slots. This is gb_roll.js's rollKey() with TWEAK on and
 *  SCRAMBLE at 0: at SCRAMBLE 0 the ratios are the SORTED random draws, so
 *  the sort is the whole of what a BRIGHT dial would do and there is no such
 *  dial.
 */
static void roll_bar(int bar, int w)
{
	/*  THE VOICE IS THE SOUND: its overtones sit where its own table
	    says, at its own loudness, dying at its own rate. There is no SPACING
	    knob and each voice's stretch is baked into those ratios, so a voice
	    cannot be turned into another one and the main note never moves.

	    STRANGE IS RELATIVE. Blending the voice's ratio towards a random draw
	    from one absolute window - 1.5 to 13, stretched by SPACING - makes
	    what a given amount of STRANGE does depend on where in that window
	    the voice happens to sit, and across eleven voices with ratios from
	    1.2 to 34 that cannot be one rule. So it pushes each overtone off its
	    own place by a fraction of THE GAP TO ITS NEARER NEIGHBOUR: zero is
	    exactly the voice's pattern, full is about halfway to the neighbour.
	    One rule adapts to every voice, and because the push can never exceed
	    half a gap, two overtones can meet but can never swap places.

	    AND IT IS NOT CUBED - see pool_set_strange(). Cubed, the first
	    fifteen steps of the knob do nothing.  */
	const GbVoice *V = &GB_VOICE[K_VOICE];
	gbreal dec1 = K_DECAY;
	int key = b_index[bar], i, np = V->np;

	if (np > K_NP)      { np = K_NP; }
	if (np > GB_NPMAX)  { np = GB_NPMAX; }

	t_ratio[w][bar][0] = GBK(1.0);
	t_level[w][bar][0] = GBK(1.0);
	t_decay[w][bar][0] = dec1;

	for (i = 1; i < GB_NPMAX; i++) {
		gbreal base, lo, hi, gap, rt, db, dt, u0, u1, u2;
		/*  p is still the alloy's draw index and not the ratio, so the
		    random spots are where they have always been for this bar  */
		int p = i + 1;
		if (i >= np) {
			/*  a voice shorter than the table: the rest are silent, and
			    they are given a sane ratio and ring anyway so that nothing
			    downstream has to read a zero  */
			t_ratio[w][bar][i] = GBK(1.0);
			t_level[w][bar][i] = GBK(0.0);
			t_decay[w][bar][i] = P_FLOOR;
			continue;
		}
		base = V->ratio[i];
		u0 = uni(ALLOY, key, p, 0);
		u1 = uni(ALLOY, key, p, 1);
		u2 = uni(ALLOY, key, p, 2);

		/*  THE GAP TO THE NEARER NEIGHBOUR. The top overtone has nothing
		    above it, so it uses the gap below - which is what keeps the
		    knob doing the same KIND of thing all the way up a voice.  */
		lo = base - V->ratio[i - 1];
		hi = (i + 1 < V->np) ? V->ratio[i + 1] - base : lo;
		gap = (lo < hi) ? lo : hi;
		if (gap < GBK(0.0)) { gap = GBK(0.0); }

		rt = base + (u0 * GBK(2.0) - GBK(1.0)) * GBK(0.5) * gap
		            * K_STRX * V->strx;
		if (rt < GBK(0.01)) { rt = GBK(0.01); }
		t_ratio[w][bar][i] = rt;

		/*  the voice's own level, tilted. TILT is a knob and
		    it is centred on the voice's home, so K_TILT 0 is the voice as it
		    is and the Gong keeps its -1 dB an octave without the knob being
		    anywhere but the middle.  */
		db = V->lev[i] + (V->tilt + K_TILT) * log(rt) / GBK(0.6931471805599453)
		     + (u1 * GBK(2.0) - GBK(1.0)) * P_ROUGHL;
		t_level[w][bar][i] = pow(GBK(10.0), db / GBK(20.0));

		/*  and the voice's own ring for this overtone, against the note's,
		    still divided by ratio^DAMP so the knob means what it meant  */
		/*  THE ORDER OF THESE MULTIPLIES IS THE OLD ENGINE'S, deliberately:
		    (dec1 / ratio^DAMP) * ring, not dec1 * ring / ratio^DAMP. The two
		    differ in the last bit of a double, and the three original voices
		    are meant to be bit-identical to what they were.  */
		dt = (dec1 / pow(rt, K_DAMP)) * V->dec[i]
		     * (GBK(1.0) + (u2 * GBK(2.0) - GBK(1.0)) * P_ROUGHR);
		t_decay[w][bar][i] = dt > P_FLOOR ? dt : P_FLOOR;
	}

	/*  AND THE THREE DERIVED TABLES, from the values
	    just stored. A separate loop over all GB_NPMAX slots, so the silent
	    tail of a short voice is filled too and nothing downstream reads a
	    stale entry.

	    EACH LINE IS THE EXPRESSION THE STRIKE USED TO EVALUATE, moved and
	    not rewritten:
	      t_lvs   was  pow(lv, S_LPOW[st])          once a partial
	      t_logr  was  log(t_ratio[v][bar][slot])   once a partial, accented
	      t_dmul  was  exp(-P_LN1000 / (dt * GB_SR)) once a partial

	    t_dmul is the dvar == 1 and ring == 1 case: HUMAN and the accent's
	    ring both scale t_decay AT THE STRIKE, so when either is in play the
	    strike still has to call exp(). The strike says so where it chooses.  */
	{
		const int st2 = (V->strike < 0 || V->strike >= GB_NSTRIKE)
		                  ? 0 : V->strike;
		for (i = 0; i < GB_NPMAX; i++) {
			gbreal lv = t_level[w][bar][i];
			t_lvs[w][bar][i] = (i > 0 && S_LPOW[st2] != GBK(1.0))
			                     ? pow(lv, S_LPOW[st2]) : lv;
			t_logr[w][bar][i] = log(t_ratio[w][bar][i]);
			t_dmul[w][bar][i] =
			    exp(-P_LN1000 / (t_decay[w][bar][i] * GB_SR));
		}
	}
}

/* ---- the wave, and the four knobs that shape it -----------------------
 *
 *  THERE IS NO WAVE LIST. Every overtone is a sine, and four knobs on the
 *  sound page colour that sine: FOLD, LEAN, HALF and GRIT. All four at zero
 *  is a pure sine.
 *
 *  WHY FOUR KNOBS AND NOT A LIST: the sounds worth having are specific
 *  combinations, a list of them makes a horrible sound easier to reach than a
 *  nice one, and the two-tone waves on such a list cost double against a
 *  budget that cannot spare it.
 *
 *  THE THREE SHAPES A LIST WOULD HAVE HELD ALL EXIST as knob positions:
 *
 *    FOLD   sin(beta * s), beta = 6 * knob, so the Folded sine - beta 3 - is
 *           the knob at exactly 0.5.
 *    LEAN   sin(x + lean * sin x), lean = 1.2 * knob, so the Leaning sine -
 *           lean 0.6 - is the knob at exactly 0.5.
 *    HALF   a blend towards the BAND-LIMITED half-sine table, built out of
 *           the sine's own harmonics. At the knob's top it IS the Half-sine.
 *
 *  WHY HALF IS A BLEND AND THE OTHER TWO ARE NOT. Half-wave rectification
 *  puts a corner in the wave, and a corner in a 1024-point table is aliasing
 *  waiting to happen high up the board; the half-sine table is a truncated
 *  harmonic sum for exactly that reason. Blending towards that table keeps
 *  every position band-limited. Fold and lean have no corner, so their
 *  closed forms are safe and exact.
 *
 *    GRIT   a small wavetable as a feature rather than a bug: the shaped wave
 *           is read back through a COARSER grid, 4096 points down to 64, so
 *           the stairs are in the table itself. Linear interpolation between
 *           two equal entries is that entry, so the stairs survive the
 *           render's own reading and this is interpolation off without a
 *           second code path.
 *
 *  AND THERE IS NO METAL, BOTTLE, TWO-SINE OR ONE RATE. What that buys:
 *
 *    - EVERY OVERTONE COSTS ONE. There is no cost_of() and the budget is
 *      partials, so 80 cost units is 80 partials whatever is playing. With
 *      two-tone waves it is 80 on a plain wave and FORTY on One rate, which
 *      is the single biggest reason a cost model stops tracking block time.
 *    - NO SECOND READ in the slot, and so no pair's phase, increment or
 *      quarter-turn attack fix - four fields off Part and a branch out of the
 *      inner loop.
 *    - ONE RENDER LIST AND NOT TWO. No livep, no npair, and no second loop in
 *      either render path.
 *    - THREE TABLES AND NOT SIX, and only one of them is ever played: on the
 *      device that is 1025 x 4 x 3 = 12,300 B against 24,600 B.
 */
#define FOLD_FULL GBK(6.0)       /* beta at the top of the knob             */
#define LEAN_FULL GBK(1.2)       /* the lean at the top of the knob         */
#define GRIT_BITS 6              /* at the top: 4096 points down to 64      */
/*  THE HALF-SINE'S HARMONIC SUM, and 15 IS A VOICING DECISION AND NOT AN
    ACCURACY ONE: a longer sum is a SHARPER corner and more to alias with high
    up the board. At 64 the half-sine comes out 96 steps of a 16-bit render
    away from the one this instrument has, which is audible.  */
#define NHARM 15

/*  three tables: the pure sine, the band-limited half-sine, and THE WAVE,
    which is the only one the render ever reads  */
#define GB_TAB_SINE  0
#define GB_TAB_HALF  1
#define GB_TAB_PLAY  2
static GB_POOL gbreal wavetab[GB_NTAB][GB_WLEN + 1];

/*  the four knobs, 0 to 1  */
static gbreal K_FOLD = GBK(0.0), K_LEAN = GBK(0.0);
static gbreal K_HALF = GBK(0.0), K_GRIT = GBK(0.0);

/*  THE WAVE, redrawn from the four knobs. Redrawing the stored wave when a
    knob moves is what keeps PLAYING at one table read an overtone: the
    shaping is paid for once, in the UI frame, by whoever turned the knob.
    The redraw measures about 0.9 ms for 4096 points on the Mac and the
    device's table is a quarter of that; it happens once when the knob clicks,
    never in the audio interrupt.  */
static void waves_shape(void)
{
	gbreal beta = K_FOLD * FOLD_FULL, lean = K_LEAN * LEAN_FULL;
	gbreal mx = 0, nrm;
	int i, step = 1 << (int)(K_GRIT * GBK((gbreal)GRIT_BITS) + GBK(0.5));

	if (step < 1) { step = 1; }
	if (step > GB_WLEN) { step = GB_WLEN; }
	/*  the fold's own normaliser: the largest |sin(beta * s)| a |s| <= 1 can
	    reach is sin(beta) while beta is inside a quarter turn, and 1 after
	    that, so the wave keeps its peak wherever the knob is  */
	nrm = (beta <= M_PI / GBK(2.0)) ? sin(beta) : GBK(1.0);
	if (nrm < GBK(1e-9)) { nrm = GBK(1e-9); }

	for (i = 0; i <= GB_WLEN; i++) {
		/*  GRIT first, as an INDEX: the wave is read off a coarser grid, so
		    the stairs are in the table and survive the render's own linear
		    read between two equal entries  */
		int k = ((i / step) * step) % GB_WLEN;
		gbreal x = (gbreal)k * GBK(2.0) * M_PI / GB_WLEN;
		gbreal v = sin(x + lean * wavetab[GB_TAB_SINE][k]);
		if (beta > GBK(0.0)) { v = sin(beta * v) / nrm; }
		if (K_HALF > GBK(0.0)) {
			/*  THE BLEND IS WRITTEN (1-h)*a + h*b AND NOT a + h*(b-a), and
			    the difference is not style. At h exactly 1 the first form is
			    0*a + 1*b, which IS b to the bit; the second is a + (b - a),
			    which rounds and is not. Written the second way the top of
			    the knob comes out 96 steps of a 16-bit render away from the
			    Half-sine table instead of on it, and the top of the knob has
			    to BE the Half-sine.  */
			v = (GBK(1.0) - K_HALF) * v + K_HALF * wavetab[GB_TAB_HALF][k];
		}
		wavetab[GB_TAB_PLAY][i] = v;
		if (fabs(v) > mx) { mx = fabs(v); }
	}
	/*  to peak 1, so that no knob on this page is also a volume control  */
	if (mx < GBK(1e-9)) { mx = GBK(1e-9); }
	for (i = 0; i <= GB_WLEN; i++) { wavetab[GB_TAB_PLAY][i] /= mx; }
}

static void waves_init(void)
{
	int i, n;
	for (i = 0; i <= GB_WLEN; i++) {
		wavetab[GB_TAB_SINE][i] = sin((gbreal)i * GBK(2.0) * M_PI / GB_WLEN);
	}
	/*  half-sine: half-wave rectified, DC left out. Summed out of the sine
	    table, which is what keeps its phase relationship exact and keeps it
	    band-limited - see the note above on why HALF is a blend.  */
	for (i = 0; i <= GB_WLEN; i++) {
		gbreal hs = GBK(0.5) * wavetab[GB_TAB_SINE][i % GB_WLEN];
		for (n = 2; n < NHARM; n += 2) {
			hs -= (GBK(2.0) / M_PI)
			      * wavetab[GB_TAB_SINE][(i * n + GB_WLEN / 4) % GB_WLEN]
			      / (gbreal)(n * n - 1);
		}
		wavetab[GB_TAB_HALF][i] = hs;
	}
	/*  to peak 1, so that turning HALF up does not move the headroom  */
	{
		gbreal mx = 0;
		for (i = 0; i <= GB_WLEN; i++) {
			gbreal a = fabs(wavetab[GB_TAB_HALF][i]);
			if (a > mx) { mx = a; }
		}
		if (mx < GBK(1e-9)) { mx = GBK(1e-9); }
		for (i = 0; i <= GB_WLEN; i++) { wavetab[GB_TAB_HALF][i] /= mx; }
	}
	waves_shape();
}

/*  THERE IS NO PAIR BEAT. Two-sine and One rate are the ordinary table read
    multiplied by a slow one out of the sine table, which is what makes them
    cost two cost units an overtone, and none of it is here: no TWOCENTS, no
    TWOHZ, no PAIR_PH0, no pair_th, no pair_init(), no ph2/inc2 fields, no
    quarter-turn attack fix and no second read in POOL_SLOT.  */


/* ---- the pool ---------------------------------------------------------
 *
 *  One flat array, GB_POOL_N slots, no voices. A slot knows its own phase,
 *  its own increment, its own amplitude and fade, its own two pan gains and
 *  its own wave channel. Nothing above it knows which gong it came from
 *  except `bar` and `gen`, which the budget and the counters use.
 */
typedef struct {
	uint32_t ph, inc;
	gbreal amp, dmul, gl, gr;
	gbreal atk, aramp;        /* the 1 ms fade-in: gain, and its step   */
	int16_t bar;              /* -1 is free */
	int16_t wave;             /* the TABLE it reads, not the menu position */
	/*  WHICH PLAYER struck it - the keys, the sequencer or hocket. It is
	    only the re-strike rule that reads it, and it costs no RAM at all:
	    it lands in the padding the three int16s already leave before gen -
	    52 bytes a slot before and after, which --cost prints as slotbytes
	    and tools/clash_check.py asserts.  */
	int8_t  src;
	uint32_t gen;             /* which strike */
} Part;

static GB_POOL Part pool[GB_POOL_N];
static uint32_t STRIKE_N = 0;
static long n_steals = 0, n_drops = 0, n_restacks = 0, n_sheds = 0;
/*  AND THE ONE THAT SHOULD NEVER MOVE: a FUNDAMENTAL that was refused. The
    main note is always kept, and a forced placement can only fail if there
    are not enough live slots to pay for it - which cannot happen with a pool
    at its ceiling. This counter is how that is measured rather than asserted;
    tools/pool_budget.py fails if it moves.  */
static long n_dropfund = 0;
static GB_POOL gbreal SHED_DM;         /* the 4 ms fade, worked out at init */
/*  1 is the rule below - a re-strike reuses its own bar's slots. 0 turns it
    off, which is what tools/stage_c.py measures against. The device ships
    with it on; it is a switch only because the measurement needs both.  */
static int RESTACK = 1;

/*  THE PICKUP'S STATE, per bar: the three numbers a strike latches, the DC
    blocker's two, and the bar's own pan. Only the Tine uses any of it.  */
static GB_POOL gbreal pk_pre[GB_NK], pk_post[GB_NK], pk_asym[GB_NK];
static GB_POOL gbreal pk_dc1[GB_NK], pk_dc2[GB_NK];
static GB_POOL gbreal pk_gl[GB_NK], pk_gr[GB_NK];
static GB_POOL gbreal pk_sum[GB_NK];
static GB_POOL gbreal TP_DCR;            /* the blocker's pole, set at init */

/*  THE FIVE STRIKES, as the listening pack plays them. The pack renders soft,
    hard, click, bloom and staggered on a flat overtone set to show what each
    one IS; here they sit on top of a voice that already has its own levels,
    so the two level shapes are an EXPONENT on the overtone's linear level
    rather than outright scaling. An exponent leaves the note itself alone -
    the note's level is exactly 1 and 1 to any power is 1 - so changing a
    voice's strike never changes how loud the note is, only how loud its
    overtones are against it. An outright 0.25^(i/2) would make a soft voice
    vanish on top of its own roll-off.

      soft     the uppers quieter    hard     the uppers nearer the note
      click    a noise burst         bloom    the overtones swell in after
      stagger  the overtones enter one after another, lowest first

    S_ATK0 is the note's own fade-in, S_ATKB and S_ATKK the overtones' - ms,
    and the base plus so many per overtone - and S_DLYK the stagger's step.
    A delay costs nothing: see the clamped fade-in in POOL_SLOT.  */
/*  A SIXTH SHAPE, "struck", WHICH IS THE PLAIN ONE: every partial gets a flat
    P_ATKMS (1 ms) fade-in, no per-slot delay, no burst and NO level shaping.
    None of the first five is that, which is why it is a row of its own. It is
    APPENDED so that none of the other five moves, because the listening pack
    names them by these indices.

    AND NOTHING USES bloom OR stagger: every voice has a clear struck onset.
    The rows stay so that the pack's numbers stay true.  */
/*  S_LPOW IS DECLARED WITH THE DERIVED TABLES, further up, because its pow()
    is taken in roll_bar() and roll_bar() is above this block. The other five
    stay here: nothing before the strike reads them.  */
static const gbreal S_ATK0[GB_NSTRIKE] = { GBK(1.0), GBK(1.0), GBK(1.0),
                                  GBK(4.0), GBK(1.0), GBK(1.0) };
static const gbreal S_ATKB[GB_NSTRIKE] = { GBK(1.0), GBK(1.0), GBK(1.0),
                                  GBK(100.0), GBK(1.0), GBK(1.0) };
static const gbreal S_ATKK[GB_NSTRIKE] = { GBK(0.0), GBK(0.0), GBK(0.0),
                                  GBK(50.0), GBK(0.0), GBK(0.0) };
static const gbreal S_DLYK[GB_NSTRIKE] = { GBK(0.0), GBK(0.0), GBK(0.0),
                                  GBK(0.0), GBK(45.0), GBK(0.0) };
static const int    S_CLICK[GB_NSTRIKE] = { 0, 0, 1, 0, 0, 0 };

/*  THE CLICK STRIKE'S NOISE BURST: five milliseconds of noise, rolled off, on
    the attack only. It is one burst for the whole instrument rather than one
    a slot, because a click is a transient
    that happens AT a strike and two clicks a millisecond apart are one
    click. It costs a compare a sample and does its work only while a burst
    is running.  */
static GB_POOL gbreal clk_env = GBK(0.0), clk_y = GBK(0.0);
static GB_POOL uint32_t clk_rnd = 20261127u;
#define P_CLICKMS GBK(1.5)       /* how fast the burst dies, ms             */
#define P_CLICKRO GBK(0.35)      /* its one-pole roll-off                   */
#define P_CLICKLV GBK(0.8)       /* how loud, against the strike            */
static gbreal clk_dmul = GBK(0.0);

/*  the limiter's gain and its two coefficients, worked out at init  */
static GB_POOL gbreal lim_g = GBK(1.0), lim_atk, lim_rel;
static long n_limits = 0;                /* samples at which it gave way */
/*  and a PEAK HOLD on what goes into tanh, 0 to 1 - the worst-load idea
    applied to the output: if a loud note ever does drive the knee, this is
    the number that will say so. HOME clears it with the other peaks.  */
static GB_POOL gbreal out_pk = 0;

static void pool_free_all(void)
{
	int i;
	for (i = 0; i < GB_POOL_N; i++) {
		pool[i].bar = -1;
		pool[i].amp = 0;
		pool[i].src = GB_SRC_KEYS;
	}
	for (i = 0; i < GB_NK; i++) {
		pk_pre[i] = GBK(1.0); pk_post[i] = GBK(1.0); pk_asym[i] = 0;
		pk_dc1[i] = 0; pk_dc2[i] = 0;
		pk_gl[i] = GBK(0.7071067811865476); pk_gr[i] = GBK(0.7071067811865476);
	}
}

void pool_init(void)
{
	int b;
	waves_init();
	TP_DCR = GBK(1.0) - GBK(2.0) * M_PI * TP_DCHZ / GB_SR;
	/*  a one-pole either way: the fraction of the way it moves per sample  */
	lim_atk = GBK(1.0) - exp(-GBK(1.0) / (P_LIMATK * GBK(0.001) * GB_SR));
	lim_rel = GBK(1.0) - exp(-GBK(1.0) / (P_LIMREL * GBK(0.001) * GB_SR));
	lim_g = GBK(1.0);
	rev_init(GB_SR);               /* the reverb's send */
	clk_env = GBK(0.0);
	clk_y = GBK(0.0);
	clk_rnd = 20261127u;
	clk_dmul = exp(-P_LN1000 / (P_CLICKMS * GBK(0.001) * GB_SR));
	n_limits = 0;
	pool_free_all();
	for (b = 0; b < GB_NK; b++) {
		b_index[b] = b;
		b_hz[b] = GBK(110.0);
		b_pan[b] = GBK(0.08) + GBK(0.84) * ((gbreal)b
		                                    / (gbreal)(GB_NK - 1));
	}
	SHED_DM = exp(-P_LN1000 / (P_SHEDMS * GBK(0.001) * GB_SR));
	dirty = 1;
	pool_settle();
}

int pool_settle(void)
{
	int b;
	if (!dirty) { return 0; }
	{
		/*  into the set that is not live, then one int write to swap. A strike
		    from the audio interrupt therefore always reads a whole set.  */
		int w = 1 - t_live;
		for (b = 0; b < GB_NK; b++) { roll_bar(b, w); }
		t_live = w;
	}
	dirty = 0;
	return 1;
}

/*  WHERE A PARTIAL GOES, which is the whole of the budget. See place().
 *
 *  In order: THIS PLAYER'S OWN slots on this bar, if it is already ringing;
 *  then a free slot, if the BUDGET allows one; then the quietest overtones
 *  anywhere, as many as it takes to pay for what is asking, and only if they
 *  are quieter than the partial asking for them.
 *
 *  THE FIRST RULE IS THE ONE THAT MATTERS, and the order is the rule: free
 *  slots are checked AFTER it, because checking them first would let a
 *  re-strike ADD to a ringing bar whenever the pool had room. It is not about
 *  running out of slots; it is about one player's bar never being two gongs.
 *  Without it, striking one bar a hundred times puts a hundred copies of the
 *  same partial, at the same frequency and the same phase, into the pool:
 *  they sum coherently, and the budget bounds the level rather than removing
 *  it. tools/stage_c.py measures a hundred strikes a second on one bar at
 *  +9.81 dB over one strike with the rule off and +0.00 dB with it on, which
 *  is the difference between one note triggered a hundred times at once and
 *  an instrument. With it, a re-strike reuses its own slots and one player
 *  costs eight slots on a bar however hard it is played.
 *
 *  AND IT IS PER PLAYER. Keyed on the bar alone the rule cannot tell one
 *  player from another: with the sequence sounding a note and a key playing
 *  the same note, the key's eight partials take over the sequence's eight
 *  slots one at a time and the sequence's note stops - and the other way
 *  round, and the same for a hocket answer on Echo. The two cut each other
 *  off as though they shared one note-off.
 *
 *  So `mine` matches the bar AND the src: three players at eight slots a bar
 *  each. WHAT IT COSTS: nothing against the budget, which is a ceiling and is
 *  unchanged at GB_COST - a block can never cost more than it could before.
 *  What it spends is slots INSIDE that ceiling: one note sounded by all three
 *  players at once holds up to 24 of the 80 where one player's would hold 8,
 *  so in a busy moment the faintest overtones of other notes give way sooner
 *  and DROP rises. That is the budget working as designed, and it is the
 *  price of hearing every strike.
 *
 *  THE RE-STRIKE PATH PAYS THE DIFFERENCE. A re-strike takes a slot that is
 *  already paid for at the cost of one partial, so what it owes is `cost`
 *  minus that - and the quietest overtones cover it. Reusing the slot before
 *  the budget check instead lets a partial that costs more than the slot did
 *  spend over the ceiling, which across a wave change on sixteen re-struck
 *  bars measured 160 against a ceiling of 80.
 *
 *  THE MAIN NOTE IS ALWAYS KEPT: the fundamental arrives `forced` and takes
 *  whatever it must. Every other partial only takes from something QUIETER
 *  than itself, so what gives way first is the quietest overtone - and a
 *  fundamental only gives way when it really is the quietest thing sounding.
 *
 *  A slot handed back is marked unowned, so it costs nothing against the
 *  budget at once and may be reused immediately. If nothing reuses it,
 *  SHED_DM fades it out over 4 ms rather than cutting it, which is what stops
 *  a steal clicking and is the same fade pool_shed() uses.
 */
/*  WHAT A PARTIAL COSTS AGAINST THE BUDGET: a two-tone overtone - Two-sine or
    One rate - counts as TWO.

    That weight was measured twice. ref/gb_ref.c's own cost
    table has the pair wave at x1.93 MEASURED ON THE UNIT; this engine's
    marginal cost on the Mac is x1.48, lower because the Mac's
    double-precision maths dominates differently from the chip's
    single-precision FPU and its 1024-point tables. Two is the round number
    above both, so the budget cannot be overspent by rounding the weight.  */
/*  THERE IS NO cost_of() HERE. With two-tone waves a partial costs 1 or 2;
    with none, every partial costs 1 and the budget is partials again. A cost
    that is not partials is the single biggest reason a cost model stops
    tracking the block time.  */

/*  FREE UP `need` COST UNITS by handing back the quietest overtones, skipping
 *  `keep`. Nothing is touched unless the whole debt can be paid, so a refusal
 *  costs the pool nothing. Returns what was freed, or -1 if it would have had
 *  to take something no quieter than `amp` without being `forced`.
 *
 *  At most three can be needed: a partial costs 1 or 2, so the debt is never
 *  more than 2, and every victim pays at least 1.
 *
 *  A slot handed back is marked unowned, so it stops counting against the
 *  budget at once and may be reused immediately. If nothing reuses it, SHED_DM
 *  fades it out over 4 ms rather than cutting it - which is what stops a steal
 *  clicking, and is the same fade pool_shed() uses.
 */
static int free_cost(int need, gbreal amp, int forced, int keep, int *first)
{
	int vic[3], nv = 0, i, j, freed = 0;
	gbreal loudest = 0;
	while (freed < need && nv < 3) {
		int q = -1;
		gbreal qa = 0;
		for (i = 0; i < GB_POOL_N; i++) {
			if (pool[i].bar < 0 || pool[i].amp <= 0) { continue; }
			if (i == keep) { continue; }
			for (j = 0; j < nv; j++) { if (vic[j] == i) { break; } }
			if (j < nv) { continue; }
			if (q < 0 || pool[i].amp < qa) { q = i; qa = pool[i].amp; }
		}
		if (q < 0) { break; }
		if (qa > loudest) { loudest = qa; }
		vic[nv++] = q;
		freed += 1;
	}
	if (freed < need || nv == 0 || (!forced && loudest >= amp)) { return -1; }
	for (i = 0; i < nv; i++) {
		pool[vic[i]].bar = -1;
		if (pool[vic[i]].dmul > SHED_DM) { pool[vic[i]].dmul = SHED_DM; }
		n_steals++;
	}
	if (first) { *first = vic[0]; }
	return freed;
}

/*  ---- WHY A STRIKE IS MEASURED AND NOT CHARGED. The measurement is the
    argument.

    THE SYMPTOM A COST MODEL CAN HAVE: the unit taking 2232 us for the
    sixteen-note case and 2996 us for four-note chords with COST pinned at 80
    of 80 in BOTH. The cost is still capping; what it caps has stopped being
    the block's time.

    THERE WERE TWO CAUSES. One is the two-tone waves: such an overtone is
    weighted 2 and takes about 2.15 to 2.3 plain partials of time, so 80 cost
    units is not 80 partials' worth of time. With no two-tone waves, 80 cost
    units is 80 plain partials whatever is playing, and that cause is gone.
    The other is this: the cost counts only what is RINGING, and a strike is
    work of its own - place() scans the pool, free_cost() may scan it again -
    which nothing charges for. The chord case strikes four times as often as
    the sixteen-note case.

    THE WEIGHT IS MEASURED AND IT IS PROVISIONAL. tools/cost_check.py fits a
    block's time out of the engine's own bench: a partial is 0.097 us, a
    strike 1.84 us, so A STRIKE IS WORTH 19 PARTIALS. That is this Mac's
    ratio. The chip's may be quite different - it is in-order, it has no cache
    worth the name, and the pool scan is 80 slots either way - and
    firmware/tools/load_test.py --costunit measures the same three numbers on
    the unit in one go. GB_STRIKE_W is the one number to change afterwards.

    AND IT IS NOT CHARGED AGAINST THE BUDGET, which is the finding. Charged at
    the measured 19 it is the wrong shape of remedy: sixteen bars struck
    together is sixteen strikes in one block, which at 19 apiece is 304 units
    before a single slot is taken, so the pool fills to 24 partials and 780
    FUNDAMENTALS ARE REFUSED. The main note must always be kept, and a chord
    that comes out as nothing is not a cap working.

    WHY, and it is a category error: a partial's time is spent EVERY BLOCK of
    its life, and a strike's is spent ONCE. Over a two-second note a partial
    costs 67 us and its strike 1.84 us. Charging them against the same
    per-block budget treats a spike as a steady load. What a strike really
    does is make ONE block dear - and the right answer to a block that is dear
    is to measure the block, which is the backstop below.

    WHAT IS KEPT HERE is the measurement: strikes_blk is counted and reported,
    and firmware/tools/load_test.py --costunit measures the same three numbers
    on the unit in one go, so the question can be settled there rather than
    guessed at here.  */
#ifndef GB_STRIKE_W
#define GB_STRIKE_W 19           /* partials a strike is worth - measured   */
#endif
static GB_POOL int strikes_blk = 0;   /* strikes since the last block ended */

/*  ---- THE BACKSTOP ANSWERS TO MEASURED BLOCK TIME TOO, so an overrun is
    never left with nothing in its way.

    WHAT THE PLATFORM ALREADY GIVES. It calls app_overload() when a block
    really did take over 90 per cent of its time, and that fades out the
    faintest tails. It is a good backstop and it acts AFTER the fact: the
    block that overran is already late, and nothing stops the NEXT one being
    just as dear.
 
    WHAT THIS ADDS, in one number. The panel hands the engine the last
    block's load as a percentage, every block, and while that is over
    SHED_LOAD a new strike places ITS FUNDAMENTAL AND NOTHING ELSE. So an
    overrun thins the next strikes instead of being met with nothing, and it
    recovers by itself the moment the load drops - there is no state to get
    stuck in and no hysteresis to tune.
 
    THE NOTE IS NEVER REFUSED. Only overtones are held back, which is what
    the cost cap has always done; the difference is that this one answers to
    the clock rather than to a slot count.
 
    SHED_LOAD IS 88 AND NOT 90. The platform's own overload hook fires at 90,
    so this one has to act first or it never acts at all.  */
#ifndef GB_SHED_LOAD
#define GB_SHED_LOAD 88
#endif
static GB_POOL int LOAD_PCT = 0;
static long n_timeshed = 0;
void pool_set_timeload(int pct)   { LOAD_PCT = pct < 0 ? 0 : pct; }
int  pool_timeload(void)          { return LOAD_PCT; }
long pool_timesheds(void)         { return n_timeshed; }
static int STRIKE_W = GB_STRIKE_W;

int pool_budget(void);          /* the live budget, reverb off it */

/*  ---- WHAT A SOUNDING BAR COSTS ON A PICKUP VOICE.
 *
 *  WHAT WAS MEASURED, on the unit against Celesta's own model (floor
 *  108.8 us, 35.175 us a partial, residuals +/-5 us over six points from 8 to
 *  59 partials):
 *
 *      bars sounding   excess over the model, PER BAR
 *            4                 40.9 us
 *            8                 37.4 us
 *           12                 38.0 us
 *           16                 32.4 us
 *
 *  About 37 us a sounding bar - almost exactly what one partial costs - and
 *  the budget charged nothing for it. That is render_pickup() doing its job:
 *  a non-linear shaper and a DC blocker for every bar that is sounding,
 *  because a real Rhodes has a pickup a tine.
 *
 *  SO IT IS PER BAR AND NOT PER PARTIAL, and that is the whole question.
 *  Reading it as 51.5 us a partial is the wrong SHAPE: a straight line in
 *  partials has no per-bar term, so the per-bar cost smears into the slope and
 *  how badly depends on how many bars happen to be sounding when the
 *  measurement is taken. A per-partial weight would overcharge a bar carrying
 *  eight partials and undercharge one carrying two - it would thin chords that
 *  are fine and let sparse held notes through that are not.
 *
 *  ONE UNIT, because the measurement says one: 37 us against a partial's
 *  35.175. PICK_COST is a #define and not a 1 written into the sum so that
 *  the number has somewhere to live if the pickup is ever made cheaper.
 *
 *  WHAT IT MEANS FOR THE PLAYER: GB_COST now buys the same amount of TIME
 *  whichever voice is playing, which is what a budget is for. On Tine with
 *  sixteen bars ringing the partials available come down from 76 to 60, so
 *  the quietest overtones give way sooner - and the main note is still never
 *  refused, which pool_budget.py asserts on this voice now too.
 *
 *  AND IT COSTS EVERY OTHER VOICE NOTHING: V_PICK is 1 for Tine alone, so
 *  pick_charge() returns 0 before it looks at a bit.  */
#define PICK_COST 1

static int pick_charge(uint32_t bmask)
{
	int b, c = 0;
	if (!V_PICK[K_VOICE] || !PICK_COST) { return 0; }
	/*  sixteen shift-and-tests, per STRIKE and per cost reading - not per
	    sample. At 240 MHz that is well under a microsecond and it is not on
	    the render path at all.  */
	for (b = 0; b < GB_NK; b++) {
		if (bmask & (1u << (unsigned)b)) { c += PICK_COST; }
	}
	return c;
}

static int place(int bar, int src, gbreal amp, int forced, int cost)
{
	/*  `used` is what is RINGING and nothing else - see the long note
	    above. A strike's own work is a one-off spike, and charging it against
	    a per-block budget refuses the notes of a chord, which is the wrong
	    remedy and was measured to be so. The spike belongs to the time-aware
	    backstop.  */
	int i, used = 0, free_at = -1, mine = -1, got = -1;
	gbreal mq = 0;
	/*  which BARS are sounding, as sixteen bits. It is
	    built in the one scan below beside `used`, because the pickup is
	    charged per bar and the scan is already walking every slot.  */
	uint32_t bmask = 0;

	/*  ONE SCAN for everything the budget needs: what is spent, where the
	    first free slot is, and - if the rule is on - this bar's own quietest
	    slot.

	    gen != STRIKE_N: a slot THIS strike has already filled is not its own
	    to take again. Without that test the second partial of a strike reuses
	    the first one's slot and a gong comes out as one partial, which is what
	    the first run of tools/stage_c.py measured at 68 dB under where it
	    should have been.  */
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].bar < 0 || pool[i].amp <= 0) {
			if (free_at < 0) { free_at = i; }
			continue;
		}
		used += 1;
		bmask |= 1u << (unsigned)pool[i].bar;
		/*  the bar AND the player: another player's note on this bar is
		    not this strike's to take  */
		if (RESTACK && pool[i].bar == bar && pool[i].src == src
		    && pool[i].gen != STRIKE_N
		    && (mine < 0 || pool[i].amp < mq)) {
			mine = i;
			mq = pool[i].amp;
		}
	}

	/*  AND WHAT THE PICKUP COSTS, before any of the
	    decisions below are taken against it.  */
	used += pick_charge(bmask);

	/*  THIS PLAYER'S OWN SLOT ON THIS BAR FIRST, quietest first - and before
	    the free ones, which is the whole of the rule. Checking free slots
	    first would let a re-strike ADD to a ringing bar whenever the pool had
	    room, which is the stack this is here to stop: it is not about running
	    out of slots, it is about one player's bar never being two gongs.  */
	if (mine >= 0) {
		int delta = cost - 1;
		/*  pool_budget() and not GB_COST - the reverb takes its
		    share off the top, and a strike has to spend against what is
		    actually left.  */
		if (used + delta > pool_budget()
		    && free_cost(used + delta - pool_budget(), amp, forced, mine, 0) < 0) {
			/*  0 and not NULL: GB_POOL_EMBED has no libc headers  */
			n_drops++;
			if (forced) { n_dropfund++; }
			return -1;
		}
		n_restacks++;
		return mine;
	}

	if (used + cost <= pool_budget() && free_at >= 0) { return free_at; }

	{
		int need = used + cost - pool_budget();
		if (need < 1) { need = 1; }   /* no free slot, so one must be made */
		if (free_cost(need, amp, forced, -1, &got) < 0) {
			n_drops++;
			if (forced) { n_dropfund++; }
			return -1;
		}
		return got;
	}
}

/*  THE STRIKE TAKES A FREQUENCY MULTIPLIER, and it is there for two things:
 *
 *    - the SEQUENCE HAS ITS OWN OCTAVE. The OCT buttons move only what is
 *      played on the keys and must not move the running sequence. The board
 *      is built at the keys' octave, so the sequencer strikes with
 *      2^(its octave - the keys') and its absolute pitch therefore does not
 *      move when the keys' octave does;
 *    - hocket's OCTAVE UP and OCTAVE DOWN, which are the same bar an octave
 *      away and so need no pitch on the board at all.
 *
 *  It multiplies the bar's own frequency before the Nyquist fold, so a
 *  partial pushed over the fold by it is dropped like any other and does not
 *  spend budget on silence. 1.0 is the keys' own strike.
 *
 *  AND IT TAKES THE PLAYER: GB_SRC_KEYS, GB_SRC_SEQ or
 *  GB_SRC_HOCK. The re-strike rule is keyed on it - see place() - so that two
 *  players sounding the same note do not take each other's slots.
 */
/*  A STRIKE CARRIES A BRIGHTNESS AND A RING.
 *
 *  A volume-only accent, made by turning the other steps down, sounds like
 *  notes disappearing - because that is what it is. On a real bar or gong a
 *  harder strike is MOSTLY BRIGHTER and rings LONGER, and only a little
 *  louder.
 *
 *  So a strike takes two more numbers:
 *
 *    tiltdb  dB per octave added to the overtones, on top of the TILT knob.
 *            Positive is brighter. The fundamental's ratio is 1 and log2(1)
 *            is 0, so the note itself is never touched, whatever this is -
 *            which is what makes this a brightness and not a level.
 *    ring    a multiplier on every partial's decay TIME. t_decay holds
 *            seconds, so this is seconds directly. At or below 1, so a
 *            strike can be damped shorter but never made to ring longer
 *            than DECAY says - the budget is not stretched by an accent.
 *
 *  NO NEW OVERTONES, so no cost: this re-weights the partials the voice was
 *  going to sound anyway.
 *
 *  pool_strike() passes 0 and 1 and is what every caller that knows nothing
 *  about accents keeps using - the keys, the checks, the gate's reference
 *  renders. Both are guarded by a comparison against their neutral value, so
 *  a plain strike does not execute one extra instruction and a voice without
 *  an accent stays bit-identical to the frozen reference.  */
/*  ONE STRIKE A BLOCK: never land more than one, and queue the rest to the
 *  following blocks.
 *
 *  A strike is the dearest thing this engine does in one block - the level
 *  shape, the slot search, the restack and the per-partial setup - and two
 *  landing together put both of them in the same 2.9 ms. Two-note chords do
 *  that by construction, and a hocket answering a sequencer step on the same
 *  half-step grid does it as well.
 *
 *  So a strike that arrives in a block that already has one is QUEUED, and
 *  the next block takes it before it renders. Nothing is lost and nothing is
 *  thinned: the strike gets its full partials, one block later.
 *
 *  WHAT IT COSTS, and it is a real cost: the second note of a chord is one
 *  block - 2.902 ms - late. That is a flam, and at the top of the queue it is
 *  longer. q_maxwait is how long the worst wait actually was, so the cost can
 *  be measured in the busy case rather than guessed at.
 *
 *  THE ARRIVAL ORDER IS KEPT. A FIFO, so a chord's notes land in the order
 *  they were struck and the sequencer never overtakes a key.  */
#define GB_SQ_N  24            /* how many can wait; the busy case uses ~6 */
typedef struct { int bar; int src; int age;
                 gbreal vel, fmul, tiltdb, ring; } SQEnt;
static GB_POOL SQEnt sq[GB_SQ_N];
static GB_POOL int sq_head = 0, sq_n = 0;
static long n_queued = 0, n_qlost = 0, q_maxwait = 0;

static void strike_now(int bar, gbreal vel, gbreal fmul, int src,
                       gbreal tiltdb, gbreal ring)
{
	gbreal lvar = GBK(1.0), dvar = GBK(1.0), pvar = GBK(1.0);
	gbreal s_gl, s_gr;                 /* the strike's pan, once */
	gbreal amp[GB_NPMAX];
	int ord[GB_NPMAX], i, n = 0, v;
	/*  the voice and its strike, read once  */
	const GbVoice *V = &GB_VOICE[K_VOICE];
	const int st = (V->strike < 0 || V->strike >= GB_NSTRIKE)
	                 ? 0 : V->strike;

	if (bar < 0 || bar >= GB_NK) { return; }
	if (src < 0 || src >= GB_NSRC) { src = GB_SRC_KEYS; }
	/*  THE STRIKE DOES NOT SETTLE. Settling here is a safety net only
	    while every strike comes from the UI frame; the sequencer strikes from
	    the render, and a table rebuild in the audio interrupt is exactly the
	    overrun the budget exists to prevent. pool_settle() is the UI frame's
	    job - app_frame() calls it immediately after input(), so a knob change
	    is rebuilt within the same frame it was made in. A strike that lands in
	    the microseconds between the two uses the previous cast, which is the
	    rule that a change lands on the next strike.  */
	v = t_live;
	STRIKE_N++;
	/*  the block's own strike count, spent against the budget in
	    place() and cleared when the block ends  */
	strikes_blk++;

	/*  HUMAN: one draw a strike for the level, one for the ring and one for
	    the pitch, so two strikes of the same force differ. It is the playing
	    and not the instrument - the tables are untouched.  */
	if (K_HUMAN > 0) {
		gbreal u0 = uni(STRIKE_N, bar, 0, 7);
		gbreal u1 = uni(STRIKE_N, bar, 1, 7);
		gbreal u2 = uni(STRIKE_N, bar, 2, 7);
		lvar = pow(GBK(10.0), (u0 * GBK(2.0) - GBK(1.0)) * P_HLEVDB
		                      * K_HUMAN / GBK(20.0));
		dvar = GBK(1.0) + (u1 * GBK(2.0) - GBK(1.0)) * P_HDEC * K_HUMAN;
		pvar = pow(GBK(2.0), (u2 * GBK(2.0) - GBK(1.0)) * P_HCENTS
		                     * K_HUMAN / GBK(1200.0));
	}

	/*  THE VOICE'S OWN ORDER, not loudest first: the overtones are
	    listed in order of IMPORTANCE, so that when the budget thins a note to
	    two overtones the voice is still recognisably itself.

	    Loudest-first is the right rule only while every voice is the same
	    shape of roll-off. A bell thinned to its two loudest partials loses the
	    tierce that makes it a bell, because the quint below it is louder. The
	    voice says which ones matter and the table is generated with the note
	    always first, so a thinned note never loses its fundamental. It also
	    needs no insertion sort - a table read costs nothing and cannot be got
	    wrong under load.

	    AND THE STRIKE SHAPES THE LEVELS. S_LPOW is an exponent on the linear
	    level, so the note (level exactly 1) is untouched whatever the strike.  */
	/*  a block that has just overrun gets the next strikes PLAIN -
	    the note and no overtones - until the load comes back down.  */
	if (LOAD_PCT > GB_SHED_LOAD) { n_timeshed++; }
	/*  ONLY THE VOICE'S OWN PARTIALS, and not GB_NPMAX of them. ord[]
	    is sized GB_NPMAX for every voice, so a loop to GB_NPMAX reads the
	    unused tail: padded with ZEROS - and 0 is the fundamental - a
	    four-partial voice strikes its own note five times, in phase, in one
	    sample, which measures +14 dB (exactly 9 - np) and spends eight slots
	    to sound four partials. The padding is 255 as well, so the guard below
	    would catch it either way; this is the test that says what was meant.
	 */
	for (i = 0; i < V->np && i < GB_NPMAX; i++) {
		int slot = (int)V->ord[i];
		gbreal lv;
		if (slot >= GB_NPMAX || slot >= K_NP) { continue; }
		if (slot > 0 && LOAD_PCT > GB_SHED_LOAD) { continue; }
		lv = t_level[v][bar][slot];
		if (lv <= 0) { continue; }
		/*  the pow() is taken in roll_bar(). The GUARD still reads
		    t_level, so a slot the voice does not use is skipped on the level
		    itself - reading t_lvs for the guard would change which slots are
		    silent if a pow ever underflowed.  */
		if (slot > 0 && S_LPOW[st] != GBK(1.0)) { lv = t_lvs[v][bar][slot]; }
		/*  THE STRIKE'S OWN BRIGHTNESS. The same
		    shape the TILT knob has in the table build - dB per octave
		    against the partial's ratio - so a tilt applied here and a
		    tilt applied there are the same operation, and the one here
		    costs nothing until it is asked for. slot 0's ratio is 1 and
		    log(1) is 0, so the note is untouched by construction rather
		    than by a special case.  */
		if (slot > 0 && tiltdb != GBK(0.0)) {
			/*  t_logr IS log(t_ratio), taken in
			    roll_bar(). Dropped in exactly where the call was, so the
			    multiplies and divides happen in the same order on the same
			    numbers.  */
			lv *= pow(GBK(10.0),
			          tiltdb * t_logr[v][bar][slot]
			          / GBK(0.6931471805599453) / GBK(20.0));
		}
		/*  and the voice's own level trim. Gong, Celesta and Tine carry
		    exactly 1.0, and a multiply by exactly 1.0 is bit-identical, so
		    those three are their own sound and not a rescaled copy of it.
		    The other eight carry the measured ratio that puts them at
		    Celesta's level -
		    tools/level_check.py takes the measurement and then holds them
		    to it. The trim is here and not at the output, so the click
		    burst (clk_env, off amp[0] below) follows the voice down with
		    it instead of standing proud of a quietened note.  */
		amp[n] = lv * vel * lvar * V->gain;
		ord[n] = slot;
		n++;
	}
	/*  the click's burst, once for the strike and not once a partial  */
	/*  AND IT IS SCALED BY P_HEAD. P_CLICKLV is 0.8 and means "how loud,
	    against the strike" - but POOL_OUT multiplies the voice by P_HEAD
	    (0.125) FIRST and only then adds the burst, so without P_HEAD here
	    the click goes in at 0.8 x amp while the note it is accenting goes in
	    at 0.125 x amp: 6.4 times louder than the note, and at velocity 1.0
	    the whole of Tine's peak is the click.  */
	if (S_CLICK[st] && n > 0) {
		gbreal c = amp[0] * P_CLICKLV * P_HEAD;
		if (c > clk_env) { clk_env = c; }
	}

	/*  THE PAN IS ONE PAIR OF GAINS FOR THE WHOLE STRIKE. b_pan[bar]
	    and K_WIDTH do not change inside this loop, so worked out per partial
	    it would call cos() and sin() eight times on the same argument - and a
	    ninth and tenth time by the pickup below, on the same argument again.
	    Once, here, and both read it. Bit-exact: the same expression on the
	    same two numbers.  */
	{
		gbreal p_ = GBK(0.5) + (b_pan[bar] - GBK(0.5)) * K_WIDTH;
		s_gl = cos(p_ * M_PI / GBK(2.0));
		s_gr = sin(p_ * M_PI / GBK(2.0));
	}

	for (i = 0; i < n; i++) {
		int slot = ord[i], s;
		gbreal f, dt;
		/*  the fold first, so that a partial over Nyquist does not take a
		    slot and then not use it - which would spend the budget on
		    silence at the top of the board  */
		f = b_hz[bar] * fmul * pvar * t_ratio[v][bar][slot];
		if (f >= GB_SR * GBK(0.5)) { continue; }
		/*  EVERY OVERTONE COSTS ONE. With no two-tone waves there is no
		    cost_of() and the budget is partials - 80 cost units is 80
		    partials whatever is playing, where a two-tone wave would make it
		    40.  */
		s = place(bar, src, amp[i], slot == 0, 1);
		if (s < 0) { continue; }               /* and every quieter one too */
		dt = t_decay[v][bar][slot] * dvar;
		/*  AND THE STRIKE'S OWN RING. t_decay is in SECONDS - see
		    dmul below, which is exp(-ln1000 / (dt * SR)) - so this scales
		    the decay time itself and not a per-sample coefficient. A
		    multiply on the coefficient would have been catastrophic: 0.9
		    of a number like 0.99999 is a note that lasts microseconds.  */
		if (ring != GBK(1.0)) {
			dt *= ring < GBK(0.0) ? GBK(0.0) : (ring > GBK(1.0)
			                                    ? GBK(1.0) : ring);
			if (dt < P_FLOOR) { dt = P_FLOOR; }
		}
		/*  ref/gb_ref.c's OWN PAN LAW, cos and sin of a quarter turn -
		    constant power, so WIDTH 0 is the same loudness as WIDTH 1, and
		    the keys stay the pan markers: every overtone of a gong sits at
		    its key's position, rather than being spread apart in stereo.
		    b_pan is the 0.08-to-0.92 span pan_of() uses, so the outermost key
		    is not hard against the edge.  */
		pool[s].ph = 0;
		pool[s].inc = (uint32_t)(f / GB_SR * GBK(4294967296.0));
		pool[s].amp = amp[i];
		/*  the table when it can be, the call when it
		    cannot. HUMAN's dvar and the accent's ring both scale t_decay
		    here, at the strike, so neither can be baked in; at exactly 1.0
		    the multiply above left dt as t_decay's own value and the table
		    holds exp() of precisely that.  */
		pool[s].dmul = (dvar == GBK(1.0) && ring == GBK(1.0))
		                 ? t_dmul[v][bar][slot]
		                 : exp(-P_LN1000 / (dt * GB_SR));
		/*  the strike's own fade-in, and its delay.
		    atk starts NEGATIVE by exactly the delay's worth of ramp, so the
		    slot is silent until it reaches 0 and then fades in - see the
		    clamp in POOL_SLOT. No field, no RAM, sample-accurate.  */
		{
			gbreal ams = (slot == 0) ? S_ATK0[st]
			                         : S_ATKB[st] + S_ATKK[st] * (gbreal)slot;
			gbreal dms = (slot == 0) ? GBK(0.0) : S_DLYK[st] * (gbreal)slot;
			if (ams < P_ATKMS) { ams = P_ATKMS; }
			pool[s].aramp = GBK(1000.0) / (ams * GB_SR);
			pool[s].atk = -(dms * GBK(0.001) * GB_SR) * pool[s].aramp;
		}
		pool[s].gl = s_gl;
		pool[s].gr = s_gr;
		pool[s].bar = (int16_t)bar;
		pool[s].src = (int8_t)src;
		/*  one table now, and it is the shaped one. The pair's phase, its
		    increment and the quarter-turn attack fix went with the two-tone
		    waves.  */
		pool[s].wave = (int16_t)GB_TAB_PLAY;
		pool[s].gen = STRIKE_N;
	}

	/*  THE PICKUP IS PER BAR, which is the one per-gong job in this
	    engine. It has to be per bar: the shaper is not linear, so one shaper
	    over the whole mix is not sixteen tines through sixteen pickups - it
	    would ring-modulate one gong against another. A real Rhodes has a
	    pickup a tine.

	    Latched here, like gb_ref.c's, off this strike's own force and its
	    HUMAN level draw - the same draw, so a hit that rolls louder also
	    barks harder. The drive is a gain INTO the shaper and comes all the way
	    back out after it, so a soft strike passes at unity and a hard one is
	    compressed by the curve, which is why picking a voice is not also a
	    volume control. The DC blocker's two states are left alone on purpose:
	    a strike pings the pickup, it does not reset it.

	    The bar's pan is latched with it because every overtone of a gong sits
	    at its key's position, so a bar has ONE pair of pan gains and the
	    pickup's output needs them once instead of per slot.  */
	if (V_PICK[K_VOICE]) {
		gbreal tdrv = vel * lvar;
		gbreal tpi = V_PIN[K_VOICE];
		gbreal tpg = GBK(1.0) + V_PDRV[K_VOICE] * tdrv;
		pk_pre[bar] = tpi * tpg;
		pk_post[bar] = GBK(1.0) / (tpi * tpg);
		pk_asym[bar] = V_PASY[K_VOICE] * tdrv;
		/*  the same pair the partials got, worked out once at the top of
		    this function. It is the identical expression on the identical
		    numbers, so these are the identical bits.  */
		pk_gl[bar] = s_gl;
		pk_gr[bar] = s_gr;
	}
}

/*  the gate. A block that already holds a strike takes no more.  */
void pool_strike_acc(int bar, gbreal vel, gbreal fmul, int src,
                     gbreal tiltdb, gbreal ring)
{
	if (strikes_blk > 0) {
		if (sq_n >= GB_SQ_N) {
			/*  THE ONE CASE WHERE SOMETHING IS LOST, and it is counted
			    rather than hidden: twenty-four strikes waiting is a
			    seventy-millisecond queue, which is no longer a flam, so
			    refusing is the lesser fault. pool_budget.py fails if this
			    ever moves in the busy case.  */
			n_qlost++;
			return;
		}
		{
			int w = (sq_head + sq_n) % GB_SQ_N;
			sq[w].bar = bar;  sq[w].src = src;  sq[w].age = 0;
			sq[w].vel = vel;  sq[w].fmul = fmul;
			sq[w].tiltdb = tiltdb;  sq[w].ring = ring;
			sq_n++;
			n_queued++;
		}
		return;
	}
	strike_now(bar, vel, fmul, src, tiltdb, ring);
}

/*  and the drain, one a block, called at the top of pool_render()
    so the partials it places are rendered in the block that takes it.  */
static void sq_drain(void)
{
	int i;
	for (i = 0; i < sq_n; i++) { sq[(sq_head + i) % GB_SQ_N].age++; }
	if (sq_n == 0 || strikes_blk > 0) { return; }
	{
		SQEnt *e = &sq[sq_head];
		if (e->age > q_maxwait) { q_maxwait = e->age; }
		sq_head = (sq_head + 1) % GB_SQ_N;
		sq_n--;
		strike_now(e->bar, e->vel, e->fmul, e->src, e->tiltdb, e->ring);
	}
}

/*  WHICH SLOTS ARE SOUNDING, found once a block instead of once a sample.
    A free slot still costs a load, a compare and a branch, and at 96 slots and
    44,117 samples a second that is four million of them whether or not
    anything is ringing - on the chip, several per cent of the audio budget
    spent on silence. They are in the pool and not on the stack because this
    runs in the audio interrupt.

    TWO LISTS AND NOT ONE, and the reason is cost rather than tidiness. A
    pair wave needs a second table read and a plain one does not, so with one
    list every slot would pay a load, a compare and a branch per SAMPLE to
    find out which it is - 96 slots at 44,117 a second is about 5 % of the
    chip for a question whose answer almost never differs inside a block. Two
    lists ask it once, at the top, and each inner loop is then straight.

    WHAT THAT COSTS, said plainly: the partials are summed plain-first rather
    than in slot order, so a pool holding BOTH kinds at once adds them in a
    different order and the last bits of the output move. While the wave is
    one wave - which it is, except for the moment after it is changed with
    something still ringing - the plain list is the whole pool in ascending
    order and the output is bit-identical to summing in slot order.
    tools/pool_live.py renders the pair and compares the bytes.  */
static GB_POOL int live[GB_POOL_N];      /* plain slots, ascending  */
static GB_POOL int lbar[GB_NK];          /* and the bars sounding, for the pickup */

/*  ONE SLOT, ONE SAMPLE - as a macro, because it has to appear four times
    over (plain and pair, each going straight out or through a pickup) and a
    call in the audio interrupt would cost the call. PAIR is a literal 0 or 1
    at every use, so the compiler removes the branch rather than taking it
    four million times a second. gb_ref.c keeps its own copies in step the
    same way.  */
#define POOL_SLOT(q, s)                                                      \
	do {                                                                       \
		uint32_t idx_;                                                           \
		gbreal fr_;                                                              \
		(q)->ph += (q)->inc;                                                     \
		idx_ = (q)->ph >> (32 - GB_WLOG2);                                       \
		fr_ = (gbreal)(((q)->ph << GB_WLOG2) >> 8)                               \
		      * GBK(5.9604644775390625e-8);                                      \
		(s) = wavetab[(q)->wave][idx_]                                           \
		      + (wavetab[(q)->wave][idx_ + 1] - wavetab[(q)->wave][idx_]) * fr_; \
		/*  the fade-in CLAMPS AT ZERO, and that is what
		    buys the staggered strike a per-slot delay for no RAM and no extra
		    field. A slot whose atk starts NEGATIVE is silent until the ramp
		    reaches 0 and then fades in as any other does, sample-accurate.
		    Without the clamp a negative atk would play the partial upside
		    down instead of not at all. The compare is inside the branch that
		    only runs while the attack is still going.  */                      \
		if ((q)->atk < GBK(1.0)) {                                               \
			(q)->atk += (q)->aramp;                                               \
			if ((q)->atk > GBK(1.0)) { (q)->atk = GBK(1.0); }                     \
			(s) *= (q)->atk > GBK(0.0) ? (q)->atk : GBK(0.0);                     \
		}                                                                        \
		(s) *= (q)->amp;                                                         \
		(q)->amp *= (q)->dmul;                                                   \
		if ((q)->amp < P_DEADF) { (q)->amp = 0; (q)->bar = -1; }                 \
	} while (0)

/*  THE OUTPUT TAIL, as a macro for the same reason as POOL_SLOT: both render
    paths end this way and they must not be able to drift apart. The limiter
    comes BEFORE the master and before tanh, because it is there to keep the
    mix out of tanh's knee - putting it after would be the ceiling that
    already exists.  */
#define POOL_OUT(l, r, j)                                                    \
	do {                                                                       \
		gbreal al_, ar_, pk_, wt_ = GBK(1.0);                                    \
		(l) *= P_HEAD;                                                           \
		(r) *= P_HEAD;                                                           \
		/*  THE REVERB, summed into the mix BEFORE P_HEAD and
		    before the limiter. The limiter is a gain that gives way, not a
		    ceiling; after it the reverb would be the part that distorts,
		    straight into tanh's knee, and the breakup would land on the tail
		    - the quietest, most exposed part of the sound. Before it, the
		    reverb ducks with everything else, which is what makes a reverb
		    sound like a room the instrument is in.
		    THE SEND IS MONO AND THE RETURN IS A FIXED STEREO PAIR, outside
		    WIDTH entirely: WIDTH is a pan law on the dry voices, and at
		    WIDTH 0 the reverb is the only stereo the instrument has.  */    \
		if (rev_running()) {                                                     \
			/*  TWO GAINS, AND THE SEND IS TAKEN FIRST. rm_ is the
			    wet and rd_ the dry, an equal-power pair from the one knob -
			    see the note at K_MIXD in gb_rev.c. The send into the tank is
			    the dry BEFORE rd_ is applied, which is the whole reason the
			    scaling is at the bottom of this block and not at the top: at
			    MIX 100 the dry gain is 0, and feeding the tank the scaled dry
			    would feed it silence and there would be no wet either.  */  \
			gbreal rl_, rr_, rm_ = rev_mix(), rd_;                                \
			rev_run(((l) + (r)) * GBK(0.5), &rl_, &rr_);                          \
			rd_ = rev_dry_gain();   /* AFTER rev_run: it steps the fade */         \
			/*  A FIXED 12-BIT STAGE ON THE REVERB, AMS style - and it is
			    HOST-ONLY, fenced out of the device build entirely, because it
			    is for renders and must not change the unit. GB_POOL_EMBED is
			    defined only when firmware/pool/pool_dev.c builds this file,
			    so the firmware cannot contain this code at all - not a flag
			    it happens not to set, which is a different and weaker thing.

			    WHAT IT IS: the RMX16's converters were 12-bit, and the
			    character people mean by "AMS" is the quantisation grit that
			    puts on a decaying tail. So it is the WET only - the dry
			    never passes through it - rounded to a FIXED grid of
			    1/2048 against a full scale of 1.0, not an auto-gained one:
			    a fixed stage gets quieter in bits as the tail decays, which
			    is the whole sound.  */                                        \
			if (REV12) {                                                          \
				rl_ = (gbreal)((int32_t)(rl_ * GBK(2048.0)                        \
				      + (rl_ < 0 ? GBK(-0.5) : GBK(0.5)))) * GBK(1.0 / 2048.0);   \
				rr_ = (gbreal)((int32_t)(rr_ * GBK(2048.0)                        \
				      + (rr_ < 0 ? GBK(-0.5) : GBK(0.5)))) * GBK(1.0 / 2048.0);   \
			}                                                                     \
			(l) = (l) * rd_ + rl_ * rm_;                                          \
			(r) = (r) * rd_ + rr_ * rm_;                                          \
		}                                                                        \
		/*  the click's burst, if one is running: filtered noise straight into
		    the mix, before the limiter so that a click cannot push the
		    programme into tanh's knee  */                                       \
		if (clk_env > GBK(0.0)) {                                                \
			gbreal cx_;                                                           \
			clk_rnd = clk_rnd * 1664525u + 1013904223u;                           \
			cx_ = (gbreal)(clk_rnd >> 8) * GBK(1.0 / 8388608.0) - GBK(1.0);       \
			clk_y += P_CLICKRO * (cx_ - clk_y);                                   \
			(l) += clk_y * clk_env;                                               \
			(r) += clk_y * clk_env;                                               \
			clk_env *= clk_dmul;                                                  \
			if (clk_env < GBK(0.0001)) { clk_env = GBK(0.0); }                    \
		}                                                                        \
		al_ = (l) < 0 ? -(l) : (l);                                              \
		ar_ = (r) < 0 ? -(r) : (r);                                              \
		pk_ = al_ > ar_ ? al_ : ar_;                                             \
		if (pk_ > out_pk) { out_pk = pk_; }                                      \
		if (pk_ * lim_g > P_LIMT) { wt_ = P_LIMT / pk_; n_limits++; }            \
		lim_g += (wt_ - lim_g) * (wt_ < lim_g ? lim_atk : lim_rel);              \
		(l) *= lim_g;                                                            \
		(r) *= lim_g;                                                            \
		/*  the player's volume is OUTSIDE tanh, so turning it down can never
		    be the thing that keeps the mix clean - that is the headroom's job  */ \
		lr[(j) * 2] = (int32_t)(tanh(l) * m * GBK(8388607.0));                   \
		lr[(j) * 2 + 1] = (int32_t)(tanh(r) * m * GBK(8388607.0));               \
	} while (0)

/*  the plain road: every sounding slot straight into the stereo sum, which is
    what Gong and Celesta take  */
static void render_plain(int32_t *lr, unsigned n, gbreal m, int nlive)
{
	unsigned j;
	int i;
	for (j = 0; j < n; j++) {
		gbreal l = 0, r = 0;
		for (i = 0; i < nlive; i++) {
			Part *q = &pool[live[i]];
			gbreal s;
			if (q->amp <= 0) { continue; }
			POOL_SLOT(q, s);
			l += s * q->gl;
			r += s * q->gr;
		}

		POOL_OUT(l, r, j);
	}
}

/*  and the Tine's road: each BAR summed on its own, through its own pickup,
    and only then panned and added up. The sub-sums are what make it a pickup
    a tine rather than one shaper over the band.

    It is not as dear as it looks. A slot costs ONE add here instead of two
    multiplies and two adds, because the pan has moved off the slot and onto
    the bar - so eight partials of one gong get cheaper, and what is spent is
    the shaper, once per SOUNDING bar per sample rather than per slot. Only
    bars that are actually ringing are in lbar.  */
static void render_pickup(int32_t *lr, unsigned n, gbreal m,
                          int nlive, int nbar)
{
	unsigned j;
	int i;
	for (j = 0; j < n; j++) {
		gbreal l = 0, r = 0;
		for (i = 0; i < nbar; i++) { pk_sum[lbar[i]] = 0; }
		/*  THE BAR IS READ BEFORE POOL_SLOT, not after, and it is a memory
		    fault and not a tidy-up. POOL_SLOT retires a partial that has
		    fallen under the dead floor by setting amp = 0 AND bar = -1, so
		    `pk_sum[q->bar] += s` on the line after it indexes pk_sum[-1] on
		    every partial that dies. That is one strike of the TINE - the only
		    voice with a pickup - left to fade; the Gong and the Celesta never
		    reach this function at all, which is why it takes a full check run
		    to find: the host build goes down with SIGBUS and the sanitizer
		    names the line.
		    A STOLEN slot is the second way in: free_cost() sets bar = -1 and
		    leaves amp alone on purpose, so the partial fades instead of
		    clicking, and it is still in the live list while it does.  */
		for (i = 0; i < nlive; i++) {
			Part *q = &pool[live[i]];
			int b = q->bar;
			gbreal s;
			if (q->amp <= 0 || b < 0) { continue; }
			POOL_SLOT(q, s);
			pk_sum[b] += s;
		}

		for (i = 0; i < nbar; i++) {
			int b = lbar[i];
			gbreal txa = pk_sum[b] * pk_pre[b], txb, tsh, tdy;
			if (txa > TP_CLIP)  { txa = TP_CLIP; }
			if (txa < -TP_CLIP) { txa = -TP_CLIP; }
			txb = txa * txa;
			tsh = txa - txb * txa / TP_CUBE + pk_asym[b] * txb;
			tdy = tsh - pk_dc1[b] + TP_DCR * pk_dc2[b];
			pk_dc1[b] = tsh;
			pk_dc2[b] = tdy;
			tdy *= pk_post[b];
			l += tdy * pk_gl[b];
			r += tdy * pk_gr[b];
		}
		POOL_OUT(l, r, j);
	}
}

void pool_render(int32_t *lr, unsigned n, unsigned master_q12)
{
	gbreal m = (gbreal)master_q12 / GBK(4096.0);
	/*  the block takes one waiting strike, BEFORE the live list is
	    built, so its partials sound in this block and not the next.  */
	sq_drain();
	/*  ONE LIST NOW. There were two, because a two-tone partial
	    had to be rendered down a path of its own; the two-tone waves are
	    gone and so is the second list.  */
	int nlive = 0, nbar = 0;
	int i;
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].amp > 0) { live[nlive++] = i; }
	}
	if (!V_PICK[K_VOICE]) {
		render_plain(lr, n, m, nlive);
		strikes_blk = 0;            /* the block is over */
		return;
	}
	/*  which bars are sounding, in bar order, so the pickup's loop is over
	    the gongs that exist and not over all sixteen  */
	for (i = 0; i < GB_NK; i++) { pk_sum[i] = GBK(-1.0); }
	/*  and a stolen slot is in the live list with bar = -1 while it fades,
	    so these two need the same guard  */
	for (i = 0; i < nlive; i++) {
		if (pool[live[i]].bar >= 0) { pk_sum[pool[live[i]].bar] = 0; }
	}
	for (i = 0; i < GB_NK; i++) {
		if (pk_sum[i] >= 0) { lbar[nbar++] = i; }
	}
	render_pickup(lr, n, m, nlive, nbar);
	strikes_blk = 0;                /* the block is over */
}

/* ---- the handles ------------------------------------------------------ */

void pool_set_bar(int bar, int pitch_index, gbreal hz, gbreal pan)
{
	if (bar < 0 || bar >= GB_NK) { return; }
	b_index[bar] = pitch_index;
	b_hz[bar] = hz;
	b_pan[bar] = pan;
	dirty = 1;
}

/*  THE BOARD: the sixteen bars' pitches, and the one piece of the layer above
 *  that the device and the host must not compute differently.
 *
 *  The engine itself has no tuning, layout or root maths - pool_set_bar() is
 *  handed a pitch index, a frequency and a pan. This is the layer above it,
 *  and it lives here rather than in the firmware so that the renders listened
 *  to on the Mac and the notes the unit plays come out of ONE copy of the
 *  sums. The sequencer and hocket sit beside it and call pool_strike(),
 *  exactly as the panel does.
 *
 *  THE TUNINGS AND THE LAYOUTS ARE HERE AND NOT IN ref/gb_ref.c, which has
 *  the same tables and the same rules: both end in the three numbers a bar is
 *  given, which is why the engine below never has to know about either.
 *
 *  A2, MIDI 45, is the Max patch's own ROOT, and the pan span is pan_of()'s
 *  0.08 to 0.92, so the outermost gong is not hard against the edge.
 */

/*  THE ELEVEN TUNINGS, as cents above the root. The comment on each is the
    row it is in the Max patch's own TUNINGS list, because that index is what
    a preset holds and the two must not disagree: the full app's TUNING_IX is
    {0,1,2,3,6,19,17,20,16,13,7} and this is those rows. The Indian sets are
    in just intonation at the standard shruti ratios. Bhimpalasi is not among
    them - it is Just minor pentatonic to within four tenths of a cent, which
    would make it a second copy of key 1's shape, so Natural minor has that
    key.  */
#define GB_NTUNMAX 7
static const int TUN_N[GB_NTUNING] = {
	5, 5, 5, 5, 5, 7, 7, 7, 7, 7, 5, 7, 7, 5, 5, 7, 7, 7, 6, 7, 7, 5, 5, 7,
	7, 7, 5, 5, 7, 7, 5, 7, 7, 5, 5, 5, 5, 7, 7, 5, 5, 5, 5, 5, 7, 7, 7, 5,
	5, 5, 7, 7, 7, 7, 5, 5
};
static const gbreal TUN_C[GB_NTUNING][GB_NTUNMAX] = {
	{ 0, 300, 500, 700, 1000 },                                  /*  0 Minor pent.   1.15 row 0 */
	{ 0, 200, 400, 700, 900 },                                   /*  1 Major pent.   1.15 row 1 */
	{ 0, 200, 500, 700, 900 },                                   /*  2 Yo            1.15 row 2 */
	{ 0, 200, 300, 700, 800 },                                   /*  3 Hirajoshi     1.15 row 3 */
	{ 0, 100, 500, 700, 1000 },                                  /*  4 In-sen        1.15 row 6 */
	{ 0, GBK(203.91), GBK(386.31), GBK(590.22), GBK(701.96), GBK(884.36), GBK(1088.27) },
	                             /*  5 Yaman         1.15 row 19 */
	{ 0, GBK(203.91), GBK(315.64), GBK(498.04), GBK(701.96), GBK(884.36), GBK(1017.6) },
	                             /*  6 Kafi          1.15 row 17 */
	{ 0, GBK(111.73), GBK(315.64), GBK(498.04), GBK(701.96), GBK(813.69), GBK(1017.6) },
	                             /*  7 Bhairavi      1.15 row 20 */
	{ 0, GBK(111.73), GBK(386.31), GBK(498.04), GBK(701.96), GBK(813.69), GBK(1088.27) },
	                             /*  8 Bhairav       1.15 row 16 */
	{ 0, 200, 300, 500, 700, 800, 1000 },                        /*  9 Nat. minor    1.15 row 13 */
	{ 0, 100, 500, 600, 1000 },                                  /* 10 Iwato         1.15 row 7 */
	{ 0, 200, 400, 500, 700, 900, 1100 },                        /* 11 Major         1.15 row 12 */
	{ 0, 200, 300, 500, 700, 900, 1000 },                        /* 12 Dorian        1.15 row 14 */
	{ 0, 316, 498, 702, 1018 },                                  /* 13 Just min.p.   1.15 row 8 */
	{ 0, 204, 386, 702, 884 },                                   /* 14 Just maj.p.   1.15 row 9 */
	{ 0, 200, 300, 500, 700, 900, 1100 },                        /* 15 Mel. minor    */
	{ 0, 200, 400, 600, 700, 900, 1000 },                        /* 16 Lydian dom.   */
	{ 0, 100, 300, 400, 600, 800, 1000 },                        /* 17 Altered       */
	{ 0, 200, 400, 600, 800, 1000 },                             /* 18 Whole tone    */
	{ 0, GBK(111.73), GBK(315.64), GBK(590.22), GBK(701.96), GBK(813.69), GBK(1088.27) },
	                             /* 19 Todi          1.15 row 21 */
	{ 0, GBK(111.73), GBK(386.31), GBK(590.22), GBK(701.96), GBK(884.36), GBK(1088.27) },
	                             /* 20 Marwa         1.15 row 22 */
	{ 0, GBK(315.64), GBK(498.04), GBK(701.96), GBK(1017.6) },   /* 21 Bhimpalasi    1.15 row 18 */
	{ 0, GBK(315.64), GBK(498.04), GBK(813.69), GBK(1017.6) },   /* 22 Malkauns      */
	{ 0, GBK(111.73), GBK(386.31), GBK(590.22), GBK(701.96), GBK(813.69), GBK(1088.27) },
	                             /* 23 Purvi         */
	{ 0, GBK(203.91), GBK(386.31), GBK(498.04), GBK(701.96), GBK(884.36), GBK(1017.6) },
	                             /* 24 Khamaj        */
	{ 0, GBK(111.73), GBK(386.31), GBK(498.04), GBK(701.96), GBK(884.36), GBK(1017.6) },
	                             /* 25 Ahir Bhairav  */
	{ 0, 300, 500, 800, 1000 },                                  /* 26 Man Gong      1.15 row 5 */
	{ 0, 200, 500, 700, 1000 },                                  /* 27 Egyptian      1.15 row 4 */
	{ 0, 208, 326, 537, 698, 883, 1048 },                        /* 28 Thai ranat     oct 1208 */
	{ 0, 165, 336, 506, 688, 859, 1037 },                        /* 29 Burmese       */
	{ 0, 200, 300, 700, 900 },                                   /* 30 Kumoi         */
	{ 0, 150, 299, 447, 614, 743, 960 },                         /* 31 Thai steel     oct 1179 */
	{ 0, 198, 362, 528, 720, 890, 1080 },                        /* 32 Thai takhe     oct 1250 */
	{ 0, 257, 494, 725, 969 },                                   /* 33 Jav.slendro    oct 1217 */
	{ 0, 120, 258, 675, 785 },                                   /* 34 Jav.pelog      oct 1206 */
	{ 0, 132, 276, 559, 785 },                                   /* 35 Selisir        oct 1209 */
	{ 0, 190, 370, 698, 828 },                                   /* 36 Pelog Peli.   */
	{ 0, 145, 283, 546, 672, 775, 1024 },                        /* 37 Tampak G.     */
	{ 0, 177, 368, 513, 711, 954, 1101 },                        /* 38 Klungkung     */
	{ 0, 388, 495, 706, 1099 },                                  /* 39 Degung        */
	{ 0, 205, 477, 736, 1005 },                                  /* 40 GW Kuta       */
	{ 0, 293, 508, 762, 1006 },                                  /* 41 GW Tabanan    */
	{ 0, 234, 505, 728, 1003 },                                  /* 42 GW tirus       oct 1230 */
	{ 0, 251, 482, 720, 990 },                                   /* 43 GW begbeg      oct 1213 */
	{ 0, 190, 388, 526, 742, 921, 1099 },                        /* 44 Dambatsoko     oct 1238 */
	{ 0, 130, 318, 488, 698, 831, 1019 },                        /* 45 Gandanga       oct 1208 */
	{ 0, 177, 370, 495, 685, 880, 1015 },                        /* 46 Mandaza       */
	{ 0, 400, 500, 700, 1100 },                                  /* 47 Bati          */
	{ 0, 100, 500, 700, 800 },                                   /* 48 Ambassel      */
	{ 0, 100, 500, 600, 900 },                                   /* 49 Anchihoye     */
	{ 0, 162, 343, 516, 684, 852, 1030 },                        /* 50 Shona mbira   */
	{ 0, 188, 375, 564, 716, 864, 1049 },                        /* 51 Njari          oct 1197 */
	{ 0, 185, 375, 526, 702, 879, 1054 },                        /* 52 Timbila       */
	{ 0, 223, 402, 537, 718, 928, 1075 },                        /* 53 Nsenga         oct 1231 */
	{ 0, 240, 480, 720, 960 },                                   /* 54 Amadinda      */
	/*  Hamsadhvani, S R G P N - degrees 1 2 3 5 7 - at the same shruti
	    ratios as every other Indian scale here: R 9/8, G 5/4, P 3/2,
	    N 15/8. It has the Indian page's slot that Bhimpalasi would take,
	    Bhimpalasi being Just min.p. to within four tenths of a cent.  */
	{ 0, GBK(203.91), GBK(386.31), GBK(701.96), GBK(1088.27) }   /* 55 Hamsadhvani   */
};
const char *const POOL_TUNINGNAMES[GB_NTUNING] = {
	"Minor pent.", "Major pent.", "Yo", "Hirajoshi", "In-sen", "Yaman",
	"Kafi", "Bhairavi", "Bhairav", "Nat. minor", "Iwato", "Major", "Dorian",
	"Just min.p.", "Just maj.p.", "Mel. minor", "Lydian dom.", "Altered",
	"Whole tone", "Todi", "Marwa", "Bhimpalasi", "Malkauns", "Purvi",
	"Khamaj", "Ahir Bhairav", "Man Gong", "Egyptian", "Thai ranat",
	"Burmese", "Kumoi", "Thai steel", "Thai takhe", "Jav.slendro",
	"Jav.pelog", "Selisir", "Pelog Peli.", "Tampak G.", "Klungkung",
	"Degung", "GW Kuta", "GW Tabanan", "GW tirus", "GW begbeg",
	"Dambatsoko", "Gandanga", "Mandaza", "Bati", "Ambassel", "Anchihoye",
	"Shona mbira", "Njari", "Timbila", "Nsenga", "Amadinda",
	"Hamsadhvani"
};

/*  RETIRED, 26 November: stored number 21, Bhimpalasi. It is still in every
    table above and pool_board() still builds it, because a record saved
    before today may hold 21 and must come back as the scale it was. What it
    is not is on a page: the map below no longer names it, so it cannot be
    chosen again, and Hamsadhvani has its key. A scale is retired this way and
    never by deleting it - deleting one would renumber everything after it and
    silently change the scale on every unit. tools/stretch_check.py holds both
    halves of that: 21 is on no page, and nothing else lost its number.  */

/*  THE SIZE OF ONE OCTAVE, in cents, one per scale. 1200 is the plain octave.
    12 of the 55 carry their own, because a real measured tuning keeps its
    stretched octave: a gamelan or an mbira that was measured at 1217 or 1238
    cents to the octave is built that way and is not quietly pulled back to
    1200. Every one of the first eleven is 1200, so a board built from one of
    them is bit-identical to one built with no stretch at all -
    tools/stretch_check.py proves both halves of that sentence.  */
static const gbreal TUN_OCT[GB_NTUNING] = {
	1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200,
	1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200,
	1200, 1200, 1200, 1200, 1208, 1200, 1200, 1179, 1250, 1217, 1206, 1209,
	1200, 1200, 1200, 1200, 1200, 1200, 1230, 1213, 1238, 1208, 1200, 1200,
	1200, 1200, 1200, 1197, 1200, 1231, 1200, 1200
};

/*  THE OCTAVE UNDER TEST. Where every scale with measured data is still 1200,
    there is nothing to point a check at and "a stretched scale climbs by its
    stated amount" is an untested claim; this is a scale whose octave a check
    can set. GB_POOL_EMBED is the device build: there it is not compiled at all
    and TUNOCT() is the plain table read, so the chip carries no override, no
    branch and no extra byte of RAM.  */
#ifndef GB_POOL_EMBED
gbreal GB_TUNOCT_TEST = 0;                 /* 0: use the table */
#define TUNOCT(t) (GB_TUNOCT_TEST > 0 ? GB_TUNOCT_TEST : TUN_OCT[t])
#else
#define TUNOCT(t) TUN_OCT[t]
#endif

gbreal pool_tuning_octave(int tuning)
{
	if (tuning < 0 || tuning >= GB_NTUNING) { return GBK(1200.0); }
	return TUNOCT(tuning);
}

/*  THE FIVE PAGES, by category. The numbers are
    STORED scale numbers, never page positions, and -1 is a slot with nothing
    in it yet. The existing eleven fall across the first three categories:
    Minor pent., Major pent. and Nat. minor are the Western ones; Yaman, Kafi,
    Bhairavi and Bhairav the Indian ones; Yo, Hirajoshi, In-sen and Iwato the
    Japanese ones. Indonesian and African are empty until the data comes, and
    an empty page draws nothing and picks nothing rather than being hidden -
    so the five pages are a fixed shape a player can learn.  */
const char *const POOL_TUNPAGENAMES[GB_NTUNPAGE] = {
	"Western and jazz", "Indian", "Japan and East Asia",
	"Indonesian", "African", "Mix"
};
const signed char POOL_TUNPAGE[GB_NTUNCAT][GB_NTUNSLOT] = {
	{   0,   1,   9,  11,  12,  13,  14,  15,  16,  17,  18 },   /* Western and jazz */
	{   5,   6,   7,   8,  19,  20,  55,  22,  23,  24,  25 },   /* Indian */
	{   2,   3,   4,  10,  26,  27,  28,  29,  30,  31,  32 },   /* Japan and East Asia */
	{  33,  34,  35,  36,  37,  38,  39,  40,  41,  42,  43 },   /* Indonesian */
	{  44,  45,  46,  47,  48,  49,  50,  51,  52,  53,  54 }   /* African */
};

/*  THE MIX DEAL. Eleven scales, at least two from each of the five
    categories, the eleventh from anywhere - dealt from a seed so that the
    same seed always gives the same eleven and the panel has four bytes to
    save instead of a list.

    IT IS A PAGE MAP AND NOTHING ELSE. No scale is copied, no stored number
    moves, and the scale that is SOUNDING is not touched by a deal: a re-deal
    under a ringing gong changes nothing that can be heard.  */
static signed char MIXDEAL[GB_NTUNSLOT];

int pool_mix_at(int slot)
{
	if (slot < 0 || slot >= GB_NTUNSLOT) { return -1; }
	return MIXDEAL[slot];
}

void pool_mix_deal(uint32_t seed)
{
	int p, i, n = 0, taken[GB_NTUNING], all[GB_NTUNING], na = 0;
	for (i = 0; i < GB_NTUNING; i++) { taken[i] = 0; }
	for (i = 0; i < GB_NTUNSLOT; i++) { MIXDEAL[i] = -1; }
	/*  TWO FROM EACH CATEGORY FIRST, which is why this is a deal and
	    not eleven draws from a hat: eleven at random from 55 would leave a
	    category out about as often as not.  */
	for (p = 0; p < GB_NTUNCAT; p++) {
		int cand[GB_NTUNSLOT], nc = 0, k;
		for (i = 0; i < GB_NTUNSLOT; i++) {
			int t = POOL_TUNPAGE[p][i];
			if (t >= 0 && t < GB_NTUNING) { cand[nc++] = t; }
		}
		for (k = 0; k < 2 && nc > 0; k++) {
			uint32_t r = hash32(seed, (uint32_t)p, (uint32_t)k);
			int j = (int)(r % (uint32_t)nc);
			MIXDEAL[n++] = (signed char)cand[j];
			taken[cand[j]] = 1;
			cand[j] = cand[--nc];
		}
	}
	/*  and the eleventh from anywhere on the list that is not dealt yet  */
	for (p = 0; p < GB_NTUNCAT; p++) {
		for (i = 0; i < GB_NTUNSLOT; i++) {
			int t = POOL_TUNPAGE[p][i];
			if (t >= 0 && t < GB_NTUNING && !taken[t]) { all[na++] = t; }
		}
	}
	if (na > 0 && n < GB_NTUNSLOT) {
		uint32_t r = hash32(seed, 0x4D495855u, (uint32_t)n);
		MIXDEAL[n++] = (signed char)all[(int)(r % (uint32_t)na)];
	}
}

int pool_tuning_page_of(int tuning)
{
	int p, s;
	/*  THE CATEGORIES ONLY. A scale's home is its category; the Mix page
	    is a deal that comes and goes, and which page a scale is on must not
	    change when the Mix page is re-dealt.  */
	for (p = 0; p < GB_NTUNCAT; p++) {
		for (s = 0; s < GB_NTUNSLOT; s++) {
			if (POOL_TUNPAGE[p][s] == (signed char)tuning) { return p; }
		}
	}
	return -1;
}

/*  THE NINE LAYOUTS. Five of them are one rule with one number - step that
    many PITCHES a key, wrap at the top of the board, and if the wrap lands on
    a pitch already taken, take the next one up. For a step coprime with
    sixteen the bump never fires, so Fifths and Fourths are the plain modular
    walk; for a step that is not, the bump is what makes the walk reach all
    sixteen pitches instead of a half or a quarter of them.

    THEY COUNT KEYS, NEVER PITCHES, which is the design: each layout therefore
    makes a different shape out of the same tuning, and that is not to be
    tidied into pitch order.  */
static const int CENTRE[GB_NK] = { 14, 12, 10, 8, 6, 4, 2, 0,
                                   1, 3, 5, 7, 9, 11, 13, 15 };
/*  ELEVEN, which fills the black keys exactly. OCTAVES AND PEAK ARE APPENDED
    and not slotted in beside the walks they resemble, because a menu position
    is a number a saved record holds: Fourths must stay 4.  */
/*  FOUR MORE, APPENDED - so no saved record changes meaning, which is the
    same rule the scales and the voices live under. There is no SPLIT among
    them: low notes on the left half and high on the right is keys 0-7 on
    pitches 0-7 and keys 8-15 on pitches 8-15, which is the identity - exactly
    LADDER. Computed and compared against all ten fixed tables, not guessed.

    SIXTHS AND SEVENTHS ARE STRIDES BY THE LOGIC THE NAMES ALREADY FOLLOW.
    Fifths is stride 3 and Fourths is stride 13, and 13 is -3 mod 16: a
    fourth up IS a fifth down, so Fourths is Fifths inverted. By the same
    rule a sixth is the inversion of a third (-2 = 14) and a seventh the
    inversion of a second (-1 = 15). Both come out as permutations and
    neither duplicates anything.  */
const char *const POOL_LAYOUTNAMES[GB_NLAYOUT] = {
	"Centre", "Fifths", "Shuffle", "Ladder", "Fourths",
	"Thirds", "Zigzag", "Spiral", "Twins", "Octaves", "Peak",
	"Descend", "Sixths", "Sevenths", "Mirror"
};
/*  the stride each of the walks takes; -1 is a layout with its own rule.
    OCTAVES is a stride of five, which in a five-note tuning is exactly one
    octave a key - so the board climbs in octaves and wraps, and neighbouring
    keys are never neighbours in pitch. It is the only one of the eleven of
    which that is true.  */
static const int LAY_STRIDE[GB_NLAYOUT] = { -1, 3, -1, 1, 13, 2, 8, 4, -1,
                                            5, -1,
                                            /*  the four appended layouts  */
                                            -1, 14, 15, -1 };

static void stride_table(int *t, int step)
{
	int used[GB_NK], i, p;
	for (i = 0; i < GB_NK; i++) { used[i] = 0; }
	for (i = 0; i < GB_NK; i++) {
		p = (i * step) % GB_NK;
		while (used[p]) { p = (p + 1) % GB_NK; }
		used[p] = 1;
		t[i] = p;
	}
}

static void layout_table(int *t, int lay)
{
	int i, j, tmp;
	if (lay < 0 || lay >= GB_NLAYOUT) { lay = 0; }
	if (LAY_STRIDE[lay] > 0) { stride_table(t, LAY_STRIDE[lay]); return; }
	if (lay == 0) {                        /* Centre: the lowest in the middle */
		for (i = 0; i < GB_NK; i++) { t[i] = CENTRE[i]; }
		return;
	}
	if (lay == 8) {
		/*  Twins: eight pitches climbing, each on two neighbouring keys. The
		    one layout that is NOT a permutation, and deliberately - the pair
		    are the same bar and the same pitch, and what differs is the pan.  */
		for (i = 0; i < GB_NK; i++) { t[i] = i / 2; }
		return;
	}
	if (lay == 10) {
		/*  PEAK: Centre turned over. Centre is the bowl - the lowest gong in
		    the middle of the board, climbing outward to both edges - and this
		    is the arch, the highest in the middle and the lowest at the two
		    ends. It is Centre's own table read as its complement, so it is a
		    permutation by construction, and it answers Pair safely because no
		    key and its opposite share a pitch: tools/pool_layout.py checks
		    both rather than taking the construction on trust.  */
		for (i = 0; i < GB_NK; i++) { t[i] = GB_NK - 1 - CENTRE[i]; }
		return;
	}
	if (lay == 11) {
		/*  DESCEND: Ladder turned over - the highest gong on the leftmost
		    key, falling to the lowest on the right. Not Peak, which is an
		    arch with its highest in the MIDDLE, and not Fourths or
		    Sevenths, which are walks that wrap.  */
		for (i = 0; i < GB_NK; i++) { t[i] = GB_NK - 1 - i; }
		return;
	}
	if (lay == 14) {
		/*  MIRROR: pairs working inward - the lowest, the highest, the
		    second, the second-highest, and so on, so the two ends of the
		    board are under adjacent fingers. The converse of Centre, which
		    puts the two ends at the two edges.  */
		for (i = 0; i < GB_NK; i++) {
			t[i] = (i & 1) ? GB_NK - 1 - i / 2 : i / 2;
		}
		return;
	}
	/*  Shuffle: a permutation rolled from the alloy, so RECAST deals the
	    board again. The same Fisher-Yates and the same hash stream as
	    gb_ref.c's, so the two layers deal the same shuffle.  */
	for (i = 0; i < GB_NK; i++) { t[i] = i; }
	for (i = GB_NK - 1; i > 0; i--) {
		j = (int)((gbreal)hash32(ALLOY, 9973u, (uint32_t)i) / GBK(4294967296.0)
		          * (i + 1));
		tmp = t[i]; t[i] = t[j]; t[j] = tmp;
	}
}

/*  floor division and a non-negative remainder: C rounds both towards zero,
    which puts a step DOWN out of the bottom octave on the wrong note  */
static int fdiv(int a, int b) { int q = a / b; if (a % b < 0) { q--; } return q; }
static int fmod_(int a, int b) { int r = a % b; if (r < 0) { r += b; } return r; }

/*  ---- TRANSPOSE BY SCALE STEPS, which is what the eleven black keys on the
 *  Sequence page do to the running sequence: scale steps of the current
 *  scale, so it always stays in tune.
 *
 *  This returns the frequency RATIO for moving one bar's note by so many
 *  steps of the scale the board was last built with. It is a ratio and not a
 *  new bar, which matters for three reasons:
 *
 *    - it stays in tune by construction. The step is taken in the scale's own
 *      cents, so a transpose up two steps of a pentatonic moves by the two
 *      intervals that scale actually has, not by a fixed number of semitones.
 *    - it does not care about the LAYOUT. Shifting the bar index would, and
 *      the layouts are not all plain climbs: on Centre the bar index descends.
 *    - it runs off the end gracefully. A step past the top of the scale's
 *      octave simply goes into the next octave, exactly as the board does.
 *
 *  The caller multiplies it into the fmul it already passes pool_strike, so
 *  nothing in the pool, the re-strike rule or the budget has to know about
 *  transposing at all.  */
gbreal pool_step_mul(int bar, int steps)
{
	int n, k0, k1;
	gbreal s0, s1;
	if (steps == 0 || bar < 0 || bar >= GB_NK) { return GBK(1.0); }
	n = TUN_N[K_TUNING];
	if (n < 1) { return GBK(1.0); }
	k0 = b_index[bar];
	k1 = k0 + steps;
	/*  an index below zero is a step down out of the bottom octave, and C's
	    division and remainder both round towards zero - so it is floored by
	    hand rather than left to the compiler  */
	s0 = TUNOCT(K_TUNING) / GBK(100.0) * (gbreal)fdiv(k0, n)
	     + TUN_C[K_TUNING][fmod_(k0, n)] / GBK(100.0);
	s1 = TUNOCT(K_TUNING) / GBK(100.0) * (gbreal)fdiv(k1, n)
	     + TUN_C[K_TUNING][fmod_(k1, n)] / GBK(100.0);
	return pow(GBK(2.0), (s1 - s0) / GBK(12.0));
}

void pool_board(int root, int oct, int a432, int layout, int tuning)
{
	int map[GB_NK], b, n;
	if (tuning < 0 || tuning >= GB_NTUNING) { tuning = 0; }
	K_TUNING = tuning;
	n = TUN_N[tuning];
	layout_table(map, layout);
	for (b = 0; b < GB_NK; b++) {
		int k = map[b];
		/*  THE OCTAVE IS THE SCALE'S OWN. It was a fixed GBK(12.0) - twelve
		    semitones, 1200 cents - until 26 November; it is now whatever
		    the scale says, in cents, divided by 100 to make semitones. At
		    1200 the expression is arithmetically the fixed one, which is
		    why no existing board moves.  */
		gbreal semis = TUNOCT(tuning) / GBK(100.0) * (gbreal)(k / n)
		               + TUN_C[tuning][k % n] / GBK(100.0);
		gbreal note = (gbreal)root + GBK(12.0) * (gbreal)oct + semis;
		gbreal a = a432 ? GBK(432.0) : GBK(440.0);
		pool_set_bar(b, k, a * pow(GBK(2.0), (note - GBK(69.0)) / GBK(12.0)),
		             GBK(0.08) + GBK(0.84) * ((gbreal)b
		                                      / (gbreal)(GB_NK - 1)));
	}
}

void pool_set_decay(gbreal sec)   { K_DECAY = sec;  dirty = 1; }
void pool_set_damp(gbreal x)      { K_DAMP = x;     dirty = 1; }
/*  THE STRETCH, not an absolute scale: the voice's own ratios raised to this
    power. 1.00 is the voice exactly as 1.15 has it. The panel holds the ends
    a player can reach; this is the guard.  */
void pool_set_spacing(gbreal x)   { K_SPACE = x < GB_SP_MIN ? GB_SP_MIN
                                              : (x > GB_SP_MAX ? GB_SP_MAX : x);
                                    dirty = 1; }
/*  STRANGE IS LINEAR, because no knob turn may do nothing: it has to be
    audible from the first nudge.

    Sent to the engine CUBED - the factory 35 arriving as 0.042875 - the first
    fifteen steps of a hundred arrive as less than four thousandths and do
    nothing at all that anybody can hear; cubed, step 1 is one millionth.
    Taken as it is, and because the push is relative to the gap to an
    overtone's neighbour, step 1 moves a Celesta overtone by about five cents
    - a slow beat, not silence.  */
void pool_set_strange(gbreal e)   { K_STRX = e < 0 ? 0 : (e > 1 ? 1 : e);
                                    dirty = 1; }
/*  TILT, dB an octave, as an offset on the voice's home  */
void pool_set_tilt(gbreal t)      { K_TILT = t < GBK(-12.0) ? GBK(-12.0)
                                      : (t > GBK(12.0) ? GBK(12.0) : t);
                                    dirty = 1; }
gbreal pool_tilt(void)            { return K_TILT; }
void pool_set_alloy(uint32_t a)   { ALLOY = a;      dirty = 1; }
void pool_set_partials(int n)     { K_NP = n;       dirty = 1; }
/*  THE FOUR SHAPING KNOBS. Every one of them redraws
    the stored wave, which is work done once in the UI frame by whoever
    turned the knob and never in the audio interrupt. Playing costs exactly
    what it cost before: one table read an overtone.  */
static gbreal clamp01(gbreal x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
void pool_set_fold(gbreal x)      { K_FOLD = clamp01(x); waves_shape(); }
void pool_set_lean(gbreal x)      { K_LEAN = clamp01(x); waves_shape(); }
void pool_set_half(gbreal x)      { K_HALF = clamp01(x); waves_shape(); }
void pool_set_grit(gbreal x)      { K_GRIT = clamp01(x); waves_shape(); }
gbreal pool_fold(void)            { return K_FOLD; }
gbreal pool_lean(void)            { return K_LEAN; }
gbreal pool_half(void)            { return K_HALF; }
gbreal pool_grit(void)            { return K_GRIT; }
/*  THE VOICE owes a table rebuild - it moves every overtone's level and
    ring - so it raises the flag and pool_settle() does the work, from the UI
    frame and never from the render. A gong already ringing is untouched.  */
void pool_set_voice(int v)        { K_VOICE = (v < 0) ? 0
                                     : (v >= GB_NV ? GB_NV - 1 : v);
                                    dirty = 1; }
int  pool_voice(void)             { return K_VOICE; }
void pool_set_width(gbreal x)     { K_WIDTH = x; }
void pool_set_human(gbreal e)     { K_HUMAN = e; }
void pool_set_restack(int on)     { RESTACK = on ? 1 : 0; }

void pool_preset(int i)
{
	if (i < 0) { i = 0; }
	if (i > 2) { i = 2; }
	pool_set_voice(PRESET_V[i]);
	pool_set_spacing(PRESET[i][0]);
	pool_set_damp(PRESET[i][1]);
	pool_set_decay(PRESET[i][2]);
	pool_set_strange(PRESET[i][3]);
}

/*  WHAT IS SPENT of the budget, and the budget itself, both in plain-partial
    units: a two-tone overtone counts two. These are the numbers the screen
    shows instead of a slot count, because a slot count on its own stopped
    meaning anything when the weight came in.  */
/*  the cost is what is RINGING plus what this block's strikes cost, which is
    the whole of making the cost track block time.  */
int pool_strikes_blk(void)        { return strikes_blk; }
/*  how many strikes were held back, how many were refused because twenty-four
    were already waiting, and the longest any one waited in BLOCKS - 2.902 ms
    each.  */
long pool_queued(void)            { return n_queued; }
long pool_qlost(void)             { return n_qlost; }
long pool_qmaxwait(void)          { return q_maxwait; }
int  pool_qdepth(void)            { return sq_n; }
int pool_strike_w(void)           { return STRIKE_W; }
void pool_set_strike_w(int w)     { STRIKE_W = w < 0 ? 0 : (w > 80 ? 80 : w); }

/*  AND THE READING CHARGES WHAT THE ENGINE CHARGES. This is the number beside
    COST on the load page and on the readings line, and place() spends against
    the same sum - if the two could differ, the page would read COST 59/69
    while the engine was refusing partials at 69. They are the same
    expression, in pick_charge(), called from both.  */
int pool_cost(void)
{
	int i, c = 0;
	uint32_t bmask = 0;
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].bar >= 0 && pool[i].amp > 0) {
			c += 1;
			bmask |= 1u << (unsigned)pool[i].bar;
		}
	}
	return c + pick_charge(bmask);
}

/*  THE CAP COMES DOWN BY WHAT THE REVERB COSTS, and by nothing else. With it
    Off, rev_cost() is 0 and the budget is GB_COST exactly - the reverb's
    processing is skipped whole, not multiplied by zero, so there is nothing to
    pay for. With a program on, the overtone budget loses what that program
    takes: 7 overtones for a tank program, 3 for Echo. The figures are
    microseconds over the 26.9 us a plain overtone measured on the unit,
    rounded UP - see RV_COST in ref/gb_rev.c, which also says why the smaller
    divisor is the safe one.

    THE CAP ITSELF IS NOT TOUCHED: GB_COST is what it is.  */
/*  the panel's handles on the reverb. The program change is
    parked inside gb_rev.c and taken by the fade, so this is a plain pass
    through and the panel does not have to know about the fade at all.  */
void pool_set_rev_prog(int p)     { rev_set_prog(p); }
int  pool_rev_prog(void)          { return rev_prog(); }
void pool_set_rev_mix(gbreal x)   { rev_set_mix(x); }
void pool_set_rev_decay(gbreal x) { rev_set_decay(x); }
void pool_set_rev_pre(gbreal x)   { rev_set_predelay(x); }
void pool_set_rev_tone(gbreal x)  { rev_set_tone(x); }
gbreal pool_rev_pre_ms(void)      { return rev_predelay_ms(); }
/*  the DECAY knob as an RT60 estimate  */
/*  the plain strike, which is the accented one with no accent  */
void pool_strike(int bar, gbreal vel, gbreal fmul, int src)
{
	pool_strike_acc(bar, vel, fmul, src, GBK(0.0), GBK(1.0));
}

gbreal pool_rev_decay_s(void)  { return rev_decay_s(); }
int  pool_rev_cost(void)          { return rev_cost(); }
int  pool_rev_reps(void)          { return rev_decay_reps(); }
gbreal pool_rev_line_ms(void)     { return rev_line_ms(); }
int  pool_rev_prog_showing(void)  { return rev_prog_showing(); }

int pool_budget(void)
{
	int b = GB_COST - rev_cost();
	return b < 8 ? 8 : b;
}

/*  WHAT THE LAYER ABOVE NEEDS TO KNOW ABOUT THE BOARD, and it needs it for
    two jobs that are not the engine's: drawing the sixteen tines at their real
    pitches, and hocket's pitch modes, which answer the next NOTE rather than
    the next key.  */
int pool_pitch(int bar)
{
	if (bar < 0 || bar >= GB_NK) { return -1; }
	return b_index[bar];
}

/*  which key holds pitch index p, or -1 if the board does not reach it. On
    Twins two keys hold each pitch and the lower-numbered one is returned,
    which is the same choice gb_ref.c's own key_of_pitch makes.  */
int pool_key_of_pitch(int p)
{
	int b;
	for (b = 0; b < GB_NK; b++) {
		if (b_index[b] == p) { return b; }
	}
	return -1;
}

int pool_notes_per_octave(void) { return TUN_N[K_TUNING]; }
/*  AND WHAT A BAR SOUNDS AT, which is read-only and is here so that a check
    can say in hertz where a note landed rather than inferring it.
    tools/oct_check.py asks it which register an answer came out in.  */
gbreal pool_hz(int bar)
{
	if (bar < 0 || bar >= GB_NK) { return 0; }
	return b_hz[bar];
}
long pool_dropfund(void) { return n_dropfund; }

int pool_partials(void)
{
	int i, n = 0;
	for (i = 0; i < GB_POOL_N; i++) { if (pool[i].amp > 0) { n++; } }
	return n;
}

int pool_ringing(void)
{
	uint32_t seen[GB_POOL_N];
	int i, j, n = 0;
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].amp <= 0) { continue; }
		for (j = 0; j < n; j++) { if (seen[j] == pool[i].gen) { break; } }
		if (j == n) { seen[n++] = pool[i].gen; }
	}
	return n;
}

/*  THE BACKSTOP, for the platform's APP_OVERLOAD hook: one block took over
 *  90 % of its time, and this is called from the audio interrupt. It fades out
 *  every slot more than 36 dB under the loudest one sounding, over 4 ms, and
 *  they then die and hand themselves back as any finished partial does.
 *
 *  One pass, no sort and no new state in a slot: a slot already fading has a
 *  shorter dmul than the fade, so it is not counted twice. It sheds the FAINT
 *  TAILS rather than the newest or the oldest gongs, which is the budget's own
 *  rule and is what a listener misses least.
 */
void pool_shed(void)
{
	gbreal mx = 0, th;
	int i;
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].amp > mx) { mx = pool[i].amp; }
	}
	th = mx * P_SHEDF;
	for (i = 0; i < GB_POOL_N; i++) {
		if (pool[i].amp > 0 && pool[i].amp < th
		    && pool[i].dmul > SHED_DM) {
			pool[i].dmul = SHED_DM;
			n_sheds++;
		}
	}
}

int  pool_size(void)   { return GB_POOL_N; }
long pool_limits(void)            { return n_limits; }
/*  the worst the output has come to tanh's knee, 0 to 1  */
gbreal pool_outpeak(void)         { return out_pk; }
void pool_clear_peaks(void)       { out_pk = 0; n_limits = 0; }
long pool_sheds(void)  { return n_sheds; }
long pool_steals(void) { return n_steals; }
long pool_restacks(void) { return n_restacks; }
long pool_drops(void)  { return n_drops; }

/* ---- the host side, left out of the firmware -------------------------- */
#ifndef GB_POOL_EMBED

static void put32(FILE *f, uint32_t v)
{
	fputc(v & 255, f); fputc((v >> 8) & 255, f);
	fputc((v >> 16) & 255, f); fputc((v >> 24) & 255, f);
}
static void put16(FILE *f, uint16_t v)
{
	fputc(v & 255, f); fputc((v >> 8) & 255, f);
}

static void write_wav(const char *path, const int32_t *buf, long frames)
{
	FILE *f = fopen(path, "wb");
	long i;
	if (!f) { perror(path); return; }
	fwrite("RIFF", 1, 4, f);
	put32(f, (uint32_t)(36 + frames * 4));
	fwrite("WAVEfmt ", 1, 8, f);
	put32(f, 16);
	put16(f, 1);
	put16(f, 2);
	put32(f, (uint32_t)GB_SR);
	put32(f, (uint32_t)GB_SR * 4);
	put16(f, 4);
	put16(f, 16);
	fwrite("data", 1, 4, f);
	put32(f, (uint32_t)(frames * 4));
	for (i = 0; i < frames * 2; i++) {
		int32_t v = buf[i] >> 8;
		if (v > 32767) { v = 32767; }
		if (v < -32768) { v = -32768; }
		put16(f, (uint16_t)(int16_t)v);
	}
	fclose(f);
}

static void usage(void)
{
	int i;
	printf(
"gb_pool - Gongbox's device engine (the pool)\n"
"\n"
"  the four knobs:\n"
"    --decay s        0.1 to 8     --damp x       0 to 4\n"
"    --spacing x      the stretch, 0.2 to 2; 1 is the voice as 1.15 has it\n""    --strangex e     0 to 2, effective\n"
"  and the rest:\n"
"    --preset 0..2    Gong, Celesta, Tine (four knob positions each)\n"
"    --alloy n        --wave 0..%d   --partials 1..8\n"
"    --voice 0..2     (0 Gong, 1 Celesta, 2 Tine)\n"
"    --width x        --human e     --root midi   --octave n   --a432\n""    --layout 0..8    --tuning 0..10  (named in --waves output)\n"
"    --master x       --pool n is a BUILD switch (GB_POOL_N), not a flag\n"
"  what to do:\n"
"    --dump                 the roll's own numbers, all 16 bars, 17 digits\n"
"    --play t:bar:vel[:src[:fmul]],...\n"
"                           t in ms; strike those bars at those times. src is\n"
"                           the PLAYER - 0 the keys, 1 the sequence, 2 hocket\n"
"                           - and the re-strike rule is per player, so two\n"
"                           players on one bar keep their own slots. fmul\n"
"                           multiplies the bar's frequency (1 is the keys')\n"
"    --seconds s --out f.wav\n"
"    --cost                 the pool's own numbers at the end of the render\n"
"    --block n              frames a render call; 128 is the device, 1 is\n"
"                           sample-accurate and is what the A/B needs\n"
"    --bench n              how long a block costs with n partials ringing,\n"
"                           and how long a strike costs - the two halves of\n"
"                           'how is the count enforced without an overload\n"
"                           of its own'\n"
"    --restack 0|1          0 turns OFF the rule that a re-strike reuses its\n"
"                           own bar's slots - which is what the loud-ring\n"
"                           check, tools/stage_c.py, measures\n"
"\n"
"waves (and the Max code each one is):\n", GB_NWAVE - 1);
	for (i = 0; i < GB_NWAVE; i++) {
		printf("  the wave list is gone. The wave is a\n"
		       "  sine shaped by --fold --lean --half --grit, 0 to 1 each.\n");
		break;	}
}

int main(int argc, char **argv)
{
	int i, do_dump = 0, do_tunings = 0, do_mix = 0, do_cost = 0, root = 45,
	    oct = 0, a432 = 0, lay = 0;
	gbreal wchange_ms = GBK(-1.0);
	int wchange_w = 0;
	int tun = 0;
	/*  the audio block. The device renders 128 frames at a time, so a
	    strike lands on a 2.9 ms boundary and not on the exact sample, which
	    is one architectural difference an A/B against ref/gb_ref.c cannot
	    close. --block 1 makes a strike sample-accurate, which is what a
	    sample-for-sample comparison needs.  */
	long block = 128;
	int do_bench = 0;
	/*  1.0, because the 0.125 belongs to P_HEAD inside the render,
	    where gb_ref.c has it. Same output, and a full master here means what
	    it means on the unit.  */
	gbreal seconds = GBK(4.0), master = GBK(1.0);
	const char *out = NULL, *play = NULL;
	/*  the brightness and ring every --play note is struck with. 0 dB
	    and 1 are neutral, so a run that says nothing about them renders a
	    plain strike.  */
	gbreal acc_tilt = GBK(0.0), acc_ring = GBK(1.0);

	pool_init();
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		#define NEXT ((i + 1 < argc) ? argv[++i] : "0")
		if (!strcmp(a, "--dump")) { do_dump = 1; }
		/*  the scale tables, for tools/stretch_check.py: the names, the
		    octaves, the cents and the page map, read OUT OF THE ENGINE so
		    that the check and the thing it checks are not the same text
		    read twice.  */
		else if (!strcmp(a, "--tunings")) { do_tunings = 1; }
		else if (!strcmp(a, "--cost")) { do_cost = 1; }
		else if (!strcmp(a, "--decay")) { pool_set_decay((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--damp")) { pool_set_damp((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--spacing")) { pool_set_spacing((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--strangex")) { pool_set_strange((gbreal)atof(NEXT)); }
		/*  TILT, dB an octave, as an offset on the voice's home  */
		else if (!strcmp(a, "--tilt")) { pool_set_tilt((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--preset")) { pool_preset(atoi(NEXT)); }
		else if (!strcmp(a, "--alloy")) { pool_set_alloy((uint32_t)strtoul(NEXT, NULL, 10)); }
		else if (!strcmp(a, "--fold")) { pool_set_fold((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--lean")) { pool_set_lean((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--half")) { pool_set_half((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--grit")) { pool_set_grit((gbreal)atof(NEXT)); }
		/*  what a strike is worth in partials, 0 turns it off  */
		else if (!strcmp(a, "--strikew")) { pool_set_strike_w(atoi(NEXT)); }
		/*  the reverb. --rev takes a program NUMBER or its name,
		    so a render script can say "hall" and be read back.  */
		else if (!strcmp(a, "--rev")) {
			const char *v2 = NEXT;
			int p2, got = -1;
			for (p2 = 0; p2 < REV_NPROG; p2++) {
				const char *nm = REV_NAME[p2];
				int j2 = 0;
				while (nm[j2] && v2[j2]
				       && ((nm[j2] | 32) == (v2[j2] | 32))) { j2++; }
				if (!nm[j2] && !v2[j2]) { got = p2; }
			}
			if (got < 0) { got = atoi(v2); }
			pool_set_rev_prog(got);
		}
		else if (!strcmp(a, "--revmix")) { pool_set_rev_mix((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--revdecay")) { pool_set_rev_decay((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--revpre")) { pool_set_rev_pre((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--revtone")) { pool_set_rev_tone((gbreal)atof(NEXT)); }
		/*  the host-only 12-bit stage on the reverb's return  */
		else if (!strcmp(a, "--rev12bit")) { rev12 = 1; }
		else if (!strcmp(a, "--voice")) { pool_set_voice(atoi(NEXT)); }
		/*  --wavechange ms:w  change the wave partway through the render  */
		else if (!strcmp(a, "--wavechange")) {
			const char *v2 = NEXT, *c2 = v2;
			while (*c2 && *c2 != ':') { c2++; }
			wchange_ms = (gbreal)atof(v2);
			wchange_w = (*c2 == ':') ? atoi(c2 + 1) : 0;
		}
		else if (!strcmp(a, "--partials")) { pool_set_partials(atoi(NEXT)); }
		else if (!strcmp(a, "--width")) { pool_set_width((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--human")) { pool_set_human((gbreal)atof(NEXT)); }
		else if (!strcmp(a, "--root")) { root = atoi(NEXT); }
		else if (!strcmp(a, "--octave")) { oct = atoi(NEXT); }
		else if (!strcmp(a, "--a432")) { a432 = 1; }
		else if (!strcmp(a, "--layout")) { lay = atoi(NEXT); }
		else if (!strcmp(a, "--tuning")) { tun = atoi(NEXT); }
		/*  the octave under test, in cents, for tools/stretch_check.py.
		    Host only - see TUNOCT() above.  */
		else if (!strcmp(a, "--tunoct")) { GB_TUNOCT_TEST = (gbreal)atof(NEXT); }
		/*  deal the Mix page from this seed, so tools/stretch_check.py can
		    see what a seed gives without a panel  */
		else if (!strcmp(a, "--mixseed")) {
			pool_mix_deal((uint32_t)strtoul(NEXT, NULL, 10));
			do_mix = 1;
		}
		else if (!strcmp(a, "--master")) { master = (gbreal)atof(NEXT); }
		else if (!strcmp(a, "--seconds")) { seconds = (gbreal)atof(NEXT); }
		else if (!strcmp(a, "--restack")) { pool_set_restack(atoi(NEXT)); }
		else if (!strcmp(a, "--out")) { out = NEXT; }
		else if (!strcmp(a, "--play")) { play = NEXT; }
		/*  the strike's brightness and ring, AS THE ENGINE'S OWN TWO
		    NUMBERS and not as an accent.

		    TAKING --accw AND --accamt INSTEAD would mean calling
		    seq_accent_parts() to turn them into these, which gives
		    gb_pool.c a link-time dependency on gb_seq.c - and SEVEN CHECKS
		    BUILD gb_pool.c ON ITS OWN, so all seven go red at once with
		    "gb_pool.c did not build". The engine does not know what an
		    accent is and must not have to: it knows a tilt and a ring, and
		    tools/accent_check.py works out what the panel would ask for and
		    passes those.  */
		else if (!strcmp(a, "--acctilt")) { acc_tilt = (gbreal)atof(NEXT); }
		else if (!strcmp(a, "--accring")) { acc_ring = (gbreal)atof(NEXT); }
		else if (!strcmp(a, "--block")) { block = atol(NEXT); }
		else if (!strcmp(a, "--bench")) { do_bench = atoi(NEXT); }
		else { usage(); return a[0] == '-' ? 2 : 0; }
		#undef NEXT
	}
	pool_board(root, oct, a432, lay, tun);
	pool_settle();

	if (do_mix) {
		int sl;
		printf("# mix: slot, stored scale\n");
		for (sl = 0; sl < GB_NTUNSLOT; sl++) {
			printf("M %d %d\n", sl, pool_mix_at(sl));
		}
	}
	if (do_tunings) {
		int t, s, p;
		printf("# scales: index, notes, octave cents, name\n");
		for (t = 0; t < GB_NTUNING; t++) {
			printf("T %d %d %.17g %s\n", t, TUN_N[t],
			       (double)TUN_OCT[t], POOL_TUNINGNAMES[t]);
			printf("C %d", t);
			for (s = 0; s < TUN_N[t]; s++) {
				printf(" %.17g", (double)TUN_C[t][s]);
			}
			printf("\n");
		}
		printf("# pages: page name, then slot and stored scale (-1 empty)\n");
		for (p = 0; p < GB_NTUNPAGE; p++) {
			printf("P %d %s\n", p, POOL_TUNPAGENAMES[p]);
			/*  THE MAP HAS FIVE ROWS AND THERE ARE SIX PAGES. The sixth is
			    dealt, not stored, so reading POOL_TUNPAGE[5] would be off
			    the end of the array - which is what this loop did for about
			    a minute and what the stored-numbers check noticed.  */
			if (p >= GB_NTUNCAT) { continue; }
			for (s = 0; s < GB_NTUNSLOT; s++) {
				printf("S %d %d %d\n", p, s, (int)POOL_TUNPAGE[p][s]);
			}
		}
	}
	if (do_dump) {
		int b, s;
		/*  the BOARD first - what the tuning, the layout, the root and the
		    octave came to for each key - so that tools/pool_board.py can hold
		    all eleven tunings and all nine layouts to ref/gb_ref.c's own.  */
		printf("# gb_pool board: bar, pitch index, hz, pan\n");
		for (b = 0; b < GB_NK; b++) {
			printf("B %d %d %.17g %.17g\n", b, b_index[b],
			       (double)b_hz[b], (double)b_pan[b]);
		}
		printf("# gb_pool roll: bar, pitch index, slot, ratio, level, "
		       "ring (60 dB, s)\n");
		for (b = 0; b < GB_NK; b++) {
			for (s = 0; s < GB_NPMAX; s++) {
				printf("R %d %d %d %.17g %.17g %.17g\n",
				       b, b_index[b], s, (double)t_ratio[t_live][b][s],
				       (double)t_level[t_live][b][s],
				       (double)t_decay[t_live][b][s]);
			}
		}
	}

	/*  THE HOST SETTLES HERE, because pool_strike() no longer does: on the
	    unit that is app_frame()'s job and the render must never do it. Every
	    --decay, --voice and the rest have been parsed by now, so this is the
	    same one rebuild the first strike used to trigger.  */
	pool_settle();

	if (out || do_cost) {
		long frames = (long)(seconds * GB_SR), done = 0, maxp = 0, maxc = 0;
		long wc_at = wchange_ms < 0 ? -1
		             : (long)(wchange_ms * GB_SR / GBK(1000.0));
		int wc_done = 0;
		int32_t *buf = calloc((size_t)frames * 2, sizeof(int32_t));
		struct { long at; int bar; gbreal vel; int src; gbreal fmul; } ev[4096];
		int nev = 0, e = 0;
		if (play) {
			const char *p = play;
			while (*p && nev < 4096) {
				double t = 0, v = 1, fm = 1;
				int bar = 0, src = GB_SRC_KEYS;
				if (sscanf(p, "%lf:%d:%lf:%d:%lf", &t, &bar, &v, &src, &fm)
				    >= 2) {
					ev[nev].at = (long)(t * 0.001 * (double)GB_SR);
					ev[nev].bar = bar;
					ev[nev].vel = (gbreal)v;
					ev[nev].src = src;
					ev[nev].fmul = (gbreal)fm;
					nev++;
				}
				while (*p && *p != ',') { p++; }
				if (*p == ',') { p++; }
			}
		} else {
			ev[nev].at = 0; ev[nev].bar = 0; ev[nev].vel = GBK(1.0);
			ev[nev].src = GB_SRC_KEYS; ev[nev].fmul = GBK(1.0); nev++;
		}
		while (done < frames) {
			long n = frames - done;
			if (n > block) { n = block; }
			while (e < nev && ev[e].at < done + n) {
				pool_strike_acc(ev[e].bar, ev[e].vel, ev[e].fmul,
				                ev[e].src, acc_tilt, acc_ring);
				e++;
			}
			/*  THE WAVE CHANGING PARTWAY is the one case that would mix costs
			    in the pool, a two-tone partial costing two where a plain one
			    costs one. With no two-tone waves every partial costs one and
			    there is no mixing left to test, so the flag changes FOLD
			    partway instead - which still proves that a wave redraw
			    mid-render disturbs nothing that is already ringing.  */
			if (!wc_done && wc_at >= 0 && done >= wc_at) {
				pool_set_fold((gbreal)wchange_w * GBK(0.1));
				wc_done = 1;
			}
			pool_render(buf + done * 2, (unsigned)n,
			            (unsigned)(master * GBK(4096.0)));
			if (pool_partials() > maxp) { maxp = pool_partials(); }
			if (pool_cost() > maxc) { maxc = pool_cost(); }
			done += n;
		}
		if (out) { write_wav(out, buf, frames); }
		if (do_cost) {
			long i2, pk = 0;
			for (i2 = 0; i2 < frames * 2; i2++) {
				long v = buf[i2] < 0 ? -buf[i2] : buf[i2];
				if (v > pk) { pk = v; }
			}
			/*  outpeak AND limits, appended at the END so that
			    tools/pool_budget.py's regex and tools/clash_check.py's
			    split on "slotbytes" both still find what they look for.
			    outpeak is pool_outpeak(): the peak AFTER P_HEAD and the
			    click burst but BEFORE the limiter and tanh, so it is a
			    LINEAR measure of how loud a voice is and the one number
			    that says whether a breakup is the engine's limiter (over
			    P_LIMT = 0.85) or the speaker being handed a full-scale
			    signal. peak_dBFS above it is after tanh and saturates,
			    which is why it could not answer that on its own.  */
			printf("COST strikes %u  slots %d  budget %d  peak_cost %ld  "
			       "peak_partials %ld  restacks %ld  steals %ld  drops %ld  "
			       "dropfund %ld  peak_dBFS %.2f  slotbytes %d  "
			       "outpeak %.5f  limits %ld\n",
			       STRIKE_N, GB_POOL_N, pool_budget(), maxc, maxp,
			       pool_restacks(), pool_steals(), pool_drops(), pool_dropfund(),
			       pk > 0 ? 20.0 * log10((double)pk / 8388607.0) : -999.0,
			       /*  what one slot costs in RAM. This is how `src`
			           costing no RAM at all is a measurement rather than a
			           claim: the byte lands in the padding the three int16s
			           already leave before gen. tools/clash_check.py asserts
			           it.  */
			       (int)sizeof(Part),
			       (double)pool_outpeak(), pool_limits());
		}
		free(buf);
	}
	if (do_bench) {
		/*  THE TWO COSTS, measured and not argued.
		 *
		 *  The render is the easy one: it is a flat loop over the pool, so
		 *  the cost is the number of RINGING slots and nothing else - no
		 *  per-gong work, which is the whole point of the design.
		 *
		 *  The strike is the one worth asking about, because the work it does
		 *  must not cause an overload of its own. Two answers, and the first
		 *  is the important one: THE ROLL IS NOT AT
		 *  THE STRIKE. pool_settle() does it, once, from the UI frame, for
		 *  all sixteen bars - 240 pow()s and a sort - and a strike only
		 *  reads the tables. What a strike does cost is the budget search:
		 *  one pass over the pool a partial, so 8 x GB_POOL_N compares in
		 *  the worst case. Both are measured here against one block.  */
		int b, k;
		long reps = 2000, n;
		double t0, t1, perblock, perstrike, persettle;
		int32_t *buf = calloc(256, sizeof(int32_t));
		clock_t c0;
		/*  fill the pool to `do_bench` partials by striking enough bars with
		    a long DECAY, then time blocks  */
		pool_set_decay(GBK(8.0));
		pool_settle();
		for (b = 0; b < GB_NK && pool_partials() < do_bench; b++) {
			pool_strike(b, GBK(1.0), GBK(1.0), GB_SRC_KEYS);
		}
		n = pool_partials();
		c0 = clock();
		for (k = 0; k < reps; k++) {
			pool_render(buf, 128, 512);
		}
		t0 = (double)(clock() - c0) / CLOCKS_PER_SEC;
		perblock = t0 / (double)reps * 1e6;
		c0 = clock();
		for (k = 0; k < reps; k++) {
			pool_strike(k % GB_NK, GBK(1.0), GBK(1.0), GB_SRC_KEYS);
		}
		t1 = (double)(clock() - c0) / CLOCKS_PER_SEC;
		perstrike = t1 / (double)reps * 1e6;
		c0 = clock();
		for (k = 0; k < 200; k++) {
			pool_set_decay(GBK(2.0) + (gbreal)k * GBK(0.001));
			pool_settle();
		}
		persettle = (double)(clock() - c0) / CLOCKS_PER_SEC / 200.0 * 1e6;
		printf("BENCH partials %ld  block_us %.2f  of_a_block %.1f%%  "
		       "strike_us %.2f  settle_us %.1f\n",
		       n, perblock, 100.0 * perblock / (128.0 / 44100.0 * 1e6),
		       perstrike, persettle);
		printf("      THE MICROSECONDS ARE THE MAC'S and mean nothing for "
		       "the chip. What\n      carries is the ratios: one strike is "
		       "%.2f of a block's own render,\n      and the roll for all "
		       "sixteen bars is %.1f blocks - which is why the\n      roll "
		       "is not at the strike and never in the render.\n",
		       perstrike / perblock, persettle / perblock);
		free(buf);
	}
	if (!do_dump && !do_tunings && !do_mix && !out && !do_cost && !do_bench) { usage(); }
	return 0;
}

#endif
