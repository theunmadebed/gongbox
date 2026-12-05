/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/*  GONGBOX, THE POOL: the small machine, on the FM-1.
 *
 *  This is the second app in this tree and it is deliberately a SECOND one.
 *  `firmware/app/` is the full formula-driven voice - 46 voice slots, eight
 *  knobs, the gate filter, the voice models, the cost cap - and it is an
 *  earlier instrument, not an earlier draft of this one. It is left exactly as
 *  it is so that its image can be rebuilt byte for byte and written back if a
 *  session goes wrong. Nothing here touches it.
 *
 *  What this one is: the keys and four knobs on the pool engine
 *  (ref/gb_pool.c) - DECAY, DAMP, SPACING, STRANGE, in that order - with a
 *  load reading on the screen while it is played, and the sequencer
 *  (ref/gb_seq.c) and the two hockets (ref/gb_hock.c) above it.
 *
 *  The app's half of the contract with fm1-base (MPL-2.0, which lets an app on
 *  it use any licence; Gongbox is GPL-3.0).
 */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "GONGBOX"
#define APP_SPLASH_RGB RGB(233, 184, 90)     /* Bronze's gold, as before */
#define APP_BLOCK 128u                       /* frames an audio block: 2.9 ms, so a strike lands promptly */
/*  THE BACKSTOP. fm1-base times every block and calls app_overload() when one
    took over 90 % of its own time. The pool has no cost cap to shrink - its
    budget is the slot count and it is spent at the strike - so the backstop
    here frees the quietest slots outright (app.c, app_overload). It is the
    only honest trigger: LOAD is smoothed over sixteen blocks and a single
    overrun vanishes into it, which is how the sound broke up on the unit while
    the screen read 86.  */
#define APP_OVERLOAD
/*  the app's own SysEx channel, F0 7D 47 42 <op> F7: op 1 asks for the NAMES
    line. app_sysex() is in app.c.  */
/*  THE 1 kHz TICK, which is where incoming MIDI is read.
 *
 *  The sequencer does NOT advance in a tick: it advances in app_render(),
 *  before the block it belongs to, and app.c says why - a step driven from
 *  the UI frame would land up to 16 ms out. So the two halves are split, and
 *  the split is what makes the whole thing race-free:
 *
 *    app_tick()    reads the MIDI, stamps each clock with plat_ticks24() and
 *                  measures the interval. It touches nothing the render owns.
 *    app_render()  applies it: start, continue, stop and the rate, in the one
 *                  context that owns the sequencer's position.
 *
 *  Nothing has to lock anything, because the only writer of the sequencer's
 *  state is still the render. A 1 kHz read is also finer than the 2.9 ms
 *  block, which is the resolution the interval estimate wants.  */
#define APP_TICK
#define APP_SYSEX
/*  Half a screen of canvas, 57.6 KB of the 336 KB pool, each screen drawn in
 *  two halves (app.c: gb_half). A whole 240 x 240 frame would be 115 KB, and
 *  the engine's own state wants 44 KB of the same pool.  */
#define APP_CANVAS_PX (240u * 120u)

/*  The store.
 *
 *  OBJ_PANEL keeps the number and the flash offset every other fm1-base
 *  firmware gives it - 1 and 0xDC000 - so the panel calibration this unit
 *  already holds is read here and the player does not calibrate again.
 *
 *  OBJ_SET is slot 0, at the same 0xB0000 the full app uses: inside the data
 *  area, above the 0xA9000 M-VAVE's own V16 image reaches, below the panel's
 *  0xDC000. A store header carries no app identity, so the defence is in the
 *  payload - Gongbox's magic, a VERSION OF ITS OWN (2, where the full app
 *  writes 1) and a range check on every field. The full app's record is
 *  therefore read here, found to be version 1, and dropped whole, which is
 *  what should happen: its eight knobs are not these four.
 */
