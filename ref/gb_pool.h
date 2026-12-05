/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  THE POOL - Gongbox's device engine, as the firmware sees it.
 *
 *  A gong is only its overtones. At the strike, each overtone gets a pitch, a
 *  loudness, a fade speed and a left-to-right position; after that the chip
 *  only keeps overtones ringing and adds them up. NOTHING RUNS PER GONG.
 *
 *  So there are no voices in here. There is ONE FLAT POOL of partial slots
 *  for the whole unit, a fixed count, and a strike puts its partials into it
 *  by loudness: the quietest overtone anywhere gives way to a new strike, and
 *  a new strike always gets its fundamental. A strike in a busy moment
 *  arrives with fewer overtones and that is the design, not a failure.
 *
 *  WHAT THIS ENGINE DOES NOT HAVE, each one decided rather than dropped:
 *    - no gate filter, and no CUTOFF or KEYTRACK with it. Nothing in the
 *      voices or the factory sound used it.
 *    - no voice models. The four knobs replace them: DECAY, DAMP, SPACING and
 *      STRANGE, with TILT fixed at -1. A preset is four knob positions.
 *    - no waves that beat. Two-sine, One rate and + centre are out, so no
 *      partial reads a second table and the SHIMMER switch and SHIMMER DEPTH
 *      are gone with them.
 *    - no SPACE, no band, no arp, no drums. The device is the keys, a step
 *      sequencer and hocket; the sequencer and hocket sit ABOVE this file and
 *      only call pool_strike().
 *    - no tuning, layout or root maths. The layer above hands each bar a
 *      pitch index, a frequency and a pan, which is all the engine needs; the
 *      eleven tunings and nine layouts stay where they already are.
 *
 *  The two rules are the same two the formula-driven engine kept: a
 *  setter writes a parameter and nothing else, so a change lands on the next
 *  strike and never on a gong already ringing; and the setters that owe a
 *  table rebuild only raise a flag, which pool_settle() clears from the UI
 *  frame and never from the render.
 */
#pragma once
#include <stdint.h>
#include "gb_real.h"

/*  Sizes. GB_POOL_N is the overtone budget - one overtone budget for the
    whole unit", any number, odd numbers included. 96 is a starting figure
    from the 12 Nov readings (about 1 % of the chip an overtone, under an
    85 % ceiling); it is a build switch because the number comes off the unit
    and not off the Mac.  */
#ifndef GB_POOL_N
#define GB_POOL_N 80
#endif
/*  THE BUDGET, in plain-partial units, and a two-tone overtone spends TWO.
    See cost_of() and place() in gb_pool.c for why the weight is 2 and why at
    most two partials give way at once.

    80 CAME OFF THE UNIT. It reported BLK 2894 us of 2902 - 99.7 per cent - at
    PART PK 51 on One rate with DAMP 0 and DECAY 7.4 s and the sequence and
    hocket running; and 19 us with nothing sounding at all. Fifty-one two-tone
    partials is 102 cost units, so a unit is (2894 - 19) / 102 = 28.2 us of a
    block. For the worst case to stay under about 80 per cent of a block -
    2322 us, or 2303 us once the 19 us floor is taken off - the budget can be
    2303 / 28.2 = 81.7 units. 80 is the round number under that, and it lands
    the worst case at 19 + 80 x 28.2 = 2275 us, 78.4 per cent.

    In partials that is 80 on a plain wave and FORTY on One rate or Two-sine.
    GB_POOL_N is 80 to match, because 80 cost units can never fill more than
    80 slots: the cheapest partial costs one.  */
