/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Jack Glass */
/* Gongbox on the FM-1: the main voice. The app's half of the contract with fm1-base
 * (which is MPL-2.0 and says an app on it may use any licence; Gongbox is GPL-3.0). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "GONGBOX"
#define APP_SPLASH_RGB RGB(233, 184, 90)     /* Bronze's gold */
#define APP_BLOCK 128u                       /* frames an audio block: 2.9 ms, so a strike lands promptly */
/*  THE COST CAP'S BACKSTOP. fm1-base times every block and calls app_overload()
    when one took over 90 % of its own time. That is the only honest trigger: LOAD
    is smoothed over sixteen blocks and a single overrun vanishes into it, which is
    how the sound broke up while the screen read 86. The model above it can be
    wrong - an untested wave, a setting nobody measured - and this catches it. */
#define APP_OVERLOAD
/*  Half a screen of canvas, 57.6 KB of the 336 KB pool. A whole 240 x 240 frame would be
 *  115 KB, and SPACE wants 216 KB of the same pool later - together they would leave less
 *  than the 8 KB of pool headroom fm1-base's build insists on, and it would refuse the
 *  image. So each screen is drawn in two halves (app.c: gb_half). */
#define APP_CANVAS_PX (240u * 120u)

/*  The wavetable, settled 11 Nov after the A/B: 1024 points a cycle, not Max's 4096.
 *  The eight waves the device keeps are 32,800 bytes at 1024 and 131,104 at 4096, and
 *  the chip's data cache is 32 KB - so at 1024 the whole set is cache-sized and at
 *  4096 every partial's table read is a miss. Seven of the eight waves measured 1 LSB
 *  apart between the two, and the eighth, the bottle, 5 LSB once gb_scatter.h's phases
 *  were scaled (they are written in 4096ths).
 *
 *  The number itself now lives in app/gen/gb_build.h, which build.sh writes (GB_WLEN,
 *  1024 unless the environment says otherwise): gb_engine.c hands it to the engine as
 *  WLEN, so a ladder build sets it in one place. */

/*  The store.
 *
 *  OBJ_PANEL keeps the number AND the flash offset every other fm1-base firmware
 *  gives it - 1 and 0xDC000. A record carries its own object number, so the panel
 *  calibration this unit already holds from AMB-1 is read here and the player does
 *  not calibrate again.
 *
 *  OBJ_SET is slot 0, the player's settings - everything `gb` holds, so the unit
 *  comes back as it was left (app.c, "saving"). Its address was chosen to be
 *  harmless while it was empty and it keeps it: 0xB0000 is inside the data area,
 *  above the 0xA9000 that M-VAVE's V16 stock image reaches, and below the panel's
 *  0xDC000.
 *
 *  THE BYTES THERE MIGHT NOT BE OURS. A store header carries no app identity and
 *  no version - device/storage.c checks a magic shared by every fm1-base app, the
 *  object number, the length and two CRCs - so another firmware's object 0 at this
 *  offset would pass every check storage.c makes. The defence is in the payload:
 *  it opens with Gongbox's own magic and a version, and app.c range-checks every
 *  field before using any of it. One bad field drops the whole record.  */
enum { OBJ_SET, OBJ_PANEL, OBJ_NOBJ };
#define APP_STORE_MAP {0xB0000u, 0xDC000u}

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