/*  FOUR STORE OBJECTS, each a BANK of eleven presets.
 *
 *  A bank is an object of its own rather than all forty-four being one,
 *  because a store object holds PLAT_STORE_MAX = 3840 bytes and a preset is
 *  the whole save record plus its direction. Eleven of those and a header
 *  fits; all forty-four would be four times over the limit and would not.
 *
 *  WHAT IT COSTS IN FLASH: each object is a PAIR of 4 KiB sectors (A/B, so a
 *  write that is interrupted leaves the previous copy intact), so the four
 *  banks are 32 KiB of flash for 10 KiB of presets. That is the price of the
 *  platform's torn-write safety and it is the right price to pay here: it is
 *  what makes a half-written slot a case the store handles rather than one
 *  Gongbox has to.
 *
 *  WHERE THEY SIT: 0xB2000, 0xB4000, 0xB6000, 0xB8000, each using the two
 *  sectors from there, so the four together run 0xB2000..0xBA000. OBJ_SET's
 *  own pair is 0xB0000..0xB2000 immediately below, M-VAVE's V16 image reaches
 *  0xA9000, and the panel calibration is far above at 0xDC000 - so the four
 *  land in the gap between Gongbox's settings and the panel's and touch
 *  neither.
 *
 *  OBJ_PANEL keeps the number and the flash offset every other fm1-base
 *  firmware gives it - 1 and 0xDC000 - so the banks are APPENDED after it
 *  and nothing that already has a number moves. An object's number is
 *  written in its own record, which is why that matters.
 */
enum { OBJ_SET, OBJ_PANEL, OBJ_BANK0, OBJ_BANK1, OBJ_BANK2, OBJ_BANK3,
       OBJ_NOBJ };
#define APP_STORE_MAP {0xB0000u, 0xDC000u, \
                       0xB2000u, 0xB4000u, 0xB6000u, 0xB8000u}

/* the contract: the platform calls these */
void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

/* the host simulator's own checks (host/plat_host.c "expect") */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);

/*  AN EXPECTATION WITH A STRING VALUE.
 *
 *  app_expect() returns an int, so no check written through it can hold a
 *  NAME - and a knob whose label and whose effect disagree is a real fault:
 *  a page that turns STEPS while the screen says LEVEL passes every integer
 *  check there is.
 *
 *  base/host/plat_host.c offers every `expect` line to the app first, so the
 *  app can answer one with a value of its own. This is `expect
 *  knobname1..4 <TEXT>`, which compares the label the page actually draws.  */
#define APP_HOST_CMD
/*  AND THE FAILURES IT FINDS HAVE TO COUNT.
 *
 *  app_host_cmd() handles `expect` lines whose value is a STRING - the knob
 *  names and the peak-clear word - and prints its own "FAIL expect ..." line
 *  when one does not hold. APP_HOST_FAILS is what makes that line matter:
 *  without it the platform never asks the app how many checks of its own went
 *  wrong, so a run with nothing but string failures in it ends "host: ... ms
 *  simulated" with no EXPECTATIONS FAILED and exit 0, and every string check
 *  in the tree is decorative.
 *
 *  A string expectation that cannot fail the run is worse than no check,
 *  because it reads like one. `expect knobname1 NONSENSE` is the one-line
 *  proof that it can: it must print FAIL and exit non-zero.  */
#define APP_HOST_FAILS
int app_host_fails(void);

/*  ---- AND THE SIMULATED RESTART MUST FORGET WHAT RAM FORGETS.
 *
 *  The simulator's `reboot` re-runs app_init() WITHOUT RELOADING THE BINARY,
 *  so without this hook every file-scope variable app_init() does not assign
 *  keeps its value across a restart that on the unit would have zeroed it.
 *
 *  THAT IS NOT A DETAIL. pre_buf is the 1.6 KiB the whole preset bank is read
 *  into, and a pre_read() that never loads a used bank - leaving pre_buf
 *  holding whatever was in it - is INVISIBLE without this. The case in
 *  pool/tests/presets2.txt that says "after a power cycle pre_buf is zeroed,
 *  so the load read zeros" is true on the unit; in a simulator that remembers,
 *  pre_buf still holds the right bank from the save a moment before and the
 *  case passes either way. A check that cannot reach the fault it was written
 *  for is not a check.
 *
 *  WHAT IT DOES NOT CLEAR, and this is deliberate: pre_writes, pre_fails,
 *  pre_loads and the save counters. Those are the SIMULATOR'S TALLY and not
 *  the instrument's state - the test files read them as a running count
 *  across a restart and say so where they do. Clearing them would be more
 *  faithful to the hardware and would make every one of those files lie
 *  about what it is counting.  */
#define APP_HOST_REBOOT
void app_host_reboot(void);
int app_host_cmd(const char *cmd, const char *a, const char *b,
                 const char *c, const char *d);