/*  AND IT IS SEVENTY-FOUR, NOT EIGHTY. Both corrections came off the unit.
 *
 *  EIGHTY DOES NOT FIT. A block is 2902 us, the floor is 72.1 and one ringing
 *  partial is 36.979 - so EIGHTY ringing partials are 2958 us before the
 *  floor, 3030 with it, and 3219 with Hall: 110.9 % of a block, with no
 *  strike in it at all. Seventy-six is what fits with the reverb off,
 *  (2902 - 72.1) / 36.979 being 76.5. With Hall taking its 7 off the top the
 *  cap is 69 against the 71 that fit, so the reverb's charge is slightly
 *  conservative, which is the direction it should err in.
 *
 *  AND SEVENTY-SIX IS STILL TOO HIGH, because it is worked out from windows
 *  with NO STRIKE IN THEM - ringing partials and the floor, and nothing else.
 *  The busy case has more than that in it: strikes, the sequencer, both
 *  hockets and the panel frame. Measured, the worst case is Celesta with the
 *  REVERB OFF at 2,891 us of 2,902 - 99.6 % - with two blocks missed in a
 *  ten-second window, and not even at the cap (COST 71 of 76). So the binding
 *  work in that window is the part the budget does not charge for, and about
 *  200 us of the busy case is neither partials nor reverb.
 *
 *  AND IT IS NOT THE REVERB. Hall measures LOWER than reverb off on the same
 *  case - 2,830 against 2,891 - because the 7 units it takes off the top are
 *  worth more than the tank costs. Raising RV_COST would do nothing for the
 *  real worst case.
 *
 *  TWO UNITS IS 70 us, which puts that window at 97.2 %. It costs two
 *  partials on every voice and every reverb setting, which is the honest
 *  price of a margin the busy case did not have.
 *
 *  GB_POOL_N stays at 80. The cheapest partial costs one unit, so 74 units
 *  can never fill more than 74 slots and six slots are spare - RAM that is
 *  already allocated and costs nothing to leave.  */
#ifndef GB_COST
#define GB_COST 74
#endif
/*  UP TO 8 OVERTONES, NEVER 16. Only ever 8 are used - --partials runs 1..8
    and the roll zeroes the rest - so 8 halves every per-bar table against 16
    for nothing given up.  */
#define GB_NPMAX  8            /* what a roll produces: the note + 7 modes  */
#define GB_NK     16           /* bars */
#ifndef GB_WLOG2
#define GB_WLOG2  12           /* 4096 on the Mac; the device builds with 10 */
#endif
#define GB_WLEN   (1 << GB_WLOG2)
/*  THERE IS NO WAVE LIST. Every overtone is a sine that four knobs colour -
    FOLD, LEAN, HALF, GRIT - and the eleven one-press snapshots of those four
    live on the sound page's second row, in the panel, not here. GB_NWAVE is
    kept at 1 so that anything counting waves counts one.  */
#define GB_NWAVE  1
/*  THREE tables, and only one of them is played - the pure sine and the
    band-limited half-sine are what the shaped wave is built out of.  */
#define GB_NTAB   3
/*  ELEVEN VOICES, and a voice is a whole sound - its overtone pattern, their
    loudness and ring, its strike, its home tilt and the order its overtones
    matter in. The table is generated: see tools/gen_voices.py, which derives
    Gong, Celesta and Tine from the formula-driven engine's own law at their
    home settings so they do not move.  */
#include "gb_voices.h"
#define GB_NV     GB_NVOICE
/*  56 scales for 55 slots: Bhimpalasi, stored 21, is RETIRED and on no page.
    See the note beside POOL_TUNINGNAMES in gb_pool.c - a scale leaves the
    list by coming off the map, never by being deleted.  */
#define GB_NTUNING 56
/*  FIVE PAGES OF ELEVEN, BY CATEGORY - Western and jazz, Indian, Japan and
    East Asia, Indonesian, African - 55 slots in all.
    TWO SEPARATE THINGS, and keeping them apart is the whole of the design:

      - the STORED NUMBER of a scale, which is what a saved record holds and
        what pool_board() is handed. The eleven that exist keep theirs for
        ever; anything new is APPENDED. A saved setting can then never change
        scale.
      - the PAGE MAP, which says only which stored scale sits on which black
        key of which page. It is a view. Re-ordering a page moves nothing a
        record holds, so the categories can be rearranged freely.

    GB_NTUNING is therefore the number of scales that EXIST, not the number of
    slots: with eleven scales and 55 slots, 44 slots are empty and read -1.  */
