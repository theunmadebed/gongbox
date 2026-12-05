/*  THE REVERB.
 *
 *  Six programs on one machine, on the final mix, half rate, float storage.
 *  The costing behind the numbers quoted in gb_rev.c is in `reverb-study/` on
 *  the branch `reverb-cost-study`: REVERB-COST-STUDY.md, AMS-COSTING.md,
 *  PROGRAMS-COSTING.md and WHY-A-PLATE.md.
 *
 *  WHAT IT IS. Five of the six programs are the SAME MACHINE: ref/gb_ref.c's
 *  Dattorro plate with different room scales, tank decays and damping. Off is
 *  one of the six and makes no sound, and Echo is the only one that is not
 *  the tank.
 *
 *  WHERE IT SITS. On the final mix, before the limiter and before P_HEAD, and
 *  outside WIDTH entirely - a mono send into a fixed stereo return. Both are
 *  the costing report's recommendations and gb_rev.c says why.
 */
#ifndef GB_REV_H
#define GB_REV_H

#include "gb_real.h"

/*  the programs, in the order the FX page's black keys offer them. The stored
    number IS this order, so the list may only be APPENDED to: a saved record
    holding 3 must always mean Plate.  */
enum {
	/*  SIX POSITIONS: Off, four Dattorro tank programs at different room
	    scales, and Echo. Echo is the only one that is not the tank, and it
	    is built out of the PREDELAY LINE and the one-pole the tank's damping
	    already uses rather than a delay line of its own, so what it adds to
	    the image is arithmetic and not a machine.  */
	REV_OFF = 0, REV_AMBIENCE, REV_ROOM, REV_PLATE, REV_HALL, REV_ECHO,
	REV_NPROG
};

extern const char *const REV_NAME[REV_NPROG];

void   rev_init(gbreal sr);
void   rev_set_prog(int p);
int    rev_prog(void);
/*  the program a READING should be about - the one parked for the fade if
    there is one, the running one otherwise.  */
int    rev_prog_showing(void);
/*  the four knobs, each 0 to 1 as the panel's dial divided by its steps  */
void   rev_set_mix(gbreal x);
void   rev_set_decay(gbreal x);
void   rev_set_predelay(gbreal x);
void   rev_set_tone(gbreal x);
gbreal rev_mix(void);
/*  the WET gain is rev_mix() and the DRY gain is this. One knob,
    an equal-power crossfade; at MIX 0 the dry gain is exactly 1 and at MIX
    100 exactly 0, so the dry really does go away. IT FOLLOWS THE PROGRAM
    FADE as well, so READ IT AFTER rev_run() - see the note on it.  */
gbreal rev_dry_gain(void);
/*  PREDELAY in milliseconds, for the screen. ON ECHO IT IS THE ECHO TIME and
    runs to a full second rather than 200 ms - see RV_ECHO_MIN_MS in
    gb_rev.c, which also says what that second costs in memory.  */
gbreal rev_predelay_ms(void);
/*  ---- AND THE LINE'S OWN LENGTH, IN MILLISECONDS.
 *
 *  rev_predelay_ms() is what the SCREEN says; this is what the delay line
 *  IS. They agree when everything is right and the gap between them is where
 *  a whole class of fault lives: rev_set_prog() parks a change and the render
 *  takes it after a fade, so if the length is not worked out again when the
 *  fade completes, the screen reads Echo's 505 ms while the line is still
 *  Hall's 100. Nothing in the tree could see that until this existed - a
 *  check read the screen, the screen was right, and the sound was wrong.  */
gbreal rev_line_ms(void);
/*  DECAY ON ECHO IS HOW MANY REPEATS, so the page reads a
    count there where it reads an RT60 in seconds everywhere else. How many
    it takes to fall 60 dB, which is the same thing rev_decay_s() measures in
    time. 0 on any other program.  */
int    rev_decay_reps(void);
/*  the DECAY knob as an RT60 estimate in seconds, so the
    page can read it the way the Main page's DECAY does. An estimate - see
    the note on the function.  */
gbreal rev_decay_s(void);
/*  the window Reverse is working on, in milliseconds, for the screen  */

/*  ONE OUTPUT SAMPLE of wet, from one sample of mono send. The tank is
    clocked every other call - half rate - and the return is walked to in
    between, so there is no step in the wet.  */
void   rev_run(gbreal in, gbreal *wl, gbreal *wr);

/*  what this program costs the overtone budget, in plain overtones  */
int    rev_cost(void);

/*  is the machine doing anything at all? Off, and silent, is skipped whole  */
int    rev_running(void);

#endif
