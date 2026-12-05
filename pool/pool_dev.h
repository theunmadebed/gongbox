/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  The pool engine, as the panel sees it.
 *
 *  Behind this is ../../ref/gb_pool.c - the same engine file the Mac renders -
 *  built here at single precision with fm1-base's no-libm maths and
 *  1024-point wavetables. There is no second copy of the sound.
 *
 *  WHY THIS HEADER EXISTS AT ALL, rather than the panel including gb_pool.h.
 *  The engine is written in `gbreal`, which is a float only when GB_SINGLE is
 *  defined - and GB_SINGLE is defined for the engine's own compilation unit
 *  (fm1.toml's o2_cflags) and NOT for app.c, which is built at -Os with the
 *  rest of the UI. The panel including gb_pool.h would therefore declare
 *  pool_strike(int, double) and call a pool_strike(int, float): no warning,
 *  the wrong bytes in the wrong register, and a silent fault to find on the
 *  unit. Every function here says `float`, so the two cannot disagree.
 *
 *  Two rules live in the split below:
 *    - a knob sets a parameter and nothing else, so a change lands on the
 *      next strike and never on a gong already ringing;
 *    - the setters that owe a table rebuild only raise a flag. dev_settle()
 *      does the work, from the UI frame, and never from app_render.
 */
#pragma once
#include <stdint.h>

#define DEV_NSHAPE 11            /* the wave-shape snapshots */
/*  The number is repeated here rather than included, which is this header's
    whole convention - the panel must not pull the engine's headers in - and
    pool_dev.c carries a compile-time assertion that it still agrees with
    GB_NVOICE. Every count in this file is paired with an assertion there, for
    the same reason: two numbers for one fact go stale the moment one of them
    is edited alone.  */
#define DEV_NVOICE 11
#define DEV_NTUNING 56           /* 56 exist; 55 are on a page, 1 is retired */
/*  Checked against the engine's own GB_NLAYOUT in pool_dev.c.  */
#define DEV_NLAYOUT 15
/*  Five pages of eleven, by category, and Mix. DEV_NTUNING is how many scales
    exist and DEV_NTUNSLOT * DEV_NTUNPAGE is how many the pages have room for -
    56 and 55 - and the gap is empty slots. The two numbers are kept apart on
    purpose: the first is what a saved record holds, the second is only where
    things are drawn. These are literals rather than the engine's own
    GB_NTUNPAGE for the reason this whole header exists, and pool_dev.c fails
    to compile if they ever disagree with it.  */
#define DEV_NTUNPAGE 6           /* five categories and Mix */
#define DEV_NTUNCAT  5
#define DEV_NTUNSLOT 11

void dev_init(void);
int  dev_settle(void);           /* UI frame: 1 if it rebuilt, 0 if nothing was owed */
void dev_render(int32_t *lr, unsigned n, unsigned master_q12);

/*  WHO IS PLAYING. Four players share the instrument and the engine's
    re-strike rule is keyed on this, so that a note played by hand and the same
    note from the sequence or from a hocket do not take each other's slots:
    every strike is heard, whoever else is sounding that note. The numbers are
    ref/gb_pool.h's GB_SRC_* and must stay in step with them; dev_strike() is
    the only place they cross.  */
#define DEV_SRC_KEYS 0
#define DEV_SRC_SEQ  1
#define DEV_SRC_HOCK 2
#define DEV_SRC_HOCK2 3          /* the second hocket */

/*  bar 0..15 left to right, vel 0..1, and fmul multiplies the bar's own
    frequency: 1.0 is the keys' own strike. It is there so the sequence can
    keep its own octave while the keys move, and so hocket's octave modes need
    no pitch on the board. src is one of DEV_SRC_*.  */
void dev_strike(int bar, float vel, float fmul, int src);
/*  With the accent's brightness and ring. See pool_strike_acc() for what the
    two mean; dev_strike() passes 0 and 1.  */
void dev_strike_acc(int bar, float vel, float fmul, int src,
                    float tiltdb, float ring);
void dev_board(int root, int oct, int a432, int layout, int tuning);

/* the four knobs */
void dev_set_decay(float sec);                /* 0.1 to 8 s   */
void dev_set_damp(float x);                   /* 0 to 4       */
/*  TILT is dB an octave, as an offset on the voice's home. There is no
    SPACING knob: the voice sets the spacing.  */
void dev_set_tilt(float x);
/*  THE REVERB. The programs are the engine's; the panel holds the program
    number and four knobs, and the names come back through dev_revname() so the
    page and the engine cannot disagree.

    SIX: Off, Ambience, Room, Plate, Hall and Echo. The count is checked
    against the engine's own REV_NPROG rather than trusted - pool_dev.c has the
    assertion - because a hand-written count beside an engine that agrees with
    it stays right only until one of the two is edited alone.  */
#define DEV_NREVPROG 6
/*  WHICH ONE ECHO IS, for the panel. app.c does not see ref/gb_rev.h - it
    talks to the engine through this header only - and it needs the number
    because Echo is the one program where DECAY reads a count of repeats
    instead of an RT60. pool_dev.c asserts it equal to the engine's own at
    compile time.  */
#define DEV_REV_ECHO 5
void  dev_set_rev_prog(int p);
int   dev_rev_prog(void);
void  dev_set_rev_mix(float x);
void  dev_set_rev_decay(float x);
void  dev_set_rev_pre(float x);
void  dev_set_rev_tone(float x);
float dev_rev_pre_ms(void);
/*  the tail's length, an RT60 estimate from the tank's own loop  */
float dev_rev_decay_s(void);
int   dev_rev_cost(void);
/*  Echo's repeats, and which program a reading is about: rev_set_prog() parks
    a change and the render takes it a few milliseconds later, so a reading has
    to say which program it belongs to or the page shows the other one's
    numbers for as long as it sits there.  */
int   dev_rev_reps(void);
float dev_rev_line_ms(void);
int   dev_rev_prog_showing(void);
const char *dev_revname(int p);
/*  TRANSPOSE. The ratio for moving one bar's note by so many steps of the
    current scale - so the sequence stays in tune whatever is picked.  */
float dev_step_mul(int bar, int steps);
/*  the backstop that answers to measured block time  */
void dev_set_timeload(int pct);
long dev_timesheds(void);
/*  strikes held back, strikes refused because twenty-four were already
    waiting, and the longest wait in BLOCKS - 2.902 ms each. They go on the
    settings line, which has the room.  */
long dev_queued(void);
long dev_qlost(void);
long dev_qmaxwait(void);
void dev_set_strange(float eff);              /* effective, 0 to 2 */
/* and the rest of what the panel reaches */
void dev_set_human(float eff);                /* the black-key dial, effective */
void dev_set_width(float x);                  /* 0 mono to 1 widest */
/*  the four knobs that shape the one wave, 0 to 1 each  */
void dev_set_fold(float x);
void dev_set_lean(float x);
void dev_set_half(float x);
void dev_set_grit(float x);
void dev_set_voice(int v);                    /* 0 Gong, 1 Celesta, 2 Tine */
void dev_set_alloy(uint32_t a);               /* RECAST */

void dev_shed(void);                          /* the APP_OVERLOAD backstop */

/* the readings, for the load row and the screen reader */
int  dev_size(void);                          /* slots in the pool array */
/*  THE BUDGET, in plain-partial units, and what is spent of it: a two-tone
    overtone counts TWO. These are what the screen shows instead of a slot
    count, because a slot count means nothing once an overtone can weigh more
    than one.  */
int  dev_cost(void);
int  dev_budget(void);
int  dev_partials(void);                      /* and how many are sounding */
int  dev_ringing(void);                       /* distinct strikes still sounding */
long dev_steals(void);
long dev_drops(void);
/*  and how many of those were FUNDAMENTALS. A refused OVERTONE is the cap
    thinning a note, which is the cap doing its job; a refused FUNDAMENTAL is a
    note that did not sound at all, which is not. Reported as one number the
    two cannot be told apart.  */
long dev_dropfund(void);
long dev_restacks(void);
long dev_sheds(void);
/*  THE LOUD NOTE. How close the output has come to the limiter's knee since
    the peaks were cleared, as a percentage of full scale - 100 means it
    saturated - and how many samples the limiter has had to hold back. Both
    should read 0 and 0; they are here so that if a loud note ever happens the
    unit has the number instead of somebody's memory of it.  */
int  dev_outpeak_pct(void);
long dev_limits(void);
void dev_clear_peaks(void);
/*  the voice on a given key of the sound page, which is NOT the stored
    number - see dev_voice_at() in pool_dev.c  */
int dev_voice_at(int key);
const char *dev_voicename(int i);
const char *dev_tuningname(int i);
/*  THE PAGE MAP. dev_tun_at() turns a page and a black key into the STORED
    scale number, or -1 where the slot is empty - and an empty slot draws
    nothing, lights nothing and picks nothing. dev_tun_page_of() goes the
    other way, so the list can open on the page the current scale is on.  */
const char *dev_tunpagename(int p);
int dev_tun_at(int page, int slot);
int dev_tun_page_of(int tuning);
/*  THE MIX PAGE: deal eleven from a seed, and say whether a page is it.  */
void dev_mix_deal(unsigned long seed);
int  dev_tunpage_is_mix(int page);
#define GB_TUNPAGE_MIX_DEV 5     /* the Mix page index, as the panel sees it */
const char *dev_layoutname(int i);
/*  the board, read back: the pitch under a key, and how many notes the tuning
    has in an octave. The tines picture and hocket's pitch modes need them.  */
int  dev_pitch(int bar);
int  dev_notes_per_octave(void);
/*  and what that key sounds at, in hundredths of a hertz, which is what the
    octave checks read: a register is a ratio and a ratio needs the number.  */
long dev_hz_c(int bar);

#ifdef PLAT_HOST
/*  THE STRIKE PROBE, host only and in the simulator alone. The last strike
    each player made - which bar, and at what frequency once its own fmul is
    in - plus how many it has made. tools/oct_check.py and tools/clash_check.py
    read these through app_expect, so that which register an answer came out
    in is a measured number and not an inspection of the
    code.  */
int  dev_probe_bar(int src);
long dev_probe_hz_c(int src);          /* hundredths of a hertz */
int  dev_probe_n(int src);
/*  AND THE COUNTS BACK TO ZERO. The counts are since the program started, so
    a question of the form "did the sequencer sound anything in THIS pass" can
    only be asked at the top of a script - and pool/tests/adding.txt has to
    ask it in the middle of one. The last bar and frequency are left alone:
    they are a latch and not a tally, and every reader of them wants the last
    strike whenever it was.  */
void dev_probe_zero(void);
#endif