#define GB_NTUNCAT  5          /* the five categories */
/*  A SIXTH PAGE, "Mix", after the five. Eleven scales dealt at
    random from the ones on the list, at least two from each category. It is
    only another page map: the scales keep their stored numbers, nothing is
    copied, and re-dealing changes WHERE scales are drawn and never WHICH one
    is sounding.  */
#define GB_NTUNPAGE 6          /* the five categories and Mix */
#define GB_NTUNSLOT 11         /* eleven black keys, so eleven a page */
#define GB_TUNPAGE_MIX 5       /* the sixth, which is dealt and not a table */
/*  FIFTEEN layouts, the last four APPENDED so no saved record changes
    meaning. There is no Split: it is the identity, which is Ladder.  */
#define GB_NLAYOUT 15

void pool_init(void);
int  pool_settle(void);        /* UI frame: 1 if it rebuilt, 0 if nothing owed */
void pool_render(int32_t *lr, unsigned n, unsigned master_q12);

/*  WHO STRUCK IT. Three players share the instrument - the keys, the
    sequencer and hocket - and the re-strike rule below is PER PLAYER, so that
    EVERY STRIKE IS HEARD, whoever else is sounding that note.

    It has to be. The rule reuses a ringing bar's own slots so that one bar
    can never be two gongs. Keyed on the bar ALONE it reuses the slots of
    whoever is already sounding that note, so a played key takes the
    sequence's note away and the sequence takes the key's - the two cut each
    other off as though they shared one note-off. Keyed on the bar AND the
    player, each player keeps its own eight slots on a bar, and hammering is
    still bounded at eight a player, which is what keeps the pool from being
    filled by one bar. See place() in gb_pool.c.  */
/*  A SECOND HOCKET is a fourth PLAYER and not a variation of the third,
    because the re-strike rule is keyed on this: hocket 2 sounding the same
    note as hocket 1 must take its own slots, or it would cut the first one
    off.  */
enum { GB_SRC_KEYS = 0, GB_SRC_SEQ, GB_SRC_HOCK, GB_SRC_HOCK2, GB_NSRC };

/*  A bar is struck by its own number, 0 to 15 left to right. vel is 0..1, and
    fmul multiplies the bar's own frequency - 1.0 is the keys' own strike. It
    is there so the sequence can keep its own octave while the keys move, and
    so hocket's octave modes need no pitch on the board. See pool_strike().
    src is GB_SRC_KEYS, GB_SRC_SEQ or GB_SRC_HOCK.  */
void pool_strike(int bar, gbreal vel, gbreal fmul, int src);
/*  the same strike with the accent's two other parts -
    tiltdb is dB per octave on the overtones (the note is never touched,
    because its ratio is 1), ring multiplies every partial's decay TIME and
    is clamped to at most 1 so an accent can damp a note short but never make
    it ring longer than DECAY. pool_strike() passes 0 and 1.  */
void pool_strike_acc(int bar, gbreal vel, gbreal fmul, int src,
                     gbreal tiltdb, gbreal ring);

/*  What the layer above owns: which pitch index each bar draws its alloy
    from, what it sounds at, and where it sits across the stereo field.  */
void pool_set_bar(int bar, int pitch_index, gbreal hz, gbreal pan);

/*  And the one piece of that layer which the device and the host must not
    compute differently: the sixteen bars from a root, an octave, 440 or 432,
    and a layout (0 Centre, 1 Ladder). One tuning so far, Minor pentatonic -
    see the long note at pool_board() in gb_pool.c.  */
void pool_board(int root, int oct, int a432, int layout, int tuning);
/*  and what the layer above needs to read back off it: the pitch under a key,
    which key holds a pitch, and how many notes the tuning has in an octave.
    The tines picture and hocket's pitch modes are both built on these.  */
int  pool_pitch(int bar);
int  pool_key_of_pitch(int p);
int  pool_notes_per_octave(void);
gbreal pool_hz(int bar);                /* and what that key sounds at */

