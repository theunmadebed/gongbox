/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  The Gongbox voice, as the firmware sees it.
 *
 *  Behind this is ref/gb_ref.c - the same engine file the reference renderer and every
 *  offline check use, built here at single precision with fm1-base's no-libm maths,
 *  1024-point wavetables and SPACE left out. There is no second copy of the voice.
 *
 *  Two rules hold the split below together:
 *    - a knob sets a parameter and nothing else, so a change lands on the next
 *      strike and never on a gong already ringing;
 *    - the setters that owe a table rebuild only raise a flag. gb_settle() does the
 *      work and must be called from the UI frame, never from app_render.
 */
#pragma once
#include <stdint.h>

void     gb_init(void);
int      gb_settle(void);                 /* UI frame: 1 if it rebuilt, 0 if nothing was owed */
void     gb_render(int32_t *lr, unsigned n, unsigned master_q12);

void     gb_strike(int key, float vel);   /* key 0..15, left to right */
void     gb_release(int key);
void     gb_set_alloy(unsigned a);        /* RECAST: the firmware rolls it and keeps it */
int      gb_ringing(void);                /* how many gongs are sounding */
int      gb_partials(void);               /* and how many partials they add up to */
void     gb_set_maxring(int n);           /* how many gongs may ring at once; 0 is no cap */
/*  THE CAP ON COST. One setting - the ceiling, as a
    percentage of one audio block - because six gongs are not six of anything:
    six Sine gongs at four partials is 57 % of a block and six Two-sine at
    eight is 130 %. At the ceiling a new strike gets fewer partials first and
    a ringing gong is only stolen when that is not enough. 0 is off, which is
    the engine's default: the policy belongs to whoever has the knob.
    gb_shed() is the backstop, for the platform's APP_OVERLOAD hook - a block
    that really did take over 90 % of its time, which LOAD cannot see. */
void     gb_set_ceiling(float pct);
float    gb_get_ceiling(void);
void     gb_shed(void);
long     gb_cap_shrinks(void);            /* strikes given fewer partials */
long     gb_cap_steals(void);             /* gongs faded to make room     */
void     gb_set_interp(int on);           /* wavetable: between two points (1) or the nearest (0) */
int      gb_interp(void);                 /* which it is now */

/* the top row, and ENV's row: a parameter each */
void     gb_set_level_db(float db);
void     gb_set_decay(float sec);
void     gb_set_strange(float dial);
void     gb_set_cutoff(float hz);
void     gb_set_damp(float x);
void     gb_set_keytrack(float x);
void     gb_set_human(float dial);

/* these owe gb_settle() a rebuild */
void     gb_set_bright(float x);
void     gb_set_voice(int v);
void     gb_set_wave(int w);
void     gb_set_tuning(int t);
void     gb_set_layout(int l);
void     gb_set_root(int midi);
void     gb_set_octave(int o);
void     gb_set_a432(int on);
void     gb_set_partials(int n);