/*  The four knobs, and the two numbers that are fixed for the instrument but
    worth being able to move in a test.  */
void pool_set_decay(gbreal sec);        /* 0.1 to 8 s     */
void pool_set_damp(gbreal x);           /* 0 to 4         */
void pool_set_spacing(gbreal x);        /* 0.5 to 4.5     */
void pool_set_strange(gbreal eff);      /* 0 to 1, LINEAR */
/*  TILT in dB an octave, as an OFFSET on the voice's own home tilt - so 0 is
    the voice exactly as it is.  */
void   pool_set_tilt(gbreal t);
/*  the frequency ratio for moving one bar's note by so
    many steps of the current scale. The caller multiplies it into the fmul it
    already passes pool_strike, so the transpose stays in tune by construction
    and nothing in the pool has to know about it.  */
gbreal pool_step_mul(int bar, int steps);
gbreal pool_tilt(void);
/*  the four knobs that shape the one wave. 0 to 1 each,
    all four at zero is a pure sine. Each redraws the stored table, so this is
    a UI-frame call and never an audio one.  */
void   pool_set_fold(gbreal x);
void   pool_set_lean(gbreal x);
void   pool_set_half(gbreal x);
void   pool_set_grit(gbreal x);
gbreal pool_fold(void);
gbreal pool_lean(void);
gbreal pool_half(void);
gbreal pool_grit(void);
/*  and the voice, back as of 24 Nov: what no knob reaches - the overtone
    loudness, its step, the overtone ping and the Tine's pickup. It is not a
    preset: picking one jumps the four knobs too, and that jump is the
    PANEL's (firmware/pool/app.c), because a knob position is the panel's to
    hold. See THE THREE VOICES in gb_pool.c.  */
void pool_set_voice(int v);             /* 0 Gong, 1 Celesta, 2 Tine */
int  pool_voice(void);
void pool_set_alloy(uint32_t a);        /* RECAST */
void pool_set_width(gbreal x);          /* 0 mono to 1 widest */
void pool_set_human(gbreal eff);        /* per-strike variation, effective */
void pool_set_partials(int n);          /* 1 to 8; the device casts full */
/*  The re-strike rule, which is what bounds a hammered bar: on it, a strike
    on a bar that THE SAME PLAYER already has ringing reuses that player's own
    slots on that bar before taking anyone else's, so one player costs eight
    slots on a bar however hard it is played.  */
void pool_set_restack(int on);

/*  four presets' worth: a preset is four knob positions.  */
void pool_preset(int i);                /* 0 Gong, 1 Celesta, 2 Tine */

/*  The platform's APP_OVERLOAD backstop: a block that really did take over
    90 % of its own time. Fades out the faint tails - everything more than
    36 dB under the loudest thing sounding - over 4 ms. In the audio
    interrupt, so it is one pass and no sort.  */
void pool_shed(void);

/*  What is in the pool now - the numbers the measuring screen shows.  */
int  pool_size(void);                   /* GB_POOL_N, the slots in the array */
/*  a strike is work of its own and the cost charges for
    it - see the note above place() in gb_pool.c. The weight is measured
    and provisional; firmware/tools/load_test.py --costunit sets the real one
    from the unit.  */
/*  the panel hands the engine the last block's load as
    a percentage, and while it is over the threshold a new strike places its
    fundamental and nothing else - so an overrun thins what follows instead of
    being met with nothing. See the note above it in gb_pool.c.  */
void pool_set_timeload(int pct);
int  pool_timeload(void);
long pool_timesheds(void);
/*  THE REVERB. The programs and their names are gb_rev.h's; these
    are the panel's handles on them, and the budget the reverb leaves.  */
void   pool_set_rev_prog(int p);
int    pool_rev_prog(void);
void   pool_set_rev_mix(gbreal x);
void   pool_set_rev_decay(gbreal x);
void   pool_set_rev_pre(gbreal x);
void   pool_set_rev_tone(gbreal x);
gbreal pool_rev_pre_ms(void);
/*  the reverb DECAY as an RT60 estimate, seconds  */
gbreal pool_rev_decay_s(void);
int    pool_rev_cost(void);
/*  Echo's two, for the page. `showing` is the program a reading should be
    ABOUT - the one waiting for the fade if there is one, the running one
    otherwise - because rev_set_prog() parks a change and the render takes it
    milliseconds later. A page that asks the wrong one of those two reads out
    the program being left, and keeps reading it until something else forces
    a redraw.  */
int    pool_rev_reps(void);
gbreal pool_rev_line_ms(void);
int    pool_rev_prog_showing(void);
/*  ONE STRIKE A BLOCK. A strike arriving in a block that
    already holds one waits for the next, in arrival order. These say how much
    waiting there was: how many were held back, how many were refused because
    GB_SQ_N were already waiting, the longest wait in BLOCKS (2.902 ms each),
    and how many are waiting right now.  */
long   pool_queued(void);
long   pool_qlost(void);
long   pool_qmaxwait(void);
int    pool_qdepth(void);

int  pool_strikes_blk(void);
int  pool_strike_w(void);
void pool_set_strike_w(int w);
int  pool_cost(void);                   /* what is spent, in plain-partial units */
int  pool_budget(void);                 /* GB_COST, the ceiling on that */
/*  and a FUNDAMENTAL that was refused, which must always read 0: the main
    note is always kept.  */
long pool_dropfund(void);
long pool_sheds(void);                  /* partials the backstop faded */
/*  and samples at which the output limiter gave way, which is the second net
    under the budget. It should read 0: see THE OUTPUT LIMITER in gb_pool.c. */
long pool_limits(void);
/*  how close the output has come to tanh's knee since the peaks were
    cleared, 0 to 1. 1 means it saturated.  */
gbreal pool_outpeak(void);
void pool_clear_peaks(void);
int  pool_partials(void);               /* slots ringing */
int  pool_ringing(void);                /* distinct strikes still sounding */
long pool_steals(void);                 /* partials taken from a quieter slot */
long pool_restacks(void);               /* and taken back from their own bar  */
long pool_drops(void);                  /* partials a strike did not get */

/*  THERE IS NO WAVE LIST. POOL_WAVENAMES and
    POOL_WAVECODE are gone with it. What the sound page's second row shows is
    eleven one-press SNAPSHOTS of the four shaping knobs, which live in the
    panel (firmware/pool/app.c) because they are knob positions and not
    tables.  */
extern const char *const POOL_VOICENAMES[GB_NV];
extern const char *const POOL_TUNINGNAMES[GB_NTUNING];
/*  the category names, and the map itself: a stored scale number, or -1 for a
    slot nothing has been put in yet  */
extern const char *const POOL_TUNPAGENAMES[GB_NTUNPAGE];
extern const signed char POOL_TUNPAGE[GB_NTUNCAT][GB_NTUNSLOT];
/*  THE SIZE OF ONE OCTAVE OF A SCALE, in cents. 1200 is the plain octave and
    every one of the eleven has it, so every board they make is unchanged to
    the bit. A measured tuning with a stretched octave gives its own number
    here - 1206, 1238 - and the board climbs by that instead.  */
gbreal pool_tuning_octave(int tuning);
/*  THE MIX PAGE. pool_mix_deal() lays out eleven scales from a seed; the same
    seed always deals the same eleven, so the panel saves four bytes and not a
    list. pool_mix_at() reads one slot of it.  */
void pool_mix_deal(uint32_t seed);
int  pool_mix_at(int slot);
/*  which page holds a stored scale, or -1 if the map has lost it. The panel
    uses it to open the list on the page the current scale is actually on.  */
int pool_tuning_page_of(int tuning);
extern const char *const POOL_LAYOUTNAMES[GB_NLAYOUT];
/*  and which Max wave code each of the nine is, so the panel and the engine
    cannot disagree about what wave 4 is.  */

