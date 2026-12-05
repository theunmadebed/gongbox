/*  gb_ref.c - the Gongbox 1.15 reference renderer.

    A straight transcription of gb_roll.js (the roll, the tunings, the
    layouts, the clock and the whole accompaniment) and
    gen/gb_voices.gen.txt (the voice bank) into C, so that

      1. the roll can be diffed against the js that runs in Max, proving the
         patch and this file describe the same instrument,
      2. the accompaniment's schedule can be diffed the same way - which tick
         strikes which voice, under the arpeggiator, the cycle gong and the
         hocket - and
      3. the sound can be heard, and A/B pairs rendered, without opening Max.

    It is also the shape the FM-1 firmware wants: six tables, a fixed
    40 x 16 bank, and no exp/cos/sin/pow anywhere in the per-sample loop.
    Six and not five because where a voice sits on its row travels with the
    strike, like the pan.

    Every control on the patch has a flag here, which is what makes the two
    comparable; --help lists them.

    cc -O2 -o gb_ref gb_ref.c -lm
    ./gb_ref --help
*/

#ifndef GB_EMBED            /* the CLI's, not the engine's (GB_EMBED, below) */
#include <stdio.h>
#include <stdlib.h>
/*  string.h and math.h sit here too, because the firmware has neither: it links no C
    library but fm1-base's own and the toolchain's headers are off its include path.
    What the engine itself uses of them is small and already provided there - memset,
    memcpy and memcmp are declared in firmware/app/gb_engine.c and defined by
    bsp/chip/libc.c, and every maths call goes through gb_real.h, which maps it to
    fm1-base's fastmath.h under GB_FASTMATH. The CLI half needs the rest.  */
#include <string.h>
#include <math.h>
#endif
#include <stdint.h>
#include <stddef.h>      /* size_t: a compiler header, so the firmware has it too */
#include "gb_real.h"
/* THE one division list, generated from gb_roll.js by tools/divisions.py:
   STEP_TICKS, NDIV, DIV_FREE, MS_LO, MS_HI, DIVNAMES and DIVTICKS. This file,
   tools/build_patch.py and tools/parity.py all read the one header rather
   than declaring a copy each, and tools/check_patch.py fails the build if it
   has drifted from the js. Do not edit ref/gb_divisions.h here - edit the
   js. */
#include "gb_divisions.h"

/* the same arrangement for the other table nobody should be keeping two
   copies of: the fixed scatter of harmonics the noise-tinted sine and the
   bottle build into their wave tables. It owns
   itself in tools/scatter.py, this header is generated from that, and
   check_patch.py fails if they have drifted. Do not edit gb_scatter.h
   here either. */
#include "gb_scatter.h"

#ifdef GB_EMBED
/*  GB_EMBED: this file built INTO a firmware rather than as the reference
    renderer. The scores, the WAV writer, the dumps and main() are left out,
    and the handles the firmware drives it by are added at the end.

    The firmware links no C library but fm1-base's own (bsp/chip/libc.c, which
    is memset, memcpy, memcmp and nothing else), so the single qsort in this
    file - BRIGHT's sort of one key's ratios - gets a sort of its own. It sorts
    plain gbreal values, so any correct sort leaves exactly the same bytes
    behind; the call site is not edited, only redirected, and the reference
    build never sees this.  */
static void gb_sort_real(gbreal *a, int n)
{
	int i, j;
	for (i = 1; i < n; i++) {
		gbreal v = a[i];
		for (j = i - 1; j >= 0 && a[j] > v; j--) { a[j + 1] = a[j]; }
		a[j + 1] = v;
	}
}
#define qsort(base, nmemb, size, cmp) gb_sort_real((gbreal *)(base), (int)(nmemb))
#endif

/*  GB_POOL marks the engine's zero-initialised state so the firmware can put it in
    the chip's .pool region (plat.h's PLAT_POOL) instead of .bss. The chip has 96 KB
    of .bss and a separate 336 KB pool, and this engine's state is about 178 KB, so
    the big arrays have to live in the pool or the image will not link. Only
    UNinitialised statics are marked: .pool is a zero-filled region, so anything with
    an initialiser stays where it is. Away from the firmware GB_POOL is nothing, and
    the reference build is the program it always was.  */
/*  The firmware defines GB_POOL as plat.h's PLAT_POOL before it includes this
    file. Everywhere else it is nothing.  */
#ifndef GB_POOL
#define GB_POOL
#endif

#define NK      16          /* keys                                   */
#define ND      4           /* drone voices                           */
#define NC      4           /* cycle gong voices                      */
#define NH      16          /* hocket voices                          */
/* the kit and the LAYER: five voices on the one engine, not a second engine,
   and APPENDED - every index that existed before them is where it was, which
   is what keeps a saved record's voice number meaning the same voice. The
   kit's four are contiguous from DRUM0 so that one loop is the kit. */
#define NDR     4           /* kick, hat, clap, rim                    */
/* the LAYER gets TWO voices, and the reason is gen~
   and not music. At x2 the layer plays two notes from one tick - the arp's
   note and its neighbour, half a division apart - and a voice latches its
   bar out of the six tables at the sample it is struck on. Both of those
   strikes are issued in ONE control pass, so one voice would have the
   second note's table under the first note's strike. Two voices, taken in
   turn, and each note's table is its own. */
#define NLY     2           /* and the arpeggiator's LAYER, in turn    */
#define NV      (NK+ND+NC+NH+NDR+NLY)   /* 46                         */
#define KEY0    0
#define DRONE0  NK          /* 16                                     */
#define CYCLE0  (NK+ND)     /* 20                                     */
#define HOCK0   (NK+ND+NC)  /* 24                                     */
#define DRUM0   (NK+ND+NC+NH)   /* 40, the kick                       */
#define KICKV   DRUM0       /* 40                                     */
#define HATV    (DRUM0+1)   /* 41                                     */
#define CLAPV   (DRUM0+2)   /* 42                                     */
#define RIMV    (DRUM0+3)   /* 43                                     */
/* the LAYER's own two voices. They are cast, pitched
   and panned like CYCLE bars and they are NOT in the kit's range, so nothing
   the drums do reaches them. */
#define LAYER0  (DRUM0+NDR) /* 44, and 45                             */
/* and so "is this voice a drum" cannot be v >= DRUM0, which would catch the
   LAYER too */
#define ISDRUM(v) ((v) >= DRUM0 && (v) < LAYER0)
#define NPMAX   16          /* table stride                           */
#define NSLOT   (NV*NPMAX)  /* 736                                    */
/*  The wavetable's points a cycle. 4096 is what Max and every render so far use, and
    what gen~ holds; the firmware may want 1024, which is the only size whose tables
    fit the chip's 32 KB data cache. Overridable so the two can be heard against each
    other; the default is unchanged, so every check still measures the real thing. */
/*  the wavetable read, as one place.
    Reading the nearest point instead of interpolating between two turns two table
    reads into one and takes two multiplies and two adds with them. It is a sound as
    well as a saving: at 1024 points it is close to inaudible, at 32 it is an effect.

    Two ways to ask for it. -DGB_NOINTERP settles it at compile time, which is how the
    ladder renders were made and how a shipping image would freeze the choice. Without
    that switch it is a flag the player can flip while the unit is running, so the load
    can be read both ways on the device without reflashing. The flag starts at 1 - the
    same expression the frozen reference computes - so the bit-identical gate is
    untouched. WLEN is a build switch beside it; the pair of them is the ladder. */
#ifdef GB_NOINTERP
#define WREAD(tab, i, fr)   ((tab)[i])
#else
static int wlerp = 1;       /* 1: between two points; 0: the nearest one */
/*  the one-multiply lerp. a*(1-f) + b*f is two multiplies, two
    adds and a subtract; a + (b-a)*f is one multiply, one add and a subtract, and it
    is the form AMB-1's sine() has always used. It is NOT the same arithmetic in
    floating point - the two differ in the last bit or two - so the bit-identical
    gate has a new baseline from here on, and how far it moved is measured and
    reported rather than assumed. */
#define WREAD(tab, i, fr)   (wlerp ? (tab)[i] + ((tab)[(i) + 1] - (tab)[i]) * (fr) \
                                   : (tab)[i])
#endif

#ifndef WLEN
#define WLEN    4096
#endif
#define NWAVE   13
#define NHARM   15          /* band limit for the summed waveforms     */
#define PULSE_SHIFT 819     /* a fifth of a cycle: a 20 % pulse        */
#define FOLD_BETA GBK(3.0)       /* the fold depth of the folded sine       */
#define METAL7  GBK(0.25)        /* the bell recipe: a little 7th           */
#define METAL11 GBK(0.15)        /* and a little 11th                       */
#define BOTTLE2 GBK(0.22)        /* the weak second harmonic                */
/* TINT and BOTTLEN - how much noise is in the tinted sine, and in the
   bottle over it - are 0.35 and 2.0, folded into SCAT_TINT_AMP and
   SCAT_BOTTLE_AMP: each of those is the whole of TINT*ua/n or
   BOTTLEN*ua/(n*n), so that no layer is left multiplying.  */
#define TWOCENTS GBK(10.0)       /* how far apart the Two-sine wave's sines */
/* the two waves beside Two-sine. Same recipe - each
   partial is two equal sines, one table read and one multiply - and one
   thing changed in each.

   ONE RATE separates the pair by a fixed number of HERTZ instead of a fixed
   number of cents, so every partial and every key breathes at the same
   speed. In Two-sine the rate is a multiple of each partial's own
   frequency, which means the top of the keyboard flutters while the bottom
   droops, and on the Celesta - where only the fundamental lives long enough
   to shimmer - the dip lands at a different moment on every key.

   + CENTRE is the same ten-cent pair with the plain sine between them at
   equal level: sin(a-d) + sin(a) + sin(a+d) is sin(a) * (1 + 2 cos d), so
   it is the same table read and the same shimmer phase with one add and one
   multiply more, and the dip is a narrow flicker rather than a hole.
   Divided by 3 to peak at 1, which is what Two-sine's own halving does, so
   all three waves strike at the same level. */
#define TWOHZ    GBK(0.4)        /* ONE RATE: the pair, in hertz             */
#define ONETHIRD GBK(0.3333333333333333)  /* + CENTRE's normaliser           */
#define NGTAB   1024        /* filter coefficient table                */
/* the render's two block sizes. GBLK is how long one voice runs before
   the next one starts; GBCTL is how often the gate's slow numbers are worked out. */
#ifndef GBLK
#define GBLK 256                /* samples a voice runs before the next one starts */
#endif
#ifndef GBCTL
#define GBCTL 32                /* samples between control points: AMB-1's number */
#endif
#define GF_LO   GBK(10.0)
#define GF_HI   GBK(20000.0)
#define LPGOCT  GBK(6.0)         /* octaves the gate closes the filter by   */
#define KTOCT   GBK(4.0)         /* keytrack's span across the sixteen keys */
#define PINGMS  GBK(2.0)         /* how long the strike flashes the vactrol */
#define OPENMS  GBK(0.5)         /* and how fast the vactrol opens          */
#define DAMP_T1 GBK(0.015)       /* DAMP 1 shuts it in 15 ms               */
/* DAMP is EXPONENTIAL over its travel, not cubed. Cubed, the hard close
   covers the whole top half of the dial - 0.44 s at 0.5 and 0.13 s at 0.75 -
   so most of the knob is intense. Exponential over DAMP_SPAN puts the gentle
   close across most of the travel and the hard one at the very top: 1.76 s at
   0.5, 0.31 s at 0.75, 0.11 s at 0.9, and the 15 ms ping at 1. DAMP 0 is a
   rate of zero and never closes, which is the one value not on the curve. */
#define DAMP_SPAN GBK(1024.0)
#define DROOPFL GBK(0.3)         /* the droop: the tail's share of the rate */
/* THE CLOSE LANDS ON EXACTLY ZERO. Written lg -= lg*rate*droop the close is a
   pure exponential as lg nears zero: it approaches silence and never gets
   there, and with the partials underneath still at full amplitude the note is
   audible well past -40 dB. DAMP_EPS adds a floor to the thing being scaled,
   so the drain near zero is constant rather than proportional and the gate
   lands on exactly 0 in finite time. It is multiplied by the same rate, so
   DAMP 0 is still a rate of zero and the gate still never closes, and DAMP_T1
   keeps its own 15 ms: what it removes is the inaudible crawl at the bottom of
   the curve, not the shape of the fall that is heard. DAMP 1 reaches exact
   silence in 55 ms, and at every setting the gap between -40 dB and silence is
   a few milliseconds rather than seconds. */
#define DAMP_EPS GBK(0.2)
/* HUMAN's four nudges. Each is rolled ONCE at the strike and never per
   sample, so a ringing note cannot move - and at HUMAN 0 all four are exactly
   1, which is why that setting is every strike identical.
     H_LEV_DB   the level, dB either way
     H_DEC      the ring length, a fraction either way
     H_CENTS    the pitch, cents either way
     H_TILT_DB  the brightness, dB PER PARTIAL, off the SAME draw as the
                level, so a strike that rolls louder is also brighter.
                0.75 is one eighth of the bank's own 6 dB-a-partial slope,
                which is +-5.25 dB on partial 8 at HUMAN 1: a change of
                SHAPE and not of level. Partial levels only - the ratios are
                the alloy, and the alloy is the bar. */
#define H_LEV_DB  GBK(6.0)
#define H_DEC     GBK(0.35)
#define H_CENTS   GBK(15.0)
#define H_TILT_DB GBK(0.75)
/* 1/Q at Butterworth, which is 1/0.7: the filter's Q is fixed, and
   nothing in the gate may make it ring */
#define FK_BW   GBK(1.4285714285714286)
#define SR      GB_SR
/* THE VOICE LIFECYCLE. vnp - the partial count the run loop iterates - is
   zeroed at boot and set to NP at the strike, and WITHOUT SOMETHING TO CLEAR
   IT a voice struck once runs its full partial loop for the rest of the
   session at any amplitude: an idle voice costs a whole bank and not one
   table read. Measured on the host, 85 % of partial updates are below -90 dB
   and at root 72 with the octave up 90 % are computing exact zeros.

   Two things reclaim that work and NEITHER changes a sample you can hear.

   DEAD_FLOOR is the first: a voice is handed back once its FUNDAMENTAL has
   fallen this far under the level it was struck at. The fundamental is the
   right one to watch because it is provably the last partial to die - every
   ring above it has a ratio of at least R_LO = 1.5 and a decay of
   dec1/ratio * VPING * (1 +- DEC_JIT), so the slowest of them still dies
   1.15 times faster than the fundamental does, starting from at most
   1.25 dB above it. So the fundamental's own level is an upper bound on the
   whole bar, and one compare on a number the loop has just written answers
   for sixteen partials.

   WHERE THE NUMBER CAME FROM. The floor is one part in 2^16 of the strike
   level, which is -96.33 dB, and the 16 dB under a plain -80 dB is bought on
   purpose. Dropping a tail is not a free operation: what
   is thrown away is an exponentially decaying sinusoid, and if it is big
   enough to reach the quantiser it moves whichever samples happened to sit
   within it of a rounding boundary. Measured over the demo set:

     floor     partial updates, phrase   samples moved by one 16-bit step
     (none)   15.5 % of the ceiling      -
     -80 dB    7.2 %                     1.71 %
     -96 dB    8.2 %                     0.20 %
    -120 dB    9.6 %                     0.0065 %

   At -80 dB the discarded tail is a third of a 16-bit step under MASTER's
   factory -18 dB and two whole steps at MASTER 1, so the dial decides
   whether the render moves. At one part in 2^16 it is under a step at EVERY
   master setting, which is the property worth having, and it costs nine
   hundredths of the saving. Nothing at either floor is audible; this one is
   also not visible.

   AND --keepvoices. Because no amplitude threshold can be bit-exact - a
   truncated tail always leaves some sample near a rounding boundary - the
   reference keeps the never-retire behaviour behind a flag. The frozen
   regressions in tools/check_audio.py pass it, so they keep their full teeth
   on everything ELSE, and that file's lifecycle check is what measures the
   reclaim itself: bit-identical with the flag, never more than one step
   without it.

   The second saving is the Nyquist count, below in strike(). */
/* Written out rather than as 1.0/65536.0 so that tools/check_patch.py can
   hold it to the gen~ codebox's own `deadfloor` the way it holds the other
   per-sample constants. */
#define DEAD_FLOOR GBK(0.0000152587890625)    /* 1/65536: -96.33 dB             */
/* A STRIKE DOES NOT RESTART A RINGING BAR.
   Restarting one is a click on the attack of SOME hits only, worse at low
   PARTIALS, and --dumpstrike below is the trace that shows it: a strike on a
   bar that is still ringing does three restarts at once, two of them a step
   in the waveform:

     ph[k]   back to 0 (ramp pluck) or to this strike's scattered phase
             (burst pluck), so a partial sitting at amp * w(phase) jumps to
             lv * w(newphase) in one sample;
     amp[k]  REPLACED by the new strike's level rather than added to, so
             whatever was in the resonator is thrown away;
     vatk[v] back to 0 on the ramp pluck, which multiplies the WHOLE voice -
             the ring included - by zero for one sample and fades it back in
             over a millisecond.

   Measured on the partial sum, before the gate and the master: every such
   re-strike moves the waveform by the ring's whole instantaneous value, 0.37
   to 2.02 of full scale depending on the waveform. At PARTIALS 1 that step is
   11.6 times the ring's own slope in the rendered audio, and it is the
   factory pluck. The gate is no part of it: vlg, fic1 and fic2 are left alone
   at the strike, so the vactrol re-opens from where it had got to.

   THE FIX. A mallet does not restart a resonator and it does not restart it
   in a millisecond either: it pours energy into something that is already
   moving. So on a bar that is still ringing:

     the phase is not touched, and neither is the amplitude. The partial goes
     on from exactly where it was, so THE WAVEFORM HAS NO STEP IN IT AT ALL -
     not a small one, none, for every waveform, every pluck and every partial
     count, by construction rather than by measurement.

     the strike's own energy arrives over the pluck's own attack time - the
     ATKMS the ramp pluck uses for its cold attack - as a
     growth folded into the per-sample decay multiplier. A partial ringing at
     a0 that is struck with lv ends the window at exactly (a0 + lv) * d^N,
     which is where a strike that had landed on a0 + lv would have been. The
     ring itself is never faded, ducked or crossfaded: it is multiplied by a
     number that starts at 1 and grows.

     everything the strike decides still applies to it: HUMAN's level, ring,
     pitch and brightness draws (the level through lv, the ring through the
     new dmul, the pitch through inc), the new DECAY, the new WAVE and the
     gate, which re-opens from where it was.

   WHY NOT THE PHASOR SUM, which is the obvious physical answer - add the
   strike's sine to the one ringing, which for two sines of one frequency is
   one sine, so one amplitude and one phase. It was built and measured, and it
   is exact for the sine: the step comes out at 1e-8 of full scale, the
   wavetable's own linear-interpolation residual, -148 dB. But ten of the
   eleven waveforms are not sines, and two copies of a saw at different phases
   are not one copy of a saw at some phase: the step it leaves is WORSE than
   the restart's on the saw (1.48 against 0.64), the soft square (1.34 against
   0.99) and the folded sine (2.06 against 0.40), because its phase move drags
   a steep table across a cliff. One oscillator per partial can hold one copy
   of a waveform, so there is no (amplitude, phase) that is the sum of two of
   them; the growth window needs no such thing.

   A STRIKE ON A SILENT BAR IS BIT-IDENTICAL TO A COLD ONE. Silent is the
   reclaim's own threshold: a bar is ringing here if the run loop was still
   iterating it AND its fundamental is above the dead floor above - the same
   two facts the reclaim asks about - and a SLOT the loop was not iterating,
   or one whose amplitude is exactly 0 because it sits over the fold, takes
   the plain cold assignment to the bit. So the only renders that move are the
   ones with a re-strike in them.

   WHAT IT COSTS. Per sample: one compare a VOICE, and nothing at all per
   partial - the growth is inside dmul, which the inner loop already reads.
   Per strike, on a ringing partial only: one divide and one pow, beside the
   exp and the pow the strike already runs there. Per voice, once, on the
   sample the window ends: a copy of the plain decays back over the grown
   ones, which is what amul[] holds. In RAM: one more 640-entry table, 2.5 KB
   of float on the device.

   --restart puts back the plain cold restart, for comparison. */
/* ---- the voices' own constants. Every one of these is compared against the
   gen~ codebox by tools/check_patch.py, because the vactrol's droop once sat
   at two different values in the two layers and nothing caught it. */
/* the Tine's pickup */
#define TP_IN     GBK(0.45)      /* input trim                                 */
#define TP_DRIVE  GBK(2.5)       /* how much of the strike's force is drive    */
#define TP_ASYM   GBK(0.2)       /* how lopsided it gets at full force         */
/* the Reed's own three. A Wurlitzer's pickup has the reed as one plate of a
   capacitor, so it is far more nonlinear and far more lopsided than a
   magnetic one - 6.0 of drive against the Tine's 2.5 and 0.5 of lopsidedness
   against 0.2, which is the bark.

   THE VIBE HAS NO MOTOR. It would be TREM_HZ 4.0 and TREM_DEP 0.4 here, a
   rotating pair in the per-sample path, a fifth column in the voice models'
   table and a depth latched per voice at the strike. The Vibe itself is all
   there: a struck bar over a resonator tube, with the mallet chink its VPING
   row gives it and the ring its VDECF row gives it. What is absent is the
   motor that spins the discs over the tube mouths - which is a vibraphone
   with the motor switched off, and that is how one is played about half the
   time. */
#define RP_IN     GBK(0.40)
#define RP_DRIVE  GBK(6.0)
#define RP_ASYM   GBK(0.5)
#define TP_CLIP   GBK(1.5)       /* where the cubic saturates                  */
#define TP_CUBE   GBK(6.75)      /* TP_CLIP^3/(TP_CLIP-1): TP_CLIP maps to 1   */
#define TP_DCHZ   GBK(20.0)      /* and the DC blocker that follows it         */
/* the Tine's roll */
#define NVM          7      /* seven, with Bowl and Bell */
/* The Gong's level law, which is the first row of the voice models' own
   tables: -6 dB a partial, +/- 4 dB of alloy on it, and +/- 30 % on every
   ring above the fundamental. Up here rather than beside the roll because the
   model tables are written in terms of it. */
#define LEV_DB     GBK(6.0)
#define LEV_JIT_DB GBK(4.0)
#define DEC_JIT    GBK(0.30)
/* the plate: Dattorro's own numbers */
#define REV_BW    GBK(0.9995)
#define REV_DAMP  GBK(0.0005)
#define REV_ID1   GBK(0.75)
#define REV_ID2   GBK(0.625)
#define REV_DD1   GBK(-0.7)
#define REV_DD2   GBK(0.5)
#define REV_TAP   GBK(0.6)
#define REV_LFOHZ GBK(1.0)
/* REVERB SIZE MOVES THE LINES AND NOT ONLY THE DECAY. Moving the tank's decay
   alone cannot reach a small, short ROOM: a short tail on a plate the size of
   a plate is a gated plate, and what makes a room small is the early
   reflections arriving close together, which is the lines themselves. So the
   dial is in two halves - above REV_SPLIT only the decay moves, and below it
   the whole plate shrinks to REV_SMIN of its size while the decay goes on
   down to REV_DLO. They meet at REV_SPLIT with the scale at 1 and the decay
   at REV_DMIN, so the knob is continuous, and a record that carries no
   REVERB SIZE lands on REV_SPLIT and renders to the bit. */
#define REV_DMIN  GBK(0.4)       /* the tank decay at REV_SPLIT                */
#define REV_DSPAN GBK(0.38)      /* and SIZE 1 is REV_DMIN + REV_DSPAN         */
#define REV_SPLIT GBK(0.5)       /* where Dattorro's own plate sits on the dial */
#define REV_SMIN  GBK(0.14)      /* how much of it is left at SIZE 0           */
#define REV_DLO   GBK(0.18)      /* and the tank decay there                   */
#define REV_TAIL  GBK(1.0)
/* the tape echo */
#define ECHO_DARK  GBK(3200.0)
#define ECHO_GLIDE GBK(0.0005)
#define ECHO_TAIL  GBK(1.0)
#define SPC_EPS    GBK(0.000001)
/* the two TONE knobs */
#define SPC_PIV    GBK(700.0)    /* where the tilt splits low from high, Hz    */
#define ECHO_TONESPAN GBK(4.0)   /* TONE 0 and 1 put the tape's loop filter
                               this far below and above ECHO_DARK        */
#define MAXCENTS 16
/* STEP_TICKS - 24, a tick being a twenty-fourth of a beat - comes from
   gb_divisions.h with the list that needs it. */
#define NCYCLE     21       /* CYCLE's modes, Off first */
#define CYCLE_SIX 16        /* the gong cycle is 16 CYCLE RATE steps      */
#define DEC_LO  GBK(0.15)        /* the DECAY knobs: 0.15 s to 8 s, exponential */
#define DEC_HI  GBK(8.0)
#define MAXEV   4096        /* the schedule log                        */
#define MAXPEND 512

/* ---- the roll: identical arithmetic to gb_roll.js ---------------------- */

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

/* instrument definition */
static uint32_t ALLOY   = 141026;
/* CYCLE is cast from its own alloy, so its RECAST re-forges the ostinato
   under a melody that stays as it was. The same number at the factory, so the
   two halves open as one instrument. */
static uint32_t CYCLE_ALLOY = 141026;
static gbreal   SDIAL   = GBK(0.35);     /* STRIKE's STRANGE knob, uncurved    */
static gbreal   DECAY1  = GBK(2.5);      /* STRIKE's DECAY knob, seconds       */
static gbreal   CSDIAL  = GBK(0.35);     /* CYCLE's own STRANGE knob           */
static gbreal   CDECAY1 = GBK(8.0);      /* CYCLE's own DECAY knob, seconds    */
static int      ROOT    = 45;
/* AN OCTAVE PER HALF. ROOT stays the whole instrument's; the octave is each
   half's own. The hocket bank follows STRIKE's, because it plays STRIKE's
   part, and the cycle's patterns keep their own octave offsets relative to
   CYCLE's.

   One master octave moves the KEYS and the hocket bank and nothing else,
   because CYCLE's pitches come from drone_notes() and cycle_row_note() and
   neither reads OCT. So a record that carries one octave migrates to STRIKE's
   with CYCLE's at 0, which is what keeps it sounding the same. */
static int      OCT     = 0;
static int      COCT    = 0;
static int      TUNING  = 0;
/* PARTIALS PER HALF. One control for the keys, the second player AND the
   accompaniment means a four-partial gong cannot play over a sixteen-partial
   tambura, so it is each half's own, the way the octave is, and the second
   player follows STRIKE's because it is playing STRIKE's part. The menu is
   seven positions, 1 2 3 4 8 12 16, and the list lives in gb_roll.js's
   NPLIST; this file takes a COUNT on --partials and --partials2. The same
   value at the factory, so a record carrying one count migrates to both and
   sounds the same. */
static int      NP      = 8;
static int      NP2     = 8;
/*  the pickup, off. The shaper needs the voice's own
    partial SUM, which is the one per-gong job a flat pool of partials cannot
    do, so a pool-friendly Tine is Tine without it - and this is how to hear
    that before deciding. Render-side only; the device has no such switch. */
static int      NOPICKUP = 0;
static int      LAYOUT  = 0;        /* 0 centre 1 fifths 2 shuffle 3 ladder
                                                                          */
/* BRIGHT, one dial per half: 0 sorts the rolled targets low to high, which
   is the tame bar; 1 leaves them in the order they were rolled, so a low slot can
   carry a high ratio and the bar goes metallic. In between each slot is
   blended geometrically from its sorted value toward its rolled one. */
static gbreal   BRIGHT  = 0;
static gbreal   BRIGHT2 = 0;
static int      A432    = 0;
static gbreal   WIDTH   = GBK(1.0);

/* voice engine */
static int      PLUCK   = 0;
static int      WAVE    = 0;
/* WAVE and PLUCK are per half: STRIKE's pair serve the bars being played and
   the second player, which plays STRIKE's part; CYCLE has its own. Identical
   at the factory, so nothing changes until one is moved. */
static int      PLUCK2  = 0;
static int      WAVE2   = 0;
/* the VOICE menu, one per half.
   0 Gong, 1 Tine, 2 Reed, 3 Vibe, 4 Celesta. */
static int      VOICE   = 0;
static int      VOICE2  = 0;
/* THE CAST. An alloy has 2^32 bars in it; a half takes sixteen consecutive
   ones and this is the number it starts at. STRIKE takes 0 to 15 and CYCLE
   takes 16 to 31 - the next sixteen out of the same ingot - which is why
   CYCLE being cast from the same alloy does not mean the same bars. It is a
   value rather than a constant so that COPY VOICE can move it. The hocket
   bank plays STRIKE's part, so it is cut from STRIKE's cast with its own
   alloy. */
static uint32_t STRIKE_CAST = 0;
static uint32_t CYCLE_CAST  = 16;
/* --ckey sends the score to the accompanying half,
   and --onekey picks which key the "one" score strikes. */
static int      CKEY        = 0;
static int      ONEKEY      = 7;
/* SPACE. */
static gbreal   REV_AMT  = 0;
/* the factory sits at REV_SPLIT, which is the plate at its own size - so a
   record that does not carry REVERB SIZE gets a plain plate, and the room
   below it is travel a record can only reach by naming it. */
static gbreal   REV_SIZE = GBK(0.5);
static gbreal   ECHO_AMT = 0;
static gbreal   ECHO_FB  = 0;
/* the two accompaniment switches and the two TONE knobs, all of them outside
   the voices like the rest of SPACE */
/* and the kit's own pair, beside them */
static int      DRM_REV  = 1;
static int      DRM_ECHO = 1;
static int      ACC_REV  = 1;
static int      ACC_ECHO = 1;
static gbreal   REV_TONE = GBK(0.5);
static gbreal   ECHO_TONE = GBK(0.5);
/* THE FOUR DIVISION DEFAULTS ARE LOOKED UP BY NAME, in div_named() below, out
   of the generated header - exactly as gb_roll.js reads them out of DIVI and
   build_patch.py out of divisions.py. Written here as INDICES instead, they
   are right only for one length of list: deleting four entries from the
   division list silently turns the arpeggiator's 1/8 into a 1/16, and nothing
   says so. -1 until main() resolves them. */
static int      ECHO_DIV = -1;      /* 1/4, one beat                      */
static int      ECHO_FREE = 0;      /* the ms box has won                 */
static gbreal   ECHO_MS = 500;      /* and this is where it was dragged   */
static gbreal   HDIAL   = GBK(0.5);      /* STRIKE's HUMAN knob, uncurved      */
static gbreal   CHDIAL  = GBK(0.5);      /* CYCLE's own HUMAN knob             */
static gbreal   HHDIAL  = GBK(0.6);      /* the hocket bank's own HUMAN knob   */
static gbreal   HUMANSEED = 1;
static gbreal   ATKMS   = GBK(1.0);
static gbreal   BURSTMS = GBK(2.0);
static gbreal   MASTER  = GBK(0.125);
static gbreal   BGAIN   = GBK(0.5);      /* the noise transient in burst mode  */

/* The gate. GATE is the instrument's; the four knobs come in pairs, one set
   for STRIKE - and the hocket bank, which plays STRIKE's part - and one for
   CYCLE. One shape, used twice.

   THERE IS NO TILT AND NO GATE TYPE: the gate is always a low-pass whose
   corner slides LPGOCT octaves down as it shuts, so the high partials always
   die faster than the low ones by a fixed amount. That is TILT +1 with GATE
   TYPE low-pass, which is where both would sit at the factory, so the sound
   is the same and the control is simply not there to move. The gate is four
   knobs: CUTOFF, DAMP, KEYTRACK and the GATE switch. */
/* --restart puts the strike back to what it did before the re-strike fix
   below: restart the phases, replace the amplitudes, and on the
   ramp pluck restart the 1 ms attack ramp as well, all of it whether the
   bar was ringing or not. It is here for exactly the reason --keepvoices is:
   the fix moves every sample of every re-strike ON PURPOSE, so the
   regressions in tools/check_audio.py pass this flag and keep
   their full teeth on "nothing ELSE changed", and restrike_check() is what
   measures the fix itself. */
static int      RESTART = 0;
/* --dumpstrike prints, for every strike, how much of
   the waveform that strike moved that a real strike would not have. See
   strike() for what the four numbers are. */
static int      DUMPSTRIKE = 0;
/* --dumpdrums prints what RECAST decided about the kit, which is the one part
   of it that is not a table. */
static int      DUMPDRUMS = 0;
/* --keepvoices turns the voice lifecycle off, so that a voice struck once
   runs its full partial loop for ever. It is here so the bit-exact frozen
   regressions can ask for exactly that arithmetic; the instrument, the gen~
   codebox and the firmware have no such switch. */
static int      RECLAIM = 1;
/*  the runtime half of GB_NO_RETIRE, in the same style as --keepvoices and
    --lpg 0. Retiring a partial once it has fallen DEAD_FLOOR below what the
    strike put into its fundamental is a saving of real cycles and it is NOT a
    change to the sound, but it does change the last bit of the sum - which is
    why four of the frozen references in tools/check_audio.py need this flag.
    With it set, nothing retires and nothing has to be woken, which is the
    arithmetic those references were taken with.  */
static int      KEEPDEAD = 0;
/*  --slowgate, in the same style as --keepdead, --lpg 0 and --keepvoices. The
    vactrol and the gate's corner are worked out once every GBCTL samples and
    walked to in between, instead of from scratch on every sample of every
    voice. That is a real saving and it IS a change to the sound - up to
    191 LSB of a 16-bit render, 30.6 dB under the programme peak, and on a
    retriggered key the peak level itself moves - which is why the two frozen
    references that put the gate in circuit need this flag. With it set the
    gate's slow numbers are worked out on every sample, down to the form of
    the table interpolation, so those two references keep their teeth on
    everything ELSE. The instrument, the gen~ codebox and the firmware have no
    such switch: this is for the comparison only.  */
static int      SLOWGATE = 0;
static int      LPG     = 1;
static gbreal   CUTOFF  = 18000;
static gbreal   DAMP    = 0;
static gbreal   KEYTRACK = GBK(0.5);
static gbreal   CUTOFF2 = 18000;
static gbreal   DAMP2   = 0;
static gbreal   KEYTRACK2 = GBK(0.5);

/* the clock and the two halves */
static gbreal   TEMPO   = 120;
static gbreal   STRIKE_DB = 0;      /* STRIKE LEVEL                       */
static int      ARP     = 0;        /* 0 off .. 5 as played               */
static int      ARP_LATCH = 0;
static int      ARP_DIV = -1;       /* 1/8                               */
static int      ARP_OCT = 1;
static gbreal   ARP_PROB = GBK(1.0);     /* the chance each arp step fires     */
/* LAYER. A second gong voice playing the arpeggiator's
   own walk at another speed, which is one melody played at two densities at
   once - a slow voice under a fast one. 0 off, 1 half speed, 2 quarter, 3
   double, and the octave is locked to the speed: down for the slow ones and
   up for the fast one, which is how the two densities stay out of each
   other's way, and is one decision instead of two knobs. It is THINNING and not lagging: the slow layers take the
   arpeggiator's own strong steps, so they always land with it.

   It follows ARP PROBABILITY, because it plays the notes the arpeggiator
   plays: a note the arpeggiator drops, the layer drops. It is never
   hocketed - the hocket answers the keys. And it is dB under what you play,
   like the second player's AMOUNT, so turning STRIKE LEVEL down brings it
   down too. */
static int      LAYER = 0;
static gbreal   LAYER_DB = -6;
static int      layer_turn = 0;     /* which of the two voices is next    */
static int      CYCLE   = 0;        /* index into CYCLE_MODES; 0 is off   */
static gbreal   CYCLE_PROB = GBK(1.0);   /* the chance each cycle stroke fires */
static int      CYCLE_DIV = -1;     /* CYCLE RATE: 1/4, one beat          */
static gbreal   CYCLE_DB = -6;
/* DRUMS. Two voices on the shared clock, each playing a Euclidean figure, and
   the one part of Gongbox that ignores TUNING and ROOT on purpose: KICK TUNE
   is a frequency and the hat has no pitch at all. HITS 0 is that voice silent
   and both start there, so the instrument opens with no drums at all. The
   CR-78 is the reference sound: a soft,
   round, woody kick - a pinged resonator and not a boom - and a short papery
   noise hat. Quiet-machine drums, which is why DRUMS LEVEL opens under
   CYCLE's. */
/* THE KIT IS FOUR VOICES, a row each, and every one of them has its own
   LEVEL, HITS, STEPS and ROTATE - so the figure is the player's and nothing
   rolls it. The CLAP is a burst of noise struck twice a few milliseconds
   apart, which only comes out clean because a strike does not restart a
   ringing bar, and the RIM is a short click with a high tone, which is the
   burst pluck's noise transient over one very short sine. Neither is new DSP:
   the clap is the hat's band at the clap's own centre, and the rim is a bar
   with one partial. */
static int      DRUM_DIV = -1;      /* DRUMS RATE: 1/16 at the factory    */
static gbreal   DRUM_DB = -10;      /* DRUMS LEVEL, dB, like CYCLE's      */
static gbreal   DRUM_PROB = GBK(1.0);    /* the chance each hit fires          */
/* RAMP, the Mandalarp accent: POSITIONAL. A hit's level is set by where it
   sits in its own voice's STEPS cycle and not by which hit it is, so a hit
   PROBABILITY drops never moves the shape, and the same figure over twice
   the steps is the same figure with a swell twice as long - which is what
   makes 6 in 8 a different thing to hear from 3 in 4. + rises across the
   cycle, - falls, and the dial is how far the far end travels. */
static gbreal   DRUM_RAMP = GBK(0.0);    /* -1 to +1, 0 at the factory         */
/* METAL: how much of the alloy the kit carries. At 0 it is the plain
   CR-78-style sound to the bit; turned up, each voice carries
   a fixed number of inharmonic partials rolled from the kit's own alloy,
   MIXED AGAINST the plain sound and not instead of it. Three on the kick,
   five on the hat, two on the rim; the clap has nothing to gong. */
static gbreal   DRUM_METAL = GBK(0.0);   /* 0 to 1, 0 at the factory           */
/* and the kit's OWN alloy, so that its RECAST is its own. It re-forges the
   METAL partials and the scatter of the four sounds; it never touches HITS,
   STEPS or ROTATE. 141028 is the next cast along from the keys', CYCLE's and
   the second player's, so no two of the four start on the same one. */
static uint32_t DRUM_ALLOY = 141028;
/* the four voices, in kit order: kick, hat, clap, rim. One row of the panel
   each, and the same four numbers each. */
static gbreal   DRUM_LEV[NDR]   = { 0, 0, 0, 0 };  /* dB, under DRUMS LEVEL */
static int      DRUM_HITS[NDR]  = { 0, 0, 0, 0 };  /* 0 is that voice silent */
static int      DRUM_STEPS[NDR] = { 16, 16, 16, 16 };
static int      DRUM_ROT[NDR]   = { 0, 0, 0, 0 };  /* where the figure starts */
/* and each voice's own two sound knobs: a tune or a tone, and a ring */
static gbreal   KICK_TUNE = 62;     /* Hz. Not a degree and not a note    */
static gbreal   KICK_DEC = GBK(0.26);    /* seconds, the kick's own ring       */
static gbreal   HAT_TONE = GBK(0.5);     /* where the noise sits, 0 to 1       */
static gbreal   HAT_DEC = GBK(0.045);    /* seconds                            */
static gbreal   CLAP_TONE = GBK(0.5);    /* its band's centre, 0 to 1          */
static gbreal   CLAP_DEC = GBK(0.11);    /* seconds: a clap has a short tail   */
static gbreal   RIM_TUNE = 1700;    /* Hz, the tone under the click       */
static gbreal   RIM_DEC = GBK(0.022);    /* seconds, and it is the shortest    */
/* the figures' own origin, so that turning a voice on starts it on the next
   BEAT and not mid-figure - the same rule the other players follow, applied
   to the one part of the instrument that has no MODE knob to leave Off */
static long     drum_origin = 0;
/* AND WHAT THE KIT'S OWN RECAST DECIDES, rolled in kit_roll(). It re-forges
   SOUND only: the figures' rotations are knobs, so nothing rolls them. */
static gbreal   DR_DEC[NDR] = { 1, 1, 1, 1 };   /* a scatter on each ring */
static gbreal   DR_KDROP = 0;       /* the kick's pitch drop, a fraction  */
static gbreal   DR_HCF = 7000, DR_HQ = 2;       /* the hat's band         */
static gbreal   DR_CCF = 1550, DR_CQ = GBK(1.4);     /* and the clap's         */
static gbreal   DR_CGAP = 11;       /* ms between the clap's two hits     */
static gbreal   DR_RTUNE = 1;       /* a scatter on the rim's tone        */
static gbreal   DR_RCLK = 1;        /* and on how hard its click is       */
/* the METAL partials: a ratio, a level and a ring for each one the kit's
   four voices carry, which is 3 + 5 + 0 + 2 of them. Indexed
   [voice][partial-1], because partial 0 is the plain sound. */
static GB_POOL gbreal   DR_MRAT[NDR][NPMAX], DR_MLEV[NDR][NPMAX], DR_MDEC[NDR][NPMAX];

static int      HOCKET  = 0;        /* index into HOCKNAMES; 0 is off     */
static gbreal   HOCK_DB = -3;
static gbreal   HOCK_MS = 150;      /* the box, in ms: 1 to 2000          */
static int      HOCK_DIV = -1;      /* the division its menu is on: 1/16  */
static int      HOCK_FREE = 1;      /* and whether the box has won since  */
static gbreal   HOCK_PROB = GBK(1.0);    /* the chance it answers each note    */
static uint32_t HOCK_ALLOY = 141027;
static gbreal   HOCK_PAN = GBK(0.8);

/* The four cycle gongs ring far longer than a bar does, and the big one has
   to still be sounding when the next one lands - so they are proportions of
   CYCLE's own DECAY knob rather than fixed seconds. At the knob's default of
   8 s they come out at exactly 15 / 9 / 7 / 1.5 s. */
/* ---- the five voice models --------------------------------------------

   VOICE is a menu of five per half, and the five are ONE ENGINE with a table
   per voice: a mode series, which is the HOME the ratios are pulled towards,
   and four numbers. Identical to VMODE and the four tables beside it in
   gb_roll.js and to the python copies in tools/parity.py.

     Gong     the harmonic series, n + 1
     Tine     a clamped-free bar, (beta_n/beta_1)^2 for the roots of
              cos x cosh x = -1: a Rhodes tine is a steel tongue clamped at
              one end.
     Reed     the same cantilever with a TIP MASS of half its own mass,
              which is the solder blob on a Wurlitzer reed:
              cos b cosh b + 1 = mu b (sin b cosh b - cos b sinh b) at
              mu = 0.5. The blob pulls the fundamental down further than the
              modes, so the series spreads.
     Vibe     an aluminium bar UNDERCUT as a vibraphone's is, which tunes
              its first two overtones to the 4th and 10th harmonic; above
              those, the free-free series scaled to meet the 10 at mode 3.
     Celesta  a free-free bar left alone, the roots of cos x cosh x = +1 -
              the 2.756 glockenspiel partial that makes a small struck
              plate sound like a bell.                                   */
static const gbreal TINE_MODE[NPMAX] = {
	GBK(1.000000), GBK(6.266893), GBK(17.547482), GBK(34.386061),
	GBK(56.842623), GBK(84.913036), GBK(118.597547), GBK(157.896142),
	GBK(202.808823), GBK(253.335588), GBK(309.476439), GBK(371.231375),
	GBK(438.600396), GBK(511.583501), GBK(590.180692), GBK(674.391968)
};
static const gbreal GONG_MODE[NPMAX] = {
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
};
static const gbreal REED_MODE[NPMAX] = {
	GBK(1.000000), GBK(8.382397), GBK(25.641495), GBK(52.600323),
	GBK(89.333618), GBK(135.848770), GBK(192.149534), GBK(258.237609),
	GBK(334.113889), GBK(419.778891), GBK(515.232933), GBK(620.476221),
	GBK(735.508894), GBK(860.331051), GBK(994.942762), GBK(1139.344080)
};
static const gbreal VIBE_MODE[NPMAX] = {
	GBK(1.000000), GBK(4.000000), GBK(10.000000), GBK(16.530508),
	GBK(24.693727), GBK(34.489585), GBK(45.918087), GBK(58.979232),
	GBK(73.673020), GBK(89.999451), GBK(107.958525), GBK(127.550242),
	GBK(148.774602), GBK(171.631606), GBK(196.121252), GBK(222.243542)
};
static const gbreal CELESTA_MODE[NPMAX] = {
	GBK(1.000000), GBK(2.756539), GBK(5.403918), GBK(8.932950),
	GBK(13.344287), GBK(18.637888), GBK(24.813756), GBK(31.871891),
	GBK(39.812293), GBK(48.634962), GBK(58.339898), GBK(68.927100),
	GBK(80.396570), GBK(92.748306), GBK(105.982309), GBK(120.098579)
};
/*  ---- TWO POOL-FRIENDLY VOICES ---------------------
 *
 *  Neither has a pickup, so neither loses anything when the per-sample work is
 *  the partials and nothing else.
 *
 *  BOWL: a thin hemispherical shell, which is what a singing bowl is. The
 *  ratios are Rayleigh's inextensional bending modes, n(n^2-1)/sqrt(n^2+1) for
 *  n = 2, 3, 4 ... with the n = 2 mode as the fundamental. Every mode is in the
 *  table TWICE, because a real bowl's are: the shell is never quite round, so
 *  each mode splits into two standing waves a fraction of a per cent apart and
 *  the pair beats slowly. BOWL_SPLIT is that fraction, per pair, and
 *  VPAIR below is what keeps the pair together whatever STRANGE does.
 *
 *  BELL: Celesta's sibling - a cast bronze bell tuned the way founders tune
 *  them, with the partials at a MINOR THIRD rather than the major third a bar
 *  gives. The ratios are the standard set (hum, prime, tierce, quint, nominal,
 *  deciem, undeciem, duodeciem, double octave) divided by two, so that the key
 *  plays the NOMINAL - the partial a bell is heard as sounding - and the hum
 *  lies two octaves below it. Nothing special is needed for the hum to outlast
 *  the strike: the ring law is dec1 / ratio, and a ratio under 1 rings longer
 *  by exactly that much, which is what a hum note does.
 *
 *  Both are written in the order the LEVEL LAW reads: loudest mode first, each
 *  one after it VLEVD further down. That is why the bell's nominal is first and
 *  its hum fourth, and it is not the pitch order - the roll has never needed
 *  one (a low slot may carry a high ratio at BRIGHT 1). */
static const gbreal BOWL_MODE[NPMAX] = {
	GBK(1.000000), GBK(1.000000), GBK(2.828427), GBK(2.828427),
	GBK(5.423261), GBK(5.423261), GBK(8.771267), GBK(8.771267),
	GBK(12.864414), GBK(12.864414), GBK(17.709263), GBK(17.709263),
	GBK(23.299460), GBK(23.299460), GBK(29.635986), GBK(29.635986)
};
/*  how far apart the two halves of each mode sit, as a fraction. A bowl's
    beat rate is this times the mode's own frequency, so the fundamental of a
    110 Hz bar beats at a fifth of a hertz and of the top bar at a hertz and a
    half - slow, which is what a bowl does - while the modes above it, being
    higher, shimmer rather than beat. A fixed rate in hertz is not available
    here and should not be: the ratio table is the instrument and knows no
    pitch, and a real bowl's split is a fraction of its frequency too. Eight
    numbers, because there are eight pairs, and they differ so that the beats
    do not all land together. */
static const gbreal BOWL_SPLIT[NPMAX / 2] = {
	GBK(0.0020), GBK(0.0031), GBK(0.0016), GBK(0.0043),
	GBK(0.0024), GBK(0.0036), GBK(0.0018), GBK(0.0047)
};
static const gbreal BELL_MODE[NPMAX] = {
	GBK(1.000000),   /* nominal: the note the key plays */
	GBK(0.500000),   /* prime, an octave under it       */
	GBK(0.600000),   /* tierce, a just minor third over the prime */
	GBK(0.250000),   /* hum, two octaves under the nominal */
	GBK(0.750000),   /* quint */
	GBK(1.250000),   /* deciem */
	GBK(1.333333),   /* undeciem */
	GBK(1.500000),   /* duodeciem */
	GBK(2.000000),   /* double octave */
	GBK(2.500000), GBK(2.666667), GBK(3.000000),
	GBK(4.000000), GBK(5.333333), GBK(6.000000), GBK(8.000000)
};
static const gbreal *VMODE[NVM] = {
	GONG_MODE, TINE_MODE, REED_MODE, VIBE_MODE, CELESTA_MODE,
	BOWL_MODE, BELL_MODE
};
/*  does this voice's series come in PAIRS? 0 for the five
    that were here, 1 for the Bowl. A paired voice has two differences: slot
    2m + 1 takes slot 2m's ratio times BOWL_SPLIT[m] whatever the ratio blend
    did, so the doublet holds at any STRANGE; and the level law counts MODES
    rather than slots, so the two halves of a mode are the same height but for
    PAIR_DB, which is what makes the beat deep. */
static const int VPAIR[NVM] = { 0, 0, 0, 0, 0, 1, 0 };
#define PAIR_DB GBK(1.5)       /* the quieter half of a split mode */
/* how far under the fundamental the first mode above it sits, how much
   further each mode above that loses, how much faster than the fundamental
   they all ring, and what the whole voice does to the DECAY knob. The Gong's
   row is LEV_DB twice over, which is the -6 dB a partial the instrument
   started with, written as the law the other four use. */
static const gbreal VLEV1[NVM] = { LEV_DB, GBK(3.0), GBK(0.0), GBK(12.0), GBK(2.0), GBK(2.0), GBK(1.0) };
static const gbreal VLEVD[NVM] = { LEV_DB, GBK(9.0), GBK(6.0), GBK(10.0), GBK(7.0), GBK(12.0), GBK(5.0) };
static const gbreal VPING[NVM] = { GBK(1.0), GBK(0.35), GBK(0.45), GBK(0.20), GBK(0.18), GBK(0.25), GBK(0.60) };
static const gbreal VDECF[NVM] = { GBK(1.0), GBK(1.0), GBK(0.85), GBK(1.30), GBK(0.45), GBK(4.00), GBK(2.00) };
/* and the per-sample part, which the voice bank below reads: does this
   model have a pickup, its input trim, how much of the strike's force
   becomes drive and how lopsided it gets at full force. Four columns and not
   five: there is no motor, so there is no motor depth. */
static const gbreal VMPK[NVM]  = { 0, 1, 1, 0, 0, 0, 0 };
static const gbreal VMPIN[NVM] = { GBK(0.45), GBK(0.45), GBK(0.40), GBK(0.45), GBK(0.45),
                                  GBK(0.45), GBK(0.45) };
static const gbreal VMPDR[NVM] = { 0, GBK(2.5), GBK(6.0), 0, 0, 0, 0 };
static const gbreal VMPAS[NVM] = { 0, GBK(0.2), GBK(0.5), 0, 0, 0, 0 };
static const char *VOICENAMES[NVM] = { "Gong", "Tine", "Reed", "Vibe",
                                       "Celesta", "Bowl", "Bell" };

static const gbreal GONG_DECF[NC] = { GBK(1.875), GBK(1.125), GBK(0.875), GBK(0.1875) };
static const gbreal CYCLE_PART_DB[NC] = { GBK(0.0), -GBK(3.0), -GBK(4.0), -GBK(12.0) };
static const char *CYCLE_PARTNAMES[NC] = { "gong", "kenong", "kempul",
                                           "kethuk" };
/* the tambura and the root ostinatos sit under the gongs, at the -12 dB a
   separate DRONE LEVEL would give them */
#define OST_DB (-GBK(6.0))

/* DIVTICKS, DIVNAMES, DIV_FREE, MS_LO and MS_HI are gb_divisions.h's, which
   is generated from gb_roll.js. Free sits AFTER the divisions on the two
   menus that are a division OR a number of milliseconds - last and not first,
   so every division keeps the index it has, which is what a saved record
   holds. */
#define ARP_RSEED  7703u
#define CYCLE_RSEED 3313u  /* CYCLE PROBABILITY's own stream */
/* DRUMS PROBABILITY's own stream, and the salt the kit
   is rolled off CYCLE's alloy with. 54321 is a number no cast can reach:
   roll_key indexes an alloy by key * 256 + partial over 32 bars, so the
   drums cannot collide with a bar. */
#define DRUM_RSEED 7919u
#define DRUM_SALT  54321u
/* The drums' three fixed numbers. The CR-78's kick is a bridged-T resonator
   being pinged, so the gate's corner sits a couple of octaves over its tune -
   enough to let the ping through and keep it woody - and the pitch falls back
   to the tune in about a fiftieth of a second. The hat's corner is up out of
   the way, because its colour is its own band. */
#define KICKCUTX  GBK(6.0)       /* the kick's gate corner, x its tune        */
#define HATCUT    GBK(12000.0)   /* the hat's gate corner, Hz                 */
#define KDROPMS   GBK(22.0)      /* how fast the kick's pitch drop falls back */
/* the two new voices, and the two kit-wide dials.
   Every one of these is a documented starting point and not a finding -
   nothing here can listen to a CR-78 - and every one is a single number. */
#define CLAPLO    GBK(800.0)     /* CLAP TONE's band: 800 Hz at 0 ...          */
#define CLAPHI    GBK(3000.0)    /* ... and 3 kHz at 1                         */
#define CLAP2     GBK(0.70)      /* the second hit, against the first          */
#define CLAPCUT   GBK(12000.0)   /* its gate corner, up out of the way         */
#define RIMCLKMS  GBK(1.2)       /* the rim's click, milliseconds              */
#define RIMCLK    GBK(0.35)      /* and how hard it is                         */
#define RAMP_DB   GBK(12.0)      /* RAMP at 1: the far end of the cycle, dB    */
/* and METAL: how many partials of the alloy each voice carries, and where
   they are drawn from. The counts are fixed: the clap is a burst of noise and
   has nothing to gong. */
#define MET_LEV1  GBK(13.0)      /* the first metal partial, dB under the hit  */
#define MET_LEVD  GBK(5.0)       /* and each one above it, dB further down     */
/* THE FLOOR UNDER A RINGING PARTIAL, which is what keeps the growth window
   out of NaN. Its factor is (a0 + lv)/a0, and a partial that has been
   decaying for long enough goes DENORMAL - a fast mode on a Tine at 2.5 s
   reaches 1e-300 inside fourteen seconds while the fundamental is still well
   above the dead floor and the voice is still live. That ratio is then
   infinity, the multiplier is infinity, and two samples later the voice is
   NaN, which shows up in a printed RMS. So a ring this far under the strike
   is lifted to exactly this far under it: the
   factor is bounded at 65536^(1/44) = 1.28 per sample, the window still
   ends on (a0 + lv) * d^N to the bit, and the step it costs is 1e-12 of
   the hit - 240 dB under it, a thousand times under the quietest thing a
   16-bit render can hold. */
/* Written out rather than as 1e-12, for the same reason DEAD_FLOOR is:
   tools/check_patch.py reads a plain decimal out of both layers and holds
   them to each other. */
#define GROW_FLOOR GBK(0.000000000001)
#define HOCK_RSEED 5171u
#define HOCK_JIT   GBK(0.08)     /* the answer is this much wrong, either way  */

/* a parameter change part way through a render, so that a control never
   touching a ringing voice can actually be tested: see
   tools/check_latch.py */
static double   FLIPAT = -1;
static const char *FLIPWHAT = "pluck";
static gbreal   FLIPTO = 1;

/* The tunings, as cents above the root, any number of notes per octave - the
   same table as in gb_roll.js, in the same order. The Indian sets are in just
   intonation at the standard shruti ratios; README.md gives the degree
   spelling of each. The last one is editable with --custom. */
typedef struct { const char *name; int n; gbreal c[MAXCENTS]; } Tuning;
static Tuning TUNINGS[] = {
	{ "Minor pentatonic",      5, { 0, 300, 500, 700, 1000 } },
	{ "Major pentatonic",      5, { 0, 200, 400, 700,  900 } },
	{ "Yo",                    5, { 0, 200, 500, 700,  900 } },
	{ "Hirajoshi",             5, { 0, 200, 300, 700,  800 } },
	{ "Egyptian / suspended",  5, { 0, 200, 500, 700, 1000 } },
	{ "Man Gong",              5, { 0, 300, 500, 800, 1000 } },
	{ "In-sen",                5, { 0, 100, 500, 700, 1000 } },
	{ "Iwato",                 5, { 0, 100, 500, 600, 1000 } },
	{ "Just minor pentatonic", 5, { 0, 316, 498, 702, 1018 } },
	{ "Just major pentatonic", 5, { 0, 204, 386, 702,  884 } },
	{ "Slendro",               5, { 0, 240, 480, 720,  960 } },
	{ "Pelog",                 7, { 0, 120, 270, 540,  670, 785, 950 } },
	{ "Major",                 7, { 0, 200, 400, 500, 700, 900, 1100 } },
	{ "Natural minor",         7, { 0, 200, 300, 500, 700, 800, 1000 } },
	{ "Dorian",                7, { 0, 200, 300, 500, 700, 900, 1000 } },
	{ "Chromatic",            12, { 0, 100, 200, 300, 400, 500, 600, 700,
	                                800, 900, 1000, 1100 } },
	{ "Bhairav",               7, { 0, GBK(111.73), GBK(386.31), GBK(498.04), GBK(701.96),
	                                GBK(813.69), GBK(1088.27) } },
	{ "Kafi",                  7, { 0, GBK(203.91), GBK(315.64), GBK(498.04), GBK(701.96),
	                                GBK(884.36), GBK(1017.60) } },
	{ "Bhimpalasi",            5, { 0, GBK(315.64), GBK(498.04), GBK(701.96), GBK(1017.60) } },
	{ "Yaman",                 7, { 0, GBK(203.91), GBK(386.31), GBK(590.22), GBK(701.96),
	                                GBK(884.36), GBK(1088.27) } },
	{ "Bhairavi",              7, { 0, GBK(111.73), GBK(315.64), GBK(498.04), GBK(701.96),
	                                GBK(813.69), GBK(1017.60) } },
	{ "Todi",                  7, { 0, GBK(111.73), GBK(315.64), GBK(590.22), GBK(701.96),
	                                GBK(813.69), GBK(1088.27) } },
	{ "Marwa",                 7, { 0, GBK(111.73), GBK(386.31), GBK(590.22), GBK(701.96),
	                                GBK(884.36), GBK(1088.27) } },
	{ "Custom (cents)",        5, { 0, 300, 500, 700, 1000 } }
};
#define NTUNING ((int)(sizeof TUNINGS / sizeof TUNINGS[0]))

/* five more layouts, APPENDED, so the four before them keep the positions a
   saved record holds. */
static const char *LAYOUTNAMES[] = { "centre", "fifths", "shuffle", "ladder",
                                     "fourths", "thirds", "zigzag", "spiral",
                                     "twins" };
#define NLAYOUT ((int)(sizeof LAYOUTNAMES / sizeof LAYOUTNAMES[0]))
/* the last two are APPENDED and not slotted in beside two-sine, because a
   menu position is a number a preset holds and bottle has to stay 10. They
   are Two-sine's family all the same, which is what the recipe says. */
static const char *WAVENAMES[NWAVE] = { "sine", "triangle", "soft square",
                                        "saw", "pulse", "half-sine",
                                        "folded sine", "noise-tinted sine",
                                        "metal", "two-sine", "bottle",
                                        "one rate", "+ centre" };
static const char *ARPNAMES[6] = { "off", "up", "down", "up-down", "random",
                                   "as played" };
/* LAYER's four. The octave is locked to the speed, so
   the menu says the speed and the README says the octave. */
static const char *LAYERNAMES[4] = { "off", "1/2", "1/4", "x2" };
/* every pattern is a table on the one engine. Iqa takes two positions
   because the two rhythms are two patterns, and anything added goes after
   what is here. */
static const char *CYCLENAMES[NCYCLE] = { "off", "gong", "tambura", "kotekan",
                                      "bell", "iqa maqsum", "iqa baladi",
                                      "ground", "chime",
                                      "thirds", "falling thirds", "triad",
                                      "alberti", "progression", "additive",
                                      "weave", "clave", "tresillo",
                                      "tintal", "toll", "rain" };
/* Every one of them answers by POSITION on the board, never by pitch, so
   each layout gives the same mode a different shape. THERE IS NO TRADE mode:
   it is the one that can stop the played note sounding, and at the factory
   STRANGE the note it hands over measures 18.8 dB from the one played - same
   bar, same level, and an alloy at an effective STRANGE of 0.043 makes it
   inaudible - so all it does is move every second note across the stereo
   field. All four that are here ANSWER the player, so AMOUNT is for all. */
static const char *HOCKNAMES[5] = { "off", "echo", "interlock", "shadow",
                                    "pair" };
enum { HOCK_OFF = 0, HOCK_ECHO, HOCK_INTERLOCK, HOCK_SHADOW, HOCK_PAIR };
static const int CENTRE[NK] = { 14, 12, 10, 8, 6, 4, 2, 0, 1, 3, 5, 7, 9, 11,
                                13, 15 };

#define R_LO GBK(1.5)
#define R_HI GBK(13.0)
#define OCT_MAX 3
#define FIFTH_CENTS GBK(700.0)
#define FIFTH_SLACK GBK(60.0)
#define FOURTH_CENTS GBK(500.0)

/* every cycle mode is a TABLE on one engine, so adding a
   pattern is adding a table and nothing else, and every pattern gets the same
   three properties for free - it retunes live, CYCLE PROBABILITY thins it,
   and RESET puts it back on its own first step.

   A row is { step, degree, octave, voice, dB }

     step    0-based position in this mode's own cycle
     degree  a scale degree: 1 the root, 5 the degree nearest a fifth, 8 the
             octave, anything else the scale's own nth note
     octave  octaves from the keys' root
     voice   0-7 into the CYCLE bank: 0-3 the tambura's four, 4-7 the gongs
             (4 the big gong, 5 kenong, 6 kempul, 7 kethuk)
     dB      this stroke's own level, under CYCLE LEVEL

   THE PITCH IS NOT IN THE TABLE: a row holds a degree and an octave and the
   engine looks the frequency up as the note fires, which is what lets a
   pattern retune under itself while it plays. */
typedef struct { int step, degree, octave, voice; gbreal db; } CRow;
typedef struct { const char *name; int len, sub, n; const CRow *rows; } CMode;

/* The colotomic cycle, as rounds 1.3 to 1.5 built it. Step 16 is the cycle's
   own downbeat, where the big gong falls, so it is step 0 here. */
static const CRow PAT_GONG[16] = {
	{  0, 1, -2, 4,   GBK(0.0) },
	{  0, 1, -1, 5,  -GBK(3.0) },
	{  4, 5, -1, 5,  -GBK(3.0) },
	{  8, 1, -1, 5,  -GBK(3.0) },
	{ 12, 5, -1, 5,  -GBK(3.0) },
	{  6, 5, -1, 6,  -GBK(4.0) },
	{ 10, 5, -1, 6,  -GBK(4.0) },
	{ 14, 5, -1, 6,  -GBK(4.0) },
	{  1, 1, -1, 7, -GBK(12.0) },
	{  3, 1, -1, 7, -GBK(12.0) },
	{  5, 1, -1, 7, -GBK(12.0) },
	{  7, 1, -1, 7, -GBK(12.0) },
	{  9, 1, -1, 7, -GBK(12.0) },
	{ 11, 1, -1, 7, -GBK(12.0) },
	{ 13, 1, -1, 7, -GBK(12.0) },
	{ 15, 1, -1, 7, -GBK(12.0) }
};
/* the tambura: four strings tuned Sa - Pa - Sa - Sa, strummed Pa first */
static const CRow PAT_TAMBURA[4] = {
	{ 0, 5, -1, 1, OST_DB },
	{ 1, 1, -1, 0, OST_DB },
	{ 2, 1, -1, 3, OST_DB },
	{ 3, 1, -2, 2, OST_DB }
};
/* the kotekan: two bars at twice the CYCLE RATE, degree 1 on the beat */
static const CRow PAT_KOTEKAN[2] = {
	{ 0, 1, -1, 0, OST_DB },
	{ 1, 5, -1, 1, OST_DB }
};
/* Bell: the West African twelve-pulse standard pattern, x.x.xx.x.x.x - seven
   strokes, on steps 1 3 5 6 8 10 12 of twelve - on the high gong, with the
   big gong on the cycle's downbeat under it. */
static const CRow PAT_BELL[8] = {
	{  0, 1, -2, 4, -GBK(3.0) },
	{  0, 1, -1, 7,  GBK(0.0) },
	{  2, 1, -1, 7,  GBK(0.0) },
	{  4, 1, -1, 7,  GBK(0.0) },
	{  5, 1, -1, 7,  GBK(0.0) },
	{  7, 1, -1, 7,  GBK(0.0) },
	{  9, 1, -1, 7,  GBK(0.0) },
	{ 11, 1, -1, 7,  GBK(0.0) }
};
/* Iqa: dum is degree 1 low on the big gong, tak the fifth or the octave high
   on the kethuk. Both patterns are the same five strokes of an eight-step bar
   - steps 1 2 4 5 7 - and differ only in the second, which is the whole
   difference between the two rhythms: maqsum takes a tak there, baladi a
   second dum. The bar's last tak takes the octave, which lifts it into its
   own repeat. */
static const CRow PAT_IQA_MAQSUM[5] = {
	{ 0, 1, -2, 4,  GBK(0.0) },
	{ 1, 5, -1, 7, -GBK(3.0) },
	{ 3, 5, -1, 7, -GBK(3.0) },
	{ 4, 1, -2, 4,  GBK(0.0) },
	{ 6, 8, -1, 7, -GBK(3.0) }
};
static const CRow PAT_IQA_BALADI[5] = {
	{ 0, 1, -2, 4,  GBK(0.0) },
	{ 1, 1, -2, 4,  GBK(0.0) },
	{ 3, 5, -1, 7, -GBK(3.0) },
	{ 4, 1, -2, 4,  GBK(0.0) },
	{ 6, 8, -1, 7, -GBK(3.0) }
};
/* Ground: an eight-step line on degrees 1 5 6 3 4 1 4 5, one note a step, two
   octaves below the keys, all on one voice - a ground bass is one player. */
static const CRow PAT_GROUND[8] = {
	{ 0, 1, -2, 0, GBK(0.0) },
	{ 1, 5, -2, 0, GBK(0.0) },
	{ 2, 6, -2, 0, GBK(0.0) },
	{ 3, 3, -2, 0, GBK(0.0) },
	{ 4, 4, -2, 0, GBK(0.0) },
	{ 5, 1, -2, 0, GBK(0.0) },
	{ 6, 4, -2, 0, GBK(0.0) },
	{ 7, 5, -2, 0, GBK(0.0) }
};
/* Chime: the four gong voices hold degrees 1, 3, 5 and 8 and are struck one a
   step in the order plain hunt on four puts them - eight rows before it comes
   round, so thirty-two steps to the cycle. Each voice keeps its own degree
   and its own decay, so the deep one rings under the pattern and the top one
   is short, which is what a ring of bells does. Built at boot from HUNT4,
   exactly as gb_roll.js builds it. */
static const int HUNT4[8][4] = {
	{ 0, 1, 2, 3 }, { 1, 0, 3, 2 }, { 1, 3, 0, 2 }, { 3, 1, 2, 0 },
	{ 3, 2, 1, 0 }, { 2, 3, 0, 1 }, { 2, 0, 3, 1 }, { 0, 2, 1, 3 }
};
static const int CHIME_DEG[4] = { 1, 3, 5, 8 };
static const gbreal CHIME_LEV[4] = { -GBK(6.0), -GBK(2.0), GBK(0.0), GBK(0.0) };
static CRow PAT_CHIME[32];

static void build_chime(void)
{
	int n;
	for (n = 0; n < 32; n++) {
		int b = HUNT4[(n / 4) % 8][n % 4];
		PAT_CHIME[n].step = n;
		PAT_CHIME[n].degree = CHIME_DEG[b];
		PAT_CHIME[n].octave = -1;
		PAT_CHIME[n].voice = 4 + b;
		PAT_CHIME[n].db = CHIME_LEV[b];
	}
}

/* ---- twelve more, all of them tables ----------------------------------
   The same engine and the same row shape, so every one of them follows the
   tuning live, thins under CYCLE PROBABILITY and starts on its own first
   step. Two definitions are used throughout: a THIRD is two scale steps, so
   the third above degree d is degree d + 2, and a TRIAD is d, d + 2, d + 4.
   A transcription of gb_roll.js, like everything here. */

/* broken thirds, climbing and falling: 1-3, 2-4 ... 6-8 and back down */
static CRow PAT_THIRDS[12];
static CRow PAT_THIRDS_DOWN[12];

static void build_thirds(CRow *rows, int down)
{
	int k;
	for (k = 0; k < 6; k++) {
		int lo = down ? (6 - k) : (k + 1), hi = lo + 2;
		int a = down ? hi : lo, b = down ? lo : hi;
		rows[2 * k].step = 2 * k;     rows[2 * k].degree = a;
		rows[2 * k].octave = -1;      rows[2 * k].voice = down ? 1 : 0;
		rows[2 * k].db = OST_DB;
		rows[2 * k + 1].step = 2 * k + 1; rows[2 * k + 1].degree = b;
		rows[2 * k + 1].octave = -1;  rows[2 * k + 1].voice = down ? 0 : 1;
		rows[2 * k + 1].db = OST_DB;
	}
}

/* a triad rolled upward, one note a step, each on its own string */
static const CRow PAT_TRIAD[4] = {
	{ 0, 1, -1, 0, OST_DB },
	{ 1, 3, -1, 1, OST_DB },
	{ 2, 5, -1, 2, OST_DB },
	{ 3, 8, -1, 3, OST_DB }
};
/* Alberti: 1-5-3-5, the fifth on the same string both times */
static const CRow PAT_ALBERTI[4] = {
	{ 0, 1, -1, 0, OST_DB },
	{ 1, 5, -1, 1, OST_DB },
	{ 2, 3, -1, 2, OST_DB },
	{ 3, 5, -1, 1, OST_DB }
};
/* rolled triads on 1, 6, 4, 5 - one chord to a group of four steps, rolled
   over three of them, two octaves down where a progression belongs */
static const int PROG_ROOTS[4] = { 1, 6, 4, 5 };
static CRow PAT_PROGRESSION[12];

static void build_progression(void)
{
	int c, j, n = 0;
	for (c = 0; c < 4; c++) {
		for (j = 0; j < 3; j++, n++) {
			PAT_PROGRESSION[n].step = 4 * c + j;
			PAT_PROGRESSION[n].degree = PROG_ROOTS[c] + 2 * j;
			PAT_PROGRESSION[n].octave = -2;
			PAT_PROGRESSION[n].voice = j;
			PAT_PROGRESSION[n].db = OST_DB;
		}
	}
}

/* 1-2, 1-2-3, 1-2-3-4, 1-2-3-4-5, then round: fourteen steps, each degree
   keeping its own gong */
static CRow PAT_ADDITIVE[14];

static void build_additive(void)
{
	int g, d, n = 0;
	for (g = 2; g <= 5; g++) {
		for (d = 1; d <= g; d++, n++) {
			PAT_ADDITIVE[n].step = n;
			PAT_ADDITIVE[n].degree = d;
			PAT_ADDITIVE[n].octave = -1;
			PAT_ADDITIVE[n].voice = (d - 1) % 4;
			PAT_ADDITIVE[n].db = OST_DB;
		}
	}
}

/* one twelve-beat melody split between two gongs, alternate notes each */
static const int WEAVE_DEG[12] = { 1, 2, 3, 5, 3, 2, 1, 5, 6, 5, 3, 2 };
static CRow PAT_WEAVE[12];

static void build_weave(void)
{
	int n;
	for (n = 0; n < 12; n++) {
		PAT_WEAVE[n].step = n;
		PAT_WEAVE[n].degree = WEAVE_DEG[n];
		PAT_WEAVE[n].octave = -1;
		PAT_WEAVE[n].voice = n % 2;
		PAT_WEAVE[n].db = OST_DB;
	}
}

/* son clave 3-2: hits on 1, 4, 7, 11, 13 of sixteen on the high gong, with
   the root under it on the downbeat */
static const int CLAVE_HITS[5] = { 0, 3, 6, 10, 12 };
static CRow PAT_CLAVE[6];

static void build_clave(void)
{
	int i;
	PAT_CLAVE[0].step = 0; PAT_CLAVE[0].degree = 1;
	PAT_CLAVE[0].octave = -2; PAT_CLAVE[0].voice = 4; PAT_CLAVE[0].db = GBK(0.0);
	for (i = 0; i < 5; i++) {
		PAT_CLAVE[i + 1].step = CLAVE_HITS[i];
		PAT_CLAVE[i + 1].degree = 1;
		PAT_CLAVE[i + 1].octave = -1;
		PAT_CLAVE[i + 1].voice = 7;
		PAT_CLAVE[i + 1].db = GBK(0.0);
	}
}

/* tresillo, 3+3+2: hits on 1, 4 and 7 of eight, one low gong each */
static const CRow PAT_TRESILLO[3] = {
	{ 0, 1, -2, 4,  GBK(0.0) },
	{ 3, 1, -1, 5, -GBK(3.0) },
	{ 6, 1, -1, 6, -GBK(3.0) }
};

/* tintal: sixteen beats in four groups of four, the big gong on 1, the high
   gong keeping the pulse, and the low gong silent through beats 9 to 12 -
   the khali, the empty section */
static const int TINTAL_LOW[6] = { 0, 2, 4, 6, 12, 14 };
static CRow PAT_TINTAL[23];

static void build_tintal(void)
{
	int i, n = 0;
	PAT_TINTAL[n].step = 0; PAT_TINTAL[n].degree = 1;
	PAT_TINTAL[n].octave = -2; PAT_TINTAL[n].voice = 4;
	PAT_TINTAL[n].db = GBK(0.0); n++;
	for (i = 0; i < 16; i++, n++) {
		PAT_TINTAL[n].step = i; PAT_TINTAL[n].degree = 1;
		PAT_TINTAL[n].octave = -1; PAT_TINTAL[n].voice = 7;
		PAT_TINTAL[n].db = -GBK(12.0);
	}
	for (i = 0; i < 6; i++, n++) {
		PAT_TINTAL[n].step = TINTAL_LOW[i]; PAT_TINTAL[n].degree = 1;
		PAT_TINTAL[n].octave = -1; PAT_TINTAL[n].voice = 5;
		PAT_TINTAL[n].db = -GBK(6.0);
	}
}

/* toll: one low gong a bar of four steps, the fifth answering on the next */
static const CRow PAT_TOLL[2] = {
	{ 0, 1, -2, 4,  GBK(0.0) },
	{ 4, 5, -2, 5, -GBK(3.0) }
};

/* Rain: sparse notes from the home triad at moments that sound random and
   are not - every one of them out of hash32 on a fixed seed, so the pattern
   is a TABLE built at boot rather than a generator running in the engine.
   That is the one mode of the twelve that did not fit as written; what it
   costs is that the rain comes round after sixty-four steps. See README. */
#define RAIN_SEED 20261016u
#define RAIN_LEN  64
static const int RAIN_DEG[3] = { 1, 3, 5 };
static CRow PAT_RAIN[RAIN_LEN];
static int  NRAIN = 0;

static void build_rain(void)
{
	int n;
	NRAIN = 0;
	for (n = 0; n < RAIN_LEN; n++) {
		gbreal u = (gbreal)hash32(RAIN_SEED, (uint32_t)n, 0u) / GBK(4294967296.0);
		if (u >= GBK(0.22)) { continue; }
		PAT_RAIN[NRAIN].step = n;
		PAT_RAIN[NRAIN].degree =
			RAIN_DEG[hash32(RAIN_SEED, (uint32_t)n, 1u) % 3u];
		PAT_RAIN[NRAIN].voice =
			(int)(hash32(RAIN_SEED, (uint32_t)n, 2u) % 4u);
		PAT_RAIN[NRAIN].octave =
			(hash32(RAIN_SEED, (uint32_t)n, 3u) % 2u) ? -1 : -2;
		PAT_RAIN[NRAIN].db =
			GBK(0.0) - (gbreal)(hash32(RAIN_SEED, (uint32_t)n, 4u) % 9u);
		NRAIN++;
	}
}

/* the modes, in menu order, Off first. Iqa takes two positions because the
   two rhythms are two patterns, and anything added goes AFTER what is here,
   so a saved record still means the mode it said. The generated ones' row
   counts are filled in by build_modes() below, because C wants a constant in
   an initialiser. */
static CMode CYCLE_MODES[NCYCLE] = {
	{ "off",         0,         0, 0,  NULL },
	{ "gong",        CYCLE_SIX, 1, 16, PAT_GONG },
	{ "tambura",     4,         1, 4,  PAT_TAMBURA },
	{ "kotekan",     2,         2, 2,  PAT_KOTEKAN },
	{ "bell",        12,        1, 8,  PAT_BELL },
	{ "iqa maqsum",  8,         1, 5,  PAT_IQA_MAQSUM },
	{ "iqa baladi",  8,         1, 5,  PAT_IQA_BALADI },
	{ "ground",      8,         1, 8,  PAT_GROUND },
	{ "chime",       32,        1, 32, PAT_CHIME },
	{ "thirds",      12,        1, 12, PAT_THIRDS },
	{ "falling thirds", 12,     1, 12, PAT_THIRDS_DOWN },
	{ "triad",       4,         1, 4,  PAT_TRIAD },
	{ "alberti",     4,         1, 4,  PAT_ALBERTI },
	{ "progression", 16,        1, 12, PAT_PROGRESSION },
	{ "additive",    14,        1, 14, PAT_ADDITIVE },
	{ "weave",       12,        1, 12, PAT_WEAVE },
	{ "clave",       16,        1, 6,  PAT_CLAVE },
	{ "tresillo",    8,         1, 3,  PAT_TRESILLO },
	{ "tintal",      16,        1, 23, PAT_TINTAL },
	{ "toll",        8,         1, 2,  PAT_TOLL },
	{ "rain",        RAIN_LEN,  1, 0,  PAT_RAIN }
};

static void build_modes(void)
{
	build_chime();
	build_thirds(PAT_THIRDS, 0);
	build_thirds(PAT_THIRDS_DOWN, 1);
	build_progression();
	build_additive();
	build_weave();
	build_clave();
	build_tintal();
	build_rain();
	CYCLE_MODES[20].n = NRAIN;
}

/* The two knob curves, in one place, as in gb_roll.js. */
static gbreal strange_curve(gbreal dial) { return dial * dial * dial; }
static gbreal strange_eff(void) { return strange_curve(SDIAL); }
static gbreal cycle_strange_eff(void) { return strange_curve(CSDIAL); }
/* SQUARED, not cubed. Cubed, everything HUMAN does sits in the top of the
   travel - at the middle of the dial it is an effective 0.125 and barely
   audible. */
static gbreal human_curve(gbreal dial) { return dial * dial; }
static gbreal human_eff(void) { return human_curve(HDIAL); }
static gbreal cycle_human_eff(void) { return human_curve(CHDIAL); }
static gbreal hock_human_eff(void) { return human_curve(HHDIAL); }

/* The DECAY knobs are exponential over 0.05 s to 8 s, so the short end - a
   tine rather than a bar - has as much of the travel as the long end. The
   dial is the knob; the number box is seconds either way. */
static gbreal decay_of_dial(gbreal dial)
{
	return DEC_LO * pow(DEC_HI / DEC_LO, dial < 0 ? 0 : (dial > 1 ? 1 : dial));
}

static gbreal dial_of_decay(gbreal sec)
{
	if (sec < DEC_LO) { sec = DEC_LO; }
	if (sec > DEC_HI) { sec = DEC_HI; }
	return log(sec / DEC_LO) / log(DEC_HI / DEC_LO);
}

static gbreal uni(uint32_t alloy, int key, int partial, int j)
{
	return (gbreal)hash32(alloy, (uint32_t)(key * 256 + partial), (uint32_t)j)
	       / GBK(4294967296.0);
}

static int cmpd(const void *a, const void *b)
{
	gbreal x = *(const gbreal *)a, y = *(const gbreal *)b;
	return (x < y) ? -1 : (x > y) ? 1 : 0;
}

/* physical position -> pitch index */
/* Five of the nine layouts are one rule with one number: step that many
   pitches a key, wrap at the top of the board, and if the wrap lands on a
   pitch already taken, take the next one up. For a step coprime with sixteen
   the bump never fires, so Fifths and Fourths are the plain modular walk; for
   a step that is not, it is what makes the walk reach all sixteen pitches
   instead of a half or a quarter of them. Written so that Fifths comes out of
   it entry for entry. */
static void stride_table(int *t, int step)
{
	int used[NK], i, p;
	for (i = 0; i < NK; i++) { used[i] = 0; }
	for (i = 0; i < NK; i++) {
		p = (i * step) % NK;
		while (used[p]) { p = (p + 1) % NK; }
		used[p] = 1;
		t[i] = p;
	}
}

static void layout_table(int *t)
{
	int i, j, tmp;
	if (LAYOUT == 0) {
		for (i = 0; i < NK; i++) { t[i] = CENTRE[i]; }
		return;
	}
	/* Fifths: three scale degrees a key, which is seven semitones from most
	   degrees of a five-note tuning. */
	if (LAYOUT == 1) { stride_table(t, 3); return; }
	/* Ladder: the plain climb, which is a stride of one. */
	if (LAYOUT == 3) { stride_table(t, 1); return; }
	/* Fourths: the circle of fourths, which is the circle of fifths walked
	   the other way - a stride of 13 is a stride of -3, so each key sits a
	   fifth BELOW the last, which is the same fourth above it an octave
	   down, and the wrap carries the board back up. */
	if (LAYOUT == 4) { stride_table(t, 13); return; }
	/* Thirds: two scale steps a key - a third in the seven-note tunings, so
	   three neighbouring keys are a triad there, and a fourth in the
	   five-note ones. */
	if (LAYOUT == 5) { stride_table(t, 2); return; }
	/* Zigzag: low, high, low, high - the bottom half of the board and the
	   top half interleaved. */
	if (LAYOUT == 6) { stride_table(t, 8); return; }
	/* Spiral: four groups of four keys, each climbing the board in four
	   steps and each starting one pitch above the last. */
	if (LAYOUT == 7) { stride_table(t, 4); return; }
	/* Twins: eight pitches climbing, each on two neighbouring keys. The one
	   layout that is NOT a permutation, and deliberately - the pair are the
	   same bar and the same pitch, and what differs is the pan and where
	   KEYTRACK puts the gate. */
	if (LAYOUT == 8) {
		for (i = 0; i < NK; i++) { t[i] = i / 2; }
		return;
	}
	/* shuffle: a permutation rolled from the alloy */
	for (i = 0; i < NK; i++) { t[i] = i; }
	for (i = NK - 1; i > 0; i--) {
		j = (int)((gbreal)hash32(ALLOY, 9973u, (uint32_t)i) / GBK(4294967296.0)
		          * (i + 1));
		tmp = t[i]; t[i] = t[j]; t[j] = tmp;
	}
}

/* which physical key holds pitch index p, or -1 if the board does not reach
   it. On eight of the nine layouts there is exactly one, because the board
   is a permutation of the sixteen pitches; on Twins there are two and this
   returns the LOWER, and half the pitches are not on the board at all and
   come back -1 - which is the answer the arpeggiator wants for an octave the
   board does not reach. */
static int pos_of_pitch(const int *map, int p)
{
	int i;
	if (p < 0) { return -1; }
	for (i = 0; i < NK; i++) { if (map[i] == p) { return i; } }
	return -1;
}

/* np is the partial count of the HALF this bar belongs to, passed in rather
   than read as a global: the two halves have their own counts. */
static void roll_key(uint32_t alloy, int key, gbreal dec1, gbreal s,
                     gbreal br,
                     gbreal *ratio, gbreal *level, gbreal *decay, int off,
                     int vm, int np)
{
	gbreal h[NPMAX], r[NPMAX], u1[NPMAX], u2[NPMAX], sr[NPMAX];
	int i, j, p, n = NPMAX - 1;

	/* what the whole voice does to the DECAY knob,
	   applied once so the fundamental and every mode keep their
	   proportions. Gong and Tine are 1.0, so neither moves. */
	dec1 = dec1 * VDECF[vm];
	ratio[off] = GBK(1.0);
	level[off] = GBK(1.0);
	decay[off] = dec1;

	for (i = 1; i < NPMAX; i++) {
		j = i - 1;
		p = i + 1;
		/* the home this slot is pulled towards: this voice model's own
		   mode series, which on the Gong is the harmonic series n + 1.
		   It is the one line of the roll that VOICE changes, and it is an
		   index into the model table rather than a branch per voice. */
		h[j] = VMODE[vm][i];
		(void)p;
		r[j] = exp(log(R_LO) + uni(alloy, key, p, 0) * (log(R_HI) - log(R_LO)));
		u1[j] = uni(alloy, key, p, 1);
		u2[j] = uni(alloy, key, p, 2);
	}
	/* BRIGHT: slot by slot, from the sorted order to the rolled one. Both
	   orders come off the same roll, so the dial moves which ratio sits in
	   which slot and never what the ratios are - the alloy is the alloy. At
	   0 this is the sorted list exactly, partial 16 the highest, which is
	   what SORT RATIOS did; at 1 it is the rolled list exactly. */
	memcpy(sr, r, sizeof(gbreal) * (size_t)n);
	qsort(sr, (size_t)n, sizeof(gbreal), cmpd);
	if (br <= 0) {
		memcpy(r, sr, sizeof(gbreal) * (size_t)n);
	} else if (br < 1) {
		for (i = 0; i < n; i++) {
			r[i] = exp(log(sr[i]) * (1 - br) + log(r[i]) * br);
		}
	}

	for (i = 1; i < NPMAX; i++) {
		gbreal rt, db, dt;
		j = i - 1;
		rt = pow(h[j], GBK(1.0) - s) * pow(r[j], s);     /* geometric, fixed */
		/*  A PAIRED VOICE. The odd slot of each pair is
		    the other half of the mode below it, so it is TIED to that slot's
		    ratio and not rolled on its own - otherwise STRANGE, whose spread
		    at the factory setting is some six per cent, swamps a split of a
		    few tenths of one and the beating simply is not there. The five
		    voices that were here have VPAIR 0 and go through the same
		    arithmetic they always did. */
		if (VPAIR[vm] && (i & 1)) {
			rt = ratio[off + i - 1] * (GBK(1.0) + BOWL_SPLIT[i / 2]);
		}
		ratio[off + i] = rt;

		/* the level law: the first mode above the fundamental sits VLEV1
		   down and every one above that loses VLEVD further */
		if (VPAIR[vm]) {
			/*  counted in MODES, not slots, so the two halves of one mode are
			    the same height but for PAIR_DB - which is what makes a bowl's
			    beat deep rather than a tremor on top of a steady tone. */
			int m = i / 2;
			db = (m == 0 ? GBK(0.0) : -(VLEV1[vm] + (m - 1) * VLEVD[vm]))
			     - ((i & 1) ? PAIR_DB : GBK(0.0))
			     + (u1[j] * 2 - 1) * LEV_JIT_DB;
		} else {
			db = -(VLEV1[vm] + (i - 1) * VLEVD[vm])
			     + (u1[j] * 2 - 1) * LEV_JIT_DB;
		}
		level[off + i] = (i < np) ? pow(GBK(10.0), db / GBK(20.0)) : GBK(0.0);

		/* and the ring: VPING is how much faster than the fundamental the
		   modes die, which is the ping at the attack */
		dt = (dec1 / rt) * VPING[vm]
		     * (1 + (u2[j] * 2 - 1) * DEC_JIT);
		decay[off + i] = dt > GBK(0.005) ? dt : GBK(0.005);
	}
}

/* ---- pitch ------------------------------------------------------------- */

static gbreal degree_of(int k)
{
	int n = TUNINGS[TUNING].n;
	return 12 * (k / n) + TUNINGS[TUNING].c[k % n] / GBK(100.0);
}

static gbreal note_of(int k) { return ROOT + 12 * OCT + degree_of(k); }

/* The drone's second note: the degree nearest a fifth, or - if the tuning has
   nothing within FIFTH_SLACK of one - the degree nearest a fourth, which is
   what a tambura player does in a raga with no Pa. Same rule as the js. */
static gbreal drone_fifth_semis(void)
{
	int i, n = TUNINGS[TUNING].n;
	gbreal best = 0, bestd = GBK(1e9), d;
	for (i = 0; i < n; i++) {
		d = fabs(TUNINGS[TUNING].c[i] - FIFTH_CENTS);
		if (d < bestd) { bestd = d; best = TUNINGS[TUNING].c[i]; }
	}
	if (bestd > FIFTH_SLACK) {
		bestd = GBK(1e9);
		for (i = 0; i < n; i++) {
			d = fabs(TUNINGS[TUNING].c[i] - FOURTH_CENTS);
			if (d < bestd) { bestd = d; best = TUNINGS[TUNING].c[i]; }
		}
	}
	return best / GBK(100.0);
}

static gbreal degree1_semis(void) { return TUNINGS[TUNING].c[0] / GBK(100.0); }

/* The gong's second pitch: the degree nearest a fifth, always. There is no
   switch between that and a strict degree 5 - the two agree on all thirteen
   five-note tunings and differ only where the strict reading is wrong. */
static gbreal degree5_semis(void)
{
	int i, n = TUNINGS[TUNING].n;
	gbreal best = TUNINGS[TUNING].c[0], bestd = GBK(1e9), d;
	for (i = 0; i < n; i++) {
		d = fabs(TUNINGS[TUNING].c[i] - FIFTH_CENTS);
		if (d < bestd) { bestd = d; best = TUNINGS[TUNING].c[i]; }
	}
	return best / GBK(100.0);
}

/* The four gong voices as MIDI notes: scale degrees, never notes, so the
   cycle retunes with TUNING and ROOT and ignores the octave buttons.

   THE BIG GONG IS NOT THREE OCTAVES BELOW THE BARS, which at the default root
   would be a fundamental of 13.75 Hz and inaudible. It sits one octave below
   the tambura, which is two below the bars, and the kenong, kempul and kethuk
   one octave above that. */
static gbreal cycle_note(int part, int fifth)
{
	/* the four colotomic gongs keep the octaves they
	   have always had - the big gong two below the root, the other three
	   one below - RELATIVE to CYCLE's own octave. */
	gbreal b = ROOT + GBK(12.0) * COCT;
	if (part == 0) { return b - 24 + degree1_semis(); }
	if (part == 1) {
		return b - 12 + (fifth ? degree5_semis() : degree1_semis());
	}
	if (part == 2) { return b - 12 + degree5_semis(); }
	return b - 12 + degree1_semis();
}

static gbreal tuning_hz(void) { return A432 ? GBK(432.0) : GBK(440.0); }

static gbreal freq_of(gbreal note)
{
	return tuning_hz() * pow(GBK(2.0), (note - 69) / GBK(12.0));
}

/* the six tables gen~ reads */
static GB_POOL gbreal tratio[NSLOT], tlevel[NSLOT], tdecay[NSLOT];
static GB_POOL gbreal tvfreq[NV], tpanL[NV], tpanR[NV];
/* where each voice sits on its row, 0 at the left end and 1 at the right,
   which is what KEYTRACK moves the gate's corner by. gb_vpan's third channel
   in the patch. It is a TABLE and not the voice's own slot number, because a
   slot number is the one thing about a voice that no control can move, and
   this has to travel with the strike. */
static GB_POOL gbreal tkpos[NV];
static GB_POOL int    MAP[NK];

static gbreal pan_of(int v)
{
	return GBK(0.5) + WIDTH * (GBK(0.08) + GBK(0.84) * ((gbreal)v / (NK - 1)) - GBK(0.5));
}

/* the hocket bank is one player in one place, and WIDTH pulls it to the
   centre with everything else */
static gbreal hock_pan_pos(void) { return GBK(0.5) + WIDTH * (HOCK_PAN - GBK(0.5)); }

static void strike(int v, gbreal g);

/* THE REBUILD, IN THREE SIZES, exactly as gb_roll.js's repan(), repitch()
   and build(). Running the whole roll for every control that touches a table
   is 1920 entries and some six thousand calls to exp, log, pow and the hash,
   and seven of those controls do not change a single ratio, level or decay:
   STEREO WIDTH, HOCKET PAN, ROOT, the two OCTAVEs, TUNING, 432 and the Custom
   cents box.

   In the C that is only waste. In Max it is a fault: this file's twin is
   a scheduler object in the low-priority queue, the shared clock's tick
   arrives there too, and a dragged dial sending thirty full rolls a second
   makes the ticks queue up and arrive in bursts - which collapses the
   accompaniment's clock strikes, because gen~ holds one pending strike per
   voice. The split is what prevents that, and this file carries it so that
   the two layers describe the same instrument, flip for flip, under
   tools/check_latch.py. */

/* WIDTH and HOCKET PAN: eighty numbers. pan_of() reads the physical slot
   and WIDTH; hock_pan_pos() reads HOCK_PAN and WIDTH. Neither reads the
   layout, the tuning or the roll - and tkpos is not here, because no
   control can move a slot number. */
/* THE EUCLIDEAN FIGURE. Hits spread as evenly as whole
   steps allow, which for k hits in n steps is the classic one line: step j
   carries a hit when (j * k) mod n is under k - four operations with no
   table, which is what the device wants.

   That line is the Bresenham form, not Bjorklund's algorithm, and the two
   agree UP TO ROTATION. Up to rotation is all that is needed, because the
   rotation is a knob - so the figure here IS Toussaint's own, at some
   rotation, and tools/parity.py holds Bjorklund's construction and checks all
   120 figures the two knobs can reach against it. 3 in 8 comes out x..x..x.,
   the tresillo; 4 in 16 comes out x...x...x...x.... rot is where the figure
   starts.

   ROTATE IS THE PLAYER'S: nothing rolls it, the kit's own RECAST never
   touches it, and so the only thing between the two knobs and the figure that
   is heard is this one line. Any rotation is a figure, so nothing clamps
   ROTATE to STEPS - the modulo above is the whole of it.

   No figure is stored and none is displayed: the knobs are HITS, STEPS and
   ROTATE, and the figure is heard, not seen. */
static int euclid(int j, int hits, int steps, int rot)
{
	int i;
	if (hits <= 0 || steps <= 0) { return 0; }
	if (hits >= steps) { return 1; }
	i = (j + rot) % steps;
	if (i < 0) { i += steps; }
	return ((i * hits) % steps) < hits;
}

/* HAT TONE and CLAP TONE, through their curves: the hat 3.5 kHz at 0 and
   11 kHz at 1, the clap 800 Hz at 0 and 3 kHz at 1 - lower and broader,
   because a clap is a hand and not a cymbal. */
static gbreal hat_centre(void)
{
	return GBK(3500.0) * pow(GBK(11000.0) / GBK(3500.0), HAT_TONE);
}

static gbreal clap_centre(void)
{
	return CLAPLO * pow(CLAPHI / CLAPLO, CLAP_TONE);
}

/* the kit's draws come off the KIT'S OWN alloy, and not CYCLE's: a kit with
   its own RECAST button wants its own cast, so CYCLE's RECAST does not reach
   it. */
static gbreal drum_draw(int stream)
{
	return (gbreal)hash32(DRUM_ALLOY, DRUM_SALT, (uint32_t)stream)
	       / GBK(4294967296.0);
}

/* how many partials of the alloy each voice carries at METAL 1, and where
   they are drawn from - as a multiple of that voice's OWN pitch, which for
   the hat is the centre of its noise band. The ranges are per voice because
   the voices are decades apart: 2.2 to 9 times a 62 Hz kick is a metal
   thunk at 136 to 560 Hz, and the same multiple of a 7 kHz hat would be
   nothing at all, because all of it would be over the fold. */
static const int    MET_N[NDR]  = { 3, 5, 0, 2 };
static const gbreal MET_LO[NDR] = { GBK(2.2), GBK(0.22), 0, GBK(1.3) };
static const gbreal MET_HI[NDR] = { GBK(9.0), GBK(1.10), 0, GBK(4.2) };

/* that voice's own DECAY knob, with the kit's scatter on it. The four knobs
   are four different quantities - a kick rings ten times as long as a rim -
   so they are four numbers and not an array with a law over it. */
static gbreal drum_dec(int vd)
{
	gbreal knob = (vd == 0) ? KICK_DEC
	            : (vd == 1) ? HAT_DEC
	            : (vd == 2) ? CLAP_DEC : RIM_DEC;
	return knob * DR_DEC[vd];
}

/* WHAT THE KIT'S RECAST DECIDES. Sound only: the scatter on each of the four
   rings, the kick's pitch drop, the hat's band and the clap's, the gap
   between the clap's two hits, the rim's tone and the weight of its click -
   and every METAL partial the four of them carry. It does NOT decide HITS,
   STEPS or ROTATE: the figure is the player's and does not move.

   The streams are fixed so that this file, gb_roll.js and the device all
   roll the same kit off the same alloy. 0 to 11 are the sounds; the METAL
   partials start at 20, three streams each, blocked ten to a voice, so
   adding a partial to one voice never moves another voice's draws. */
static void kit_roll(void)
{
	int vd, i;
	/* the four rings, a fifth either way around their knobs */
	for (vd = 0; vd < NDR; vd++) {
		DR_DEC[vd] = GBK(0.8) + drum_draw(vd) * GBK(0.4);
	}
	/* the kick's pitch drop: how far above its tune the ping starts, 2% to
	   9%. A CR-78 kick is a resonator being hit, and what that sounds like
	   is a pitch that falls as the strike's energy leaves it. */
	DR_KDROP = GBK(0.02) + drum_draw(4) * GBK(0.07);
	/* the hat's band: TONE sets the centre and RECAST moves it a fifth of
	   an octave either way and chooses how wide it is - a narrow band is a
	   ting and a wide one is paper. */
	DR_HCF = hat_centre() * pow(GBK(2.0), (drum_draw(5) - GBK(0.5)) * GBK(0.4));
	DR_HQ = GBK(1.1) + drum_draw(6) * GBK(2.6);
	/* the clap's, the same way but WIDER: a clap is a broad noise, so its Q
	   stays under the hat's and its centre moves further. */
	DR_CCF = clap_centre() * pow(GBK(2.0), (drum_draw(7) - GBK(0.5)) * GBK(0.5));
	DR_CQ = GBK(0.7) + drum_draw(8) * GBK(1.1);
	/* and how far apart its two hits are: 7 to 17 ms. Under about 5 ms the
	   two stop being two and become one longer burst; over about 25 ms they
	   stop being a clap and become two claps. */
	DR_CGAP = GBK(7.0) + drum_draw(9) * GBK(10.0);
	/* the rim: a semitone's worth of scatter on its tone, and a third
	   either way on how hard the click is */
	DR_RTUNE = pow(GBK(2.0), (drum_draw(10) - GBK(0.5)) * GBK(0.17));
	DR_RCLK = GBK(0.7) + drum_draw(11) * GBK(0.6);
	/* THE METAL. A ratio well off any harmonic, a level under the plain
	   sound, and a ring longer than it - which is what a struck piece of
	   metal does that a drum skin does not. */
	for (vd = 0; vd < NDR; vd++) {
		for (i = 0; i < MET_N[vd]; i++) {
			int st = 20 + vd * 10 + i * 3;
			DR_MRAT[vd][i] = MET_LO[vd]
			                 + drum_draw(st) * (MET_HI[vd] - MET_LO[vd]);
			DR_MLEV[vd][i] = pow(GBK(10.0), -(MET_LEV1 + i * MET_LEVD) / GBK(20.0))
			                 * (GBK(0.7) + drum_draw(st + 1) * GBK(0.6));
			DR_MDEC[vd][i] = GBK(1.5) + drum_draw(st + 2) * GBK(4.5);
		}
	}
}

static void re_pan(void)
{
	gbreal hp = hock_pan_pos();
	int v;
	for (v = 0; v < NK; v++) {
		gbreal pan = pan_of(v);
		tpanL[KEY0 + v] = cos(pan * M_PI / 2);
		tpanR[KEY0 + v] = sin(pan * M_PI / 2);
	}
	for (v = 0; v < ND + NC; v++) {
		tpanL[DRONE0 + v] = cos(M_PI / 4);
		tpanR[DRONE0 + v] = sin(M_PI / 4);
	}
	for (v = 0; v < NH; v++) {
		tpanL[HOCK0 + v] = cos(hp * M_PI / 2);
		tpanR[HOCK0 + v] = sin(hp * M_PI / 2);
	}
	/* the drums are centred, like the accompaniment they are part of,
	   and WIDTH cannot move them. The LAYER's two are in this loop for the
	   same reason - they are accompaniment, like the CYCLE voices they are
	   cast from - and what every layer strike re-points is the pitch and the
	   place on the row, exactly as cycle_key() re-points the borrowed
	   string. */
	for (v = 0; v < NDR + NLY; v++) {
		tpanL[DRUM0 + v] = cos(M_PI / 4);
		tpanR[DRUM0 + v] = sin(M_PI / 4);
	}
}

/* ROOT, both octaves, TUNING, 432 and --custom: forty fundamentals and not
   one entry of the roll. roll_key() is not even given the pitch. */
static void re_pitch(void)
{
	gbreal dn[ND];
	gbreal b = ROOT + GBK(12.0) * COCT, r = b - 12;
	int v;
	layout_table(MAP);
	dn[0] = r;
	dn[1] = r + drone_fifth_semis();
	dn[2] = b - 24;
	dn[3] = r;
	for (v = 0; v < NK; v++) { tvfreq[KEY0 + v] = freq_of(note_of(MAP[v])); }
	for (v = 0; v < ND; v++) { tvfreq[DRONE0 + v] = freq_of(dn[v]); }
	for (v = 0; v < NC; v++) {
		tvfreq[CYCLE0 + v] = freq_of(cycle_note(v, 0));
	}
	for (v = 0; v < NH; v++) { tvfreq[HOCK0 + v] = freq_of(note_of(MAP[v])); }
	/* and the drums, which are the one part of the instrument that
	   ignores ROOT, TUNING, 432 and both octaves. KICK TUNE and RIM TUNE are
	   frequencies. The hat and the clap have no pitch of their own - their
	   sound is a band of noise - but their slots hold the CENTRE of that band
	   rather than 0, because METAL's partials hang off whatever pitch the
	   voice has, and for those two that is where their noise sits. At METAL 0
	   nothing reads either number. */
	tvfreq[KICKV] = KICK_TUNE;
	tvfreq[HATV] = DR_HCF;
	tvfreq[CLAPV] = DR_CCF;
	tvfreq[RIMV] = RIM_TUNE * DR_RTUNE;
}

static void build_tables(void)
{
	int v;

	layout_table(MAP);

	for (v = 0; v < NK; v++) {
		int k = MAP[v];
		roll_key(ALLOY, (int)STRIKE_CAST + k, DECAY1, strange_eff(), BRIGHT,
		         tratio, tlevel, tdecay, (KEY0 + v) * NPMAX, VOICE, NP);
		tkpos[KEY0 + v] = (gbreal)v / (NK - 1);
	}
	/* CYCLE is the same sixteen bars as STRIKE, cast from CYCLE's own alloy
	   at CYCLE's own cast, with its own STRANGE and its own DECAY: one
	   shape, used twice. */
	for (v = 0; v < ND; v++) {
		roll_key(CYCLE_ALLOY, (int)CYCLE_CAST + v, CDECAY1,
		         cycle_strange_eff(), BRIGHT2,
		         tratio, tlevel, tdecay, (DRONE0 + v) * NPMAX, VOICE2,
		         NP2);
		tkpos[DRONE0 + v] = (gbreal)v / (ND + NC - 1);
	}
	for (v = 0; v < NC; v++) {
		roll_key(CYCLE_ALLOY, (int)CYCLE_CAST + ND + v,
		         CDECAY1 * GONG_DECF[v],
		         cycle_strange_eff(), BRIGHT2, tratio, tlevel, tdecay,
		         (CYCLE0 + v) * NPMAX, VOICE2, NP2);
		tkpos[CYCLE0 + v] = (gbreal)(ND + v) / (ND + NC - 1);
	}
	for (v = 0; v < NH; v++) {
		int k = MAP[v];
		/* the second player plays STRIKE's part, so it has STRIKE's count */
		roll_key(HOCK_ALLOY, (int)STRIKE_CAST + k, DECAY1, strange_eff(),
		         BRIGHT, tratio, tlevel, tdecay, (HOCK0 + v) * NPMAX, VOICE,
		         NP);
		tkpos[HOCK0 + v] = (gbreal)v / (NH - 1);
	}
	/* the kit's four voices. Partial 0 is the plain sound - ratio 1, level 1 and that
	   voice's own DECAY knob with the kit's scatter on it - and there is no
	   roll in it, because a CR-78 has no alloy. The kick's partial is the
	   sine its gate shapes and the rim's is the tone under its click; the
	   hat's and the clap's are only an envelope, because their sound is
	   bandpassed noise where the wavetable read would be.

	   METAL fills the slots above it: MET_N[v] partials of the kit's own
	   alloy, inharmonic by construction, at MET_LEV1 dB under the hit and
	   MET_LEVD further down each, ringing longer than the plain sound. At
	   METAL 0 every one of those levels is exactly 0 and the count the strike
	   uses is 1, so the kit is the plain CR-78 sound to the bit. */
	kit_roll();
	for (v = 0; v < NDR; v++) {
		int j;
		gbreal dec = drum_dec(v);
		for (j = 0; j < NPMAX; j++) {
			int k = (DRUM0 + v) * NPMAX + j;
			int m = j - 1;
			int on = (j > 0 && m < MET_N[v]);
			tratio[k] = (j == 0) ? GBK(1.0) : (on ? DR_MRAT[v][m] : GBK(0.0));
			tlevel[k] = (j == 0) ? GBK(1.0)
			                     : (on ? DR_MLEV[v][m] * DRUM_METAL : GBK(0.0));
			tdecay[k] = (on ? dec * DR_MDEC[v][m] : dec);
		}
		/* no keytrack on a drum: it sits in the middle of its own row */
		tkpos[DRUM0 + v] = GBK(0.5);
	}
	/* and the LAYER's two, which every layer strike
	   re-casts for itself - this is only so that every slot of the six
	   tables has a number in it from the first build, and a decay of 1 so
	   that a strike before any recast cannot divide by zero. */
	for (v = 0; v < NLY; v++) {
		int j;
		for (j = 0; j < NPMAX; j++) {
			int k = (LAYER0 + v) * NPMAX + j;
			tratio[k] = GBK(0.0);
			tlevel[k] = GBK(0.0);
			tdecay[k] = GBK(1.0);
		}
		tkpos[LAYER0 + v] = GBK(0.5);
	}
	/* and then the two small ones, so that every pan and every fundamental
	   is written by the one piece of code that owns it */
	re_pitch();
	re_pan();
}

/* One voice, re-cast and re-pointed on its own, which
   is what lets the ACCOMPANYING half be played from the keyboard: the voice
   is given the bar, the pitch, the place on the row and the pan of the key
   that was pressed, and then struck. It borrows CYCLE's first string,
   because the half has eight voices and no spare one; the next control
   change rolls the string back, because build_tables writes the whole
   table. The js does exactly this in recastOne/ckey. */
/* this strike's draws, rolled at ISSUE time. The
   accompanying half's borrowed voice is struck from cycle_key() here,
   which is a long way above the issue side of the file. */
static void issue_draws(int v);

static void cycle_key(int pos, gbreal g)
{
	int k;
	if (pos < 0 || pos >= NK) { return; }
	k = MAP[pos];
	roll_key(CYCLE_ALLOY, (int)CYCLE_CAST + k, CDECAY1, cycle_strange_eff(),
	         BRIGHT2, tratio, tlevel, tdecay, DRONE0 * NPMAX, VOICE2, NP2);
	tvfreq[DRONE0] = freq_of(note_of(k));
	tpanL[DRONE0] = cos(pan_of(pos) * M_PI / 2);
	tpanR[DRONE0] = sin(pan_of(pos) * M_PI / 2);
	tkpos[DRONE0] = (gbreal)pos / (NK - 1);
	/* ckey() in gb_roll.js goes out through
	   strikeVoice(), so it rolls this strike's draws like any other. */
	issue_draws(DRONE0);
	strike(DRONE0, g);
}

/* one note of the LAYER. Cast, pitched and struck like
   CYCLE's own bars - CYCLE's alloy, cast, STRANGE, BRIGHT, DECAY, VOICE and
   partial count - so it plays THROUGH the CYCLE half's voice and nothing is
   built for its sound.

   An octave here is 12 semitones, which on this instrument is also exactly
   a pitch index a whole tuning further along: degree_of(k + n) is
   degree_of(k) + 12 for every tuning, so the two readings of OCTAVES agree
   and this can transpose the note rather than look up a key that may not
   exist on the board. */
static void layer_strike(int pos, int pitch, gbreal g, int octs, gbreal ms);
static gbreal tick_ms(void);

/* ---- the voice bank: transcription of the gen~ codebox ----------------- */

/*  METAL, PRE-FILTERED.
 *
 *  Metal is a sine with a little 7th and a little 11th in it (METAL7, METAL11),
 *  so partial five of a Metal gong puts energy at 35 and 55 times the key's
 *  fundamental. The gate is what tames that; fold the gate into the strike and
 *  the 7th and the 11th arrive unfiltered, which makes Gong + Metal the
 *  furthest a pooled render can land from the gated one.
 *
 *  So: a few versions of the Metal table with those two harmonics already
 *  quietened, one picked per partial at the strike from where CUTOFF and
 *  KEYTRACK have put the corner relative to THAT PARTIAL.
 *
 *  The index is w, the partial's own frequency as a multiple of the corner -
 *  the same number pool_lpmag() divides by - on a one-octave grid from 1/64 to
 *  2, which is the whole range over which the 7th goes from untouched to 40 dB
 *  down. Eight bands.
 *
 *  THE ONE APPROXIMATION INSIDE THE APPROXIMATION, and it is worth naming: a
 *  band knows w and not the partial's absolute frequency, so it has to take
 *  the harmonics' gains as the ANALOGUE two-pole response at 7w and 11w. The
 *  real gate is a discrete filter and a harmonic above Nyquist does not sit at
 *  11f at all - it aliases down and the gate attenuates it less. The two agree
 *  while the partial is low and part company above a few kHz, where 35f and
 *  55f are tens of kHz. Making the bank right there would need an index of two
 *  numbers, not one, which is a bank of banks; the exact answer with no bank at
 *  all is two extra table reads a partial - the 7th and the 11th as tables of
 *  their own, with a gain each. */
#ifndef GB_METBANDS
#define GB_METBANDS 8
#endif
/*  GB_METFIX: 0 renders the pool with Metal's 7th and 11th unfiltered; 1
    picks a pre-filtered band per partial. Off by default so the two can be
    rendered from one source and the pool's own numbers are not quietly
    changed under a comparison. */
#ifndef GB_METFIX
#define GB_METFIX 0
#endif
#define MET_WLO GBK(0.015625)          /* the lowest band's w: 1/64 */
#if GB_POOLRENDER
#define NWTAB (NWAVE + GB_METBANDS)
#else
#define NWTAB NWAVE
#endif
static GB_POOL gbreal wavetab[NWTAB][WLEN + 1];
#if GB_POOLRENDER
/*  which table each SLOT reads. It is the voice's wave for everything but a
    pre-filtered Metal partial, and it is per slot because the whole point is
    that two partials of one gong want different tables. */
static GB_POOL unsigned char wsel[NSLOT];
#endif
static GB_POOL gbreal gtab[NGTAB + 1];
/*  TRUNCATE, BECAUSE FLOOR CANNOT DIFFER HERE.
 *
 *  clang compiles floor() to seven instructions - truncate, convert back, build
 *  -1.0, add, compare, select, subtract - because it must return the lower
 *  integer for a NEGATIVE argument. Every phase in this loop is the sum of a
 *  phase in [0, 1) and an increment that cannot be negative: inc is f / SR with
 *  f = f0 * tratio and both positive, inc2 is f * th / SR with th positive
 *  (TWOCENTS is 10, so th = (2^(10/2400) - 2^(-10/2400)) / 2 > 0), and One
 *  rate's is TWOHZ / 2 / SR. So the argument is never negative, truncation IS
 *  floor, and this is bit-identical rather than merely close - the gate says so,
 *  38 of 38.
 *
 *  The cast is to int, so it is good to 2^31 turns a sample; the highest
 *  increment the instrument can reach is a partial a little above the fold,
 *  which is under two. */
#define GB_TRUNC(x) ((gbreal)(int)(x))

/*  THE PHASE AS AN INTEGER.
 *
 *  A float phase costs four float operations and four conversions a partial
 *  just to stay in [0, 1) and find its place in the table: add, truncate,
 *  convert back, subtract, multiply by WLEN, truncate, convert back, subtract.
 *  A 32-bit phase costs an ADD - the wrap is the register overflowing, and it
 *  is free - a shift for the table index, and a mask and one conversion for the
 *  fraction. It also deletes the longest run of the dependency chain, which is
 *  what actually holds this loop back.
 *
 *  It is NOT bit-identical and cannot be: a 32-bit phase has more resolution
 *  than a float's 24-bit mantissa, so it is a DIFFERENT number, slightly more
 *  accurate. A/B pairs rather than a gate, and the gate keeps the float engine
 *  as its reference.
 *
 *  AND IT CANNOT BE WRITTEN IN gen~. gen/gb_voices.gen.txt is the Max layer and
 *  a gen~ codebox has no bitwise operators at all - no shift, no mask - so the
 *  index and the fraction cannot be taken out of an integer phase there. That
 *  is why this is a build switch and not the engine: with it off, which is the
 *  default, Max and the device compute the same phase the same way. With it on,
 *  the device is the only layer that can follow. */
#ifndef GB_INT_PHASE
#define GB_INT_PHASE 0        /* off unless a build asks: Max and gen~ cannot follow it */
#endif
#if GB_INT_PHASE
typedef uint32_t gbphase;
#define GB_WLOG2 (WLEN == 32 ? 5 : WLEN == 64 ? 6 : WLEN == 128 ? 7 \
                : WLEN == 256 ? 8 : WLEN == 512 ? 9 : WLEN == 1024 ? 10 \
                : WLEN == 2048 ? 11 : WLEN == 4096 ? 12 : WLEN == 8192 ? 13 : 0)
/*  AND CHECKED AT BUILD TIME, because getting it wrong is silent and total:
    the first version of this topped out at 1024 and the file's own default is
    4096, so every table index came out four cells coarse and the instrument
    rendered a different sound, not a slightly different one. A negative array
    size is the C99 way to fail a build on a constant. */
typedef char gb_wlog2_matches_wlen[((1 << GB_WLOG2) == WLEN) ? 1 : -1];
/*  turns -> phase. Only the fraction of a turn means anything, and a partial
    above the fold can have an increment over 1, so the truncation is needed. */
#define PH_SET(x)     ((gbphase)(((gbreal)(x) - GB_TRUNC((gbreal)(x))) * GBK(4294967296.0)))
#define PH_TURNS(p)   ((gbreal)(p) * GBK(2.3283064365386963e-10))
#define PH_IDX(p)     ((int)((p) >> (32 - GB_WLOG2)))
/*  the fraction inside a table cell, to 24 bits - which is all a float lerp can
    carry anyway. The shift down by 8 keeps it under 2^24 so the conversion is a
    plain signed itof and not an unsigned sequence. */
#define PH_FRAC(p)    ((gbreal)(((p) << GB_WLOG2) >> 8) * GBK(5.9604644775390625e-08))
/*  the three the partial loop actually runs: an add that wraps itself, a
    shift, and a mask with one conversion */
#define PH_STEP(p, i)  ((gbphase)((p) + (i)))
#define PH_INDEX(p)    PH_IDX(p)
#define PH_FRACT(p)    PH_FRAC(p)
#else
typedef gbreal gbphase;
#define PH_SET(x)     ((gbphase)(x))
#define PH_TURNS(p)   (p)
/*  the float phase, written as the same three steps so the body is one body
    either way: add and wrap by truncation, then split into cell and fraction */
#define PH_STEP(p, i)  ((p) + (i) - GB_TRUNC((p) + (i)))
#define PH_INDEX(p)    ((int)((p) * WLEN))
#define PH_FRACT(p)    ((p) * WLEN - (gbreal)(int)((p) * WLEN))
#endif
static GB_POOL gbphase ph[NSLOT], inc[NSLOT];
static GB_POOL gbreal amp[NSLOT], dmul[NSLOT];
/* the PLAIN decay multiplier, to be copied back over
   dmul[] on the sample the strike's growth window ends. On a cold strike the
   two hold the same number and the copy is a no-op. */
static GB_POOL gbreal amul[NSLOT];
static GB_POOL gbreal ph2[NSLOT], inc2[NSLOT];
/*  WHICH PARTIALS ARE STILL WORTH RUNNING.
    plist holds, per voice, the slots still above the floor, in the order they were
    struck in; vna is how many. A partial that has fallen DEAD_FLOOR (-96.33 dB)
    below the level the strike put into this voice's fundamental is dropped from the
    list and stops costing anything at all - no envelope multiply, no phase advance,
    no table read. Slot 0 is never dropped: it is the fundamental, it is the last to
    die, it is what the voice's own reclaim is measured on, and it is where the hat
    and the clap keep their envelope.

    A dropped slot keeps its amplitude and its phase exactly where they were, so a
    re-strike finds a RINGING slot and goes on from it rather than starting it cold
    - which is why the list holds indices instead of the loop simply counting
    down. */
static GB_POOL unsigned char plist[NSLOT];
/*  THE WAKE. A retired slot is out of the partial loop, so neither its envelope
    NOR ITS OSCILLATOR advances: it stops where it stopped, and before this it
    woke on a re-strike with a phase thousands of cycles stale. Measured, that
    was the whole of why a re-strike onto a gong with retired partials differed
    from one without by -4 to -13 dB while its amplitudes agreed to
    0.02 dB. vret is the sample each slot retired on, 0 for a
    slot that is running, and the strike advances a woken slot by the turns it
    missed. 736 longs, under 3 KB. */
static GB_POOL long vret[NSLOT];
static long samp_now = 0;       /* samples rendered since gb_init */
static long blk_base = 0;       /* the absolute sample THIS block starts on */
static GB_POOL int    vna[NV], vpct[NV];
static GB_POOL gbreal vatk[NV], vbur[NV], vnoi[NV], vpl[NV], vpr[NV];
static GB_POOL gbreal vramp[NV], vsw[NV];
static GB_POOL int    vnp[NV], vwave[NV];
/*  WHICH VOICES ARE SOUNDING, in ascending order.
    The per-sample loop used to walk all NV slots whether or not anything was in
    them. A slot with no partials still cost two table reads (vpl, vpr), two
    multiplies by a zero sum, two adds into the mix and the three group tests
    below them - and on the FM-1, where sixteen of the forty-six are keys and the
    rest wait for drones, chords, hockets, drums and layers that the firmware does
    not offer yet, that was thirty slots of nothing, 44,117 times a second. It
    measured at 29 % of one audio block: SIXTY PER CENT of the whole silent floor,
    which is what stopped the chip at three gongs.

    The answer is not to make the table smaller - those slots are the instrument's
    future, and a drone added later must sound the day it is added. It is to stop
    walking the table. A voice joins this list when it is struck and leaves it when
    the reclaim takes its partials away, so the cost follows what is RINGING and
    never what is DECLARED, which is as true of a drone as it is of a key.

    Bit-identical, and the gate proves it rather than this comment: a slot with no
    partials contributes s = 0, so vsl and vsr are exactly zero and every sum it
    reached - L, R, cycm, drmm - is unchanged by leaving it out. The order stays
    ascending so that the floating-point sum is formed in the same order as before,
    which is the part that would NOT survive reordering. */
static GB_POOL int    live[NV];
static int            nlive = 0;

/*  THE CAP ON HOW MANY GONGS RING AT ONCE.
    The FM-1 cannot carry sixteen. One setting says how many of the sixteen keys
    may ring together; all sixteen keys still play, and a strike past the cap takes
    the room it needs from a gong already ringing instead of overrunning the audio
    block - an overrun sounds like a fault rather than a limit. The order is: a
    gong that has gone silent but not yet been reclaimed goes first, then the
    quietest, then the oldest.

    It is STOLEN, not cut. A gong dropped in one sample is a click as loud as the
    gong was, so the victim is faded out over STEALMS and reclaimed when it reaches
    zero - long enough not to click, short enough that the room is there before the
    new gong has any level of its own.

    ZERO IS NO CAP, and that is the default, so the reference build, the Max
    instrument and the bit-identical gate are the program they were. The firmware
    asks for eight. Below the cap the fade never runs: vfade sits at exactly 1 and
    the branch below is not taken, so the samples are the samples. */
#define STEALMS   GBK(4.0)      /* 2 to 5 ms is the useful range */
static int    vring_max = 0;    /* 0 = no cap */
static GB_POOL gbreal vfade[NV], vfadek[NV];
static GB_POOL long   vstart[NV];

static long   strike_seq = 0;   /* "oldest" only needs an order, so this is its own clock
                                   and not the sample one, which is declared further down */

static void live_add(int v)       /* keeps it sorted; a re-strike of a ringing voice is a no-op */
{
	int i, j;
	for (i = 0; i < nlive && live[i] < v; i++) { }
	if (i < nlive && live[i] == v) { return; }
	for (j = nlive; j > i; j--) { live[j] = live[j - 1]; }
	live[i] = v;
	nlive++;
}
/* what the per-sample loop actually costs, counted
   rather than estimated, so the saving is a measurement. --cost prints it.
   A "partial update" is one pass of the inner loop: a multiply, a phase
   add, an interpolated table read and an add. A "voice update" is one pass
   of the outer one that did any work at all: the attack ramp, the pickup and
   the whole vactrol gate hang off it. */
static long long cost_part = 0, cost_voice = 0, cost_samp = 0;
/* the level this voice's fundamental has to fall to
   before the voice is handed back - DEAD_FLOOR of what it was struck at,
   latched at the strike with everything else. */
static GB_POOL gbreal vdead[NV];
/* samples of growth window left on this voice, 0 when
   there is none. One compare a voice a sample, and nothing per partial. */
static GB_POOL int    vagr[NV];
static GB_POOL gbreal fic1[NV], fic2[NV], vlg[NV], vping[NV], vclose[NV];
/*  the gate at a control rate. ge is the vactrol as the
    render sees it, ga1..ga3 the filter's three coefficients, and the four gd's
    are their steps a sample; vctl counts down to the next control point and
    vgnew asks for one at once, which a strike does. */
static GB_POOL gbreal vge[NV], vged[NV];
static GB_POOL gbreal vga1[NV], vga2[NV], vga3[NV], vgd1[NV], vgd2[NV], vgd3[NV];
static GB_POOL int    vctl[NV], vgnew[NV];
static gbreal kopen32 = 0;      /* 1 - (1 - kopen)^GBCTL: the flash's own 32-sample step */
static GB_POOL gbreal vfbase[NV], vfspan[NV];
/*  ONE COSINE A VOICE, for One rate and only One rate.
    Its pair is TWOHZ apart whatever the partial is, so inc2 is the same constant
    in every slot of the voice and every slot starts at 0.25 - which means the
    whole bank has been reading the second table at ONE phase all along, eight
    times over. vsh is that phase, kept once a voice; vshk is its increment. */
static GB_POOL gbreal vsh[NV], vshk[NV];
/* the pickup: all four latched at the strike, so the VOICE switch and the
   strike's own force cannot reach a ringing note */
static GB_POOL gbreal vtin[NV], vpre[NV], vpost[NV], vasym[NV];
/* the drums' own per-voice state. vdrm is 0 a gong,
   1 the kick, 2 the hat; vkd is where the kick's pitch drop has got to and
   vki the increment it is falling back to; the hat's band is three
   coefficients, its own 1/Q and two states, all of them latched at the
   strike like everything else a voice renders with. */
static GB_POOL gbreal vdrm[NV], vkd[NV], vki[NV];
static GB_POOL gbreal vha1[NV], vha2[NV], vha3[NV], vhk[NV], hb1[NV], hb2[NV];
static GB_POOL gbreal vdc1[NV], vdc2[NV];
static gbreal TPDCR = GBK(0.9974);       /* the DC blocker's pole, set at boot */
/* the kick's pitch drop as a per-sample multiplier,
   worked out once at boot exactly as the gen~ codebox does it, because
   nothing in the per-sample path may call exp */
static gbreal kdropk = GBK(0.0);
/* the flash's target, computed once at boot as gen~ does it, so that no pow
   runs in the per-sample path */
static gbreal OTGT_V = GBK(1.0);
static GB_POOL int    vfon[NV];
/* THE STRIKE'S OWN NINETEEN DRAWS, and the table they
   live in. In Max gb_roll.js rolls them with hash32 when it ISSUES a strike
   and writes them into gb_vhum; gen~ reads them at the strike like every
   other table value, because it cannot roll them itself - gen~ has no
   bitwise operators and its constant folder works in signed 32-bit
   integers, where 2^32 is literally 0. The whole measurement is at the top
   of gb_roll.js.

   This file is both layers at once, so it writes the table in issue_draws()
   - called from exactly the two places gb_roll.js's schedOf() is called
   from - and reads it in strike(). Streams 0, 1 and 2 are HUMAN's level,
   decay and pitch; stream 16 + partial is the burst pluck's scattered
   starting phase for that partial, and the table slot for it is 3 + partial.

   One consequence, and it is the same in both layers: a strike that WAITS -
   the second player's answer - reads the table on the sample it fires, so
   if another answer for the same voice is issued in between, the two share
   a draw. The firmware has no such split and will roll the hash at the
   strike; this is a Max shape, like the tick that rides in gb_vdly. */
#define NDRAW 19
static GB_POOL gbreal tvhum[NV][NDRAW];
static gbreal jcount = 0;   /* strikes ISSUED, which the draws are keyed on */
static gbreal hcount = 0;

static uint32_t nz = 22222u;
static gbreal noise_(void)                   /* uniform -1..1, like gen~ noise() */
{
	nz = nz * 1664525u + 1013904223u;
	return (gbreal)nz / GBK(2147483648.0) - GBK(1.0);
}

/* THE RANDOM NUMBERS ARE AN INTEGER HASH AND NOT A SHADERTOY ONE.
   fract(|sin(z*mul)| * 43758.5453) is the obvious way to draw HUMAN's level,
   decay and pitch nudges and the scattered starting phases of the burst
   pluck.

   IT CANNOT BE USED, because it is built on sin(), and sin() is not the same
   function twice. The C here gets Apple's libm, the gen~ codebox gets
   whatever Max's own build links, and the FM-1 gets JieLi's - and the
   formula then AMPLIFIES whatever they disagree about by 43758 and throws
   away the integer part. One ulp of difference in sin() at z around 10^5
   is about 10^-11; times 43758 that is 10^-7, which is small - but the
   multiply is by a number chosen to be irrational-looking, the argument
   grows with the strike count, and fract() has no continuity at all: two
   libms that differ in the last bit give two different strikes, and nothing
   in any test would say which one was right. It is the one place in the
   instrument where a platform could change the music.

   hash32 is the alloy's own hash, FNV-1a with a murmur3 finalizer, and it
   is integer arithmetic end to end: the same bits in the C, in gb_roll.js,
   in the gen~ codebox and on the device. The draws it replaces are
   (humanseed, strike number, stream) with the stream being 0, 1 and 2 for
   the level, the decay and the pitch, and 16 + partial for the burst's
   phases - so every one of them is a function of WHICH strike this is
   rather than of a float that has been multiplied up.

   AND THERE IS NO hashu IN THIS FILE AT ALL. The other place the formula
   reaches is the noise-tinted sine and the bottle, which build a FIXED
   SCATTER of harmonics into their wave tables at boot. Those are the waveform
   and not the playing, so the numbers are written out as CONSTANTS - which
   keeps the sound they already had AND takes sin() out of it. There are 27
   pairs of them, in gb_scatter.h, generated from tools/scatter.py, and
   nothing here calls sin() to get a random number. sin() still builds the
   sine and the folded sine, where it is a waveform and a last-bit
   disagreement is a last-bit disagreement. */

/* one draw of the strike's own stream, 0 to 1. The
   seed is floored and wrapped into 32 bits because it is an index and not
   a measurement, and the strike count wraps the same way: at one strike a
   millisecond that is seven weeks of playing. */
static gbreal uni_strike(gbreal seed, gbreal n, int stream)
{
	gbreal s = floor(seed);
	if (s < 0) { s = 0; }
	s = s - floor(s / GBK(4294967296.0)) * GBK(4294967296.0);
	n = n - floor(n / GBK(4294967296.0)) * GBK(4294967296.0);
	return hash32((uint32_t)s, (uint32_t)n, (uint32_t)stream)
	       / GBK(4294967296.0);
}

static gbreal clampd(gbreal x, gbreal lo, gbreal hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

#if GB_POOLRENDER
/*  the two-pole gate's magnitude at a normalised frequency W = f / corner, as
    an analogue filter: the same expression pool_lpmag() evaluates, with the
    frequency warping already done by whoever calls it. Used to build the
    pre-filtered Metal bank, which knows only W. */
static gbreal met_mag(gbreal W)
{
	gbreal a = GBK(1.0) - W * W, b = FK_BW * W;
	return GBK(1.0) / sqrt(a * a + b * b);
}
#endif

static void space_init(void);       /* SPACE's lines, below */

static void engine_init(void)
{
	int i, n, w;

	for (i = 0; i <= WLEN; i++) {
		wavetab[0][i] = sin(i * GBK(2.0) * M_PI / WLEN);
	}
	/* triangle, soft square and saw, summed out of the sine table and band
	   limited to 15 harmonics */
	for (i = 0; i <= WLEN; i++) {
		gbreal tri = 0, sqr = 0, saw = 0;
		for (n = 1; n < NHARM + 1; n++) {
			gbreal sv = wavetab[0][(i * n) % WLEN];
			saw += sv / n;
			if ((n % 2) == 1) {
				sqr += sv / n;
				tri += ((((n - 1) / 2) % 2) == 0 ? 1 : -1) * sv / (gbreal)(n * n);
			}
		}
		wavetab[1][i] = tri;
		wavetab[2][i] = sqr;
		wavetab[3][i] = saw;
	}
	/* pulse: a saw minus the same saw a fifth of a cycle along, read before
	   the saw is normalised, so it inherits the saw's band limit exactly */
	for (i = 0; i <= WLEN; i++) {
		wavetab[4][i] = wavetab[3][i % WLEN]
		                - wavetab[3][(i + PULSE_SHIFT) % WLEN];
	}
	/* half-sine: half-wave rectified, DC left out */
	for (i = 0; i <= WLEN; i++) {
		gbreal hs = GBK(0.5) * wavetab[0][i % WLEN];
		for (n = 2; n < NHARM; n += 2) {
			hs -= (GBK(2.0) / M_PI) * wavetab[0][(i * n + WLEN / 4) % WLEN]
			      / (gbreal)(n * n - 1);
		}
		wavetab[5][i] = hs;
	}
	/* folded sine */
	for (i = 0; i <= WLEN; i++) {
		wavetab[6][i] = sin(FOLD_BETA * wavetab[0][i % WLEN]);
	}
	/*  noise-tinted sine: a fixed scatter of harmonics, not a noise source.
	    The fourteen amplitudes and the fourteen phases are gb_scatter.h's.

	    SCAT_OFF is a phase in 4096ths of a cycle, which is what gb_scatter.h
	    wrote it as (floor(ub*4096)) and what WLEN was when it was written. A
	    shorter table has to scale it, or the scatter lands on the wrong phases
	    and the bottle in particular becomes a different wave: 1986 LSB and
	    13 dB under the signal at WLEN 1024, against 1 LSB for every other wave.
	    At WLEN 4096 the scale is 1 and nothing moves.  */
	for (i = 0; i <= WLEN; i++) {
		gbreal ti = wavetab[0][i % WLEN];
		for (n = 0; n < SCAT_TINT_N; n++) {
			int h = SCAT_TINT_LO + n;
			ti += SCAT_TINT_AMP[n]
			      * wavetab[0][(i * h + SCAT_TINT_OFF[n] * WLEN / 4096) % WLEN];
		}
		wavetab[7][i] = ti;
	}
	/* metal: the bell recipe, a sine with a little 7th and 11th and nothing
	   in between, so it sounds cast even at STRANGE 0 */
	for (i = 0; i <= WLEN; i++) {
		wavetab[8][i] = wavetab[0][i % WLEN]
		                + METAL7 * wavetab[0][(i * 7) % WLEN]
		                + METAL11 * wavetab[0][(i * 11) % WLEN];
	}
	/* two-sine is a plain sine here: the wave is each partial as two sines a
	   few cents apart, which is one sine at their mean times a cosine at half
	   their difference, so the shimmer is a second table read in the voice
	   loop and not a second table */
	for (i = 0; i <= WLEN; i++) {
		wavetab[9][i] = wavetab[0][i % WLEN];
	}
	/* bottle: a sine, a weak second harmonic, and filtered noise - the same
	   fixed scatter idea as the tinted sine but rolled off as 1/n*n, so what
	   is left is low and woody */
	for (i = 0; i <= WLEN; i++) {
		gbreal bo = wavetab[0][i % WLEN]
		            + BOTTLE2 * wavetab[0][(i * 2) % WLEN];
		for (n = 0; n < SCAT_BOTTLE_N; n++) {
			int h = SCAT_BOTTLE_LO + n;
			bo += SCAT_BOTTLE_AMP[n]
			      * wavetab[0][(i * h + SCAT_BOTTLE_OFF[n] * WLEN / 4096) % WLEN];
		}
		wavetab[10][i] = bo;
	}
	/* one rate and + centre are plain sines here, for
	   the same reason two-sine is - what makes all three is the second
	   table read in the voice loop, at its own rate and in its own sum. */
	for (i = 0; i <= WLEN; i++) {
		wavetab[11][i] = wavetab[0][i % WLEN];
		wavetab[12][i] = wavetab[0][i % WLEN];
	}
	/* normalise each of the twelve to peak 1 */
#if GB_POOLRENDER
	gbreal met_mx = GBK(1.0);
#endif
	for (w = 1; w < NWAVE; w++) {
		gbreal mx = 0;
		for (i = 0; i <= WLEN; i++) {
			if (fabs(wavetab[w][i]) > mx) { mx = fabs(wavetab[w][i]); }
		}
		if (mx < GBK(1e-9)) { mx = GBK(1e-9); }
#if GB_POOLRENDER
		if (w == 8) { met_mx = mx; }
#endif
		for (i = 0; i <= WLEN; i++) { wavetab[w][i] /= mx; }
	}
#if GB_POOLRENDER
	/*  the pre-filtered Metal bank.
	 *
	 *  Each band is the Metal recipe with the 7th and the 11th scaled by the
	 *  two-pole response at 7w and 11w, and then divided by the SAME number
	 *  the plain Metal table was divided by - not normalised to peak 1 of its
	 *  own, which would quietly put back as fundamental every decibel the
	 *  filtering took off the harmonics. So across the bank the fundamental is
	 *  one fixed amplitude and only the two harmonics move, which is what a
	 *  filter does. */
	for (w = 0; w < GB_METBANDS; w++) {
		gbreal ww = MET_WLO * pow(GBK(2.0), (gbreal)w);
		gbreal m1 = met_mag(ww), r7 = met_mag(GBK(7.0) * ww) / m1;
		gbreal r11 = met_mag(GBK(11.0) * ww) / m1;
		for (i = 0; i <= WLEN; i++) {
			wavetab[NWAVE + w][i] = (wavetab[0][i % WLEN]
			    + METAL7 * r7 * wavetab[0][(i * 7) % WLEN]
			    + METAL11 * r11 * wavetab[0][(i * 11) % WLEN]) / met_mx;
		}
	}
	for (i = 0; i < NSLOT; i++) { wsel[i] = 0; }
#endif
	/*  The filter coefficient table, on a log frequency axis: 10 Hz to 20 kHz.
	    AND NEVER PAST THE FOLD. tan(pi * f / SR) runs through
	    infinity at SR/2 and comes back NEGATIVE above it, and a negative g in
	    the gate's state-variable filter puts its pole outside the unit circle:
	    the state runs away in a few hundred samples, every later sample is a
	    NaN, and the instrument goes silent for the rest of the session. The
	    table's top is 20 kHz and the limit is 0.499 * SR, so the clamp cannot
	    engage at all at any rate of 40,080 Hz or more: at 44.1 kHz this table
	    is the number it has always been, and the bit-identical gate says so.
	    Below that it is what keeps the engine alive, which is what the
	    sample-rate ladder needed. A corner clamped to just under the fold is a
	    low-pass that passes everything, which is the right answer for a corner
	    the rate cannot represent. */
	for (i = 0; i <= NGTAB; i++) {
		gbreal f = GF_LO * pow(GBK(2000.0), (gbreal)i / NGTAB);
		gbreal fold = SR * GBK(0.499);
		gtab[i] = tan(M_PI * (f < fold ? f : fold) / SR);
	}

	/* The flash's target. A PINGMS flash into an OPENMS one-pole reaches
	   0.983 and not 1, which leaves an open gate sitting a flat 0.14 dB down;
	   driving at the reciprocal of that and clamping at 1 lands a full flash
	   on exactly 1.0 without changing the shape of the opening. One pow, once,
	   at boot - as gen~ does it. */
	OTGT_V = GBK(1.0) / (GBK(1.0) - pow(GBK(1.0) - GBK(1000.0) / (OPENMS * SR),
	                          PINGMS * GBK(0.001) * SR));

	/* the Vibe's motor, as a rotating pair, the same
	   shape the plate's excursion LFO has - so the per-sample path has no
	   sin and no cos in it. */
	memset(ph, 0, sizeof ph);   memset(inc, 0, sizeof inc);
	memset(ph2, 0, sizeof ph2); memset(inc2, 0, sizeof inc2);
	memset(amp, 0, sizeof amp); memset(dmul, 0, sizeof dmul);
	memset(amul, 0, sizeof amul);
	nlive = 0;                  /* the loop below empties vnp, so the live list empties with it */
	for (i = 0; i < NV; i++) {
		vfade[i] = GBK(1.0); vfadek[i] = GBK(0.0); vstart[i] = 0;
		vatk[i] = GBK(1.0); vbur[i] = GBK(0.0); vnoi[i] = GBK(0.0);
		vnp[i] = 0; vwave[i] = 0; vramp[i] = GBK(0.0); vsw[i] = GBK(0.0);
		vdead[i] = GBK(0.0); vagr[i] = 0;
		vpl[i] = GBK(0.0); vpr[i] = GBK(0.0);
		fic1[i] = fic2[i] = vlg[i] = vping[i] = GBK(0.0);
		vge[i] = vged[i] = GBK(0.0);
		vga1[i] = vga2[i] = vga3[i] = GBK(0.0);
		vgd1[i] = vgd2[i] = vgd3[i] = GBK(0.0);
		vctl[i] = 0; vgnew[i] = 1;
		vna[i] = 0; vpct[i] = 0;
		vsh[i] = GBK(0.25); vshk[i] = GBK(0.0);
		vclose[i] = GBK(0.0);
		vfon[i] = 0;
		vfbase[i] = GBK(0.0); vfspan[i] = GBK(0.0);
		vtin[i] = GBK(0.0); vpre[i] = GBK(0.0); vpost[i] = GBK(0.0); vasym[i] = GBK(0.0);
		vdc1[i] = GBK(0.0); vdc2[i] = GBK(0.0);
		vdrm[i] = GBK(0.0); vkd[i] = GBK(1.0); vki[i] = GBK(0.0);
		vha1[i] = GBK(0.0); vha2[i] = GBK(0.0); vha3[i] = GBK(0.0); vhk[i] = GBK(0.0);
		hb1[i] = GBK(0.0); hb2[i] = GBK(0.0);
	}
	hcount = 0;
	memset(vret, 0, sizeof vret);
	samp_now = 0; blk_base = 0;
	/*  the flash's step over a whole control window. The flash
	    is a one-pole, so GBCTL of its samples is exactly one step of
	    1 - (1 - kopen)^GBCTL - no approximation, and no pow() either: the firmware
	    links no libm, so the power is a loop, run once at a start. */
	{
		const gbreal kopen = GBK(1000.0) / (OPENMS * SR);
		gbreal q = GBK(1.0) - kopen;
		int c;
		for (c = 1; c < GBCTL; c++) { q *= (GBK(1.0) - kopen); }
		kopen32 = GBK(1.0) - q;
	}
	space_init();
}

/* one wavetable read, the run loop's own - linear
   interpolation over WLEN with the guard point at the end. Used only by
   --dumpstrike, which is why it is not in the per-sample path. */
static gbreal wav_at(int w, gbreal p);

/* the shimmer's multiplier, as one law, so that the
   trace below and the run loop cannot drift apart. 0 is no shimmer, 1 is
   Two-sine and one rate - the same sum at different rates - and 3 is
   + centre, which is the pair plus the plain sine between them. */
static gbreal shim(gbreal code, gbreal p2)
{
	if (code == GBK(0.0)) { return GBK(1.0); }
	if (code == GBK(3.0)) { return (GBK(1.0) + GBK(2.0) * wav_at(0, p2)) * ONETHIRD; }
	return wav_at(0, p2);
}

static gbreal wav_at(int w, gbreal p)
{
	gbreal fr = (p - floor(p)) * WLEN;
	int idx = (int)fr;
	fr -= idx;
	return wavetab[w][idx] * (1 - fr) + wavetab[w][idx + 1] * fr;
}

/*  which gong makes room. Silent first, then the quietest,
    then the oldest - and the victim is faded, not cut. Split out of cap_keys so
    that the COST CAP below steals by exactly the same rule, rather than growing
    a second opinion about what is expendable. */
static int pick_victim(int newv)
{
	int i, best = -1, bsil = 0;
	gbreal bamp = GBK(0.0);
	for (i = KEY0; i < KEY0 + NK; i++) {
		int sil;
		gbreal a;
		if (i == newv || vnp[i] <= 0 || vfade[i] < GBK(1.0)) { continue; }
		a = amp[i * NPMAX];
		sil = (a <= vdead[i]);
		if (best < 0 || (sil && !bsil) || (sil == bsil && a < bamp)
		    || (sil == bsil && a == bamp && vstart[i] < vstart[best])) {
			best = i; bsil = sil; bamp = a;
		}
	}
	return best;
}

static int ring_count(int newv)
{
	int i, n = 0;
	for (i = KEY0; i < KEY0 + NK; i++) {
		if (i == newv || vnp[i] <= 0 || vfade[i] < GBK(1.0)) { continue; }
		n++;
	}
	return n;
}

static void fade_voice(int s)
{
	vfadek[s] = GBK(1.0) / (STEALMS * GBK(0.001) * SR);
	vfade[s] = GBK(1.0) - vfadek[s];            /* under 1: the fade runs from here */
}

static void cap_keys(int newv)
{
	int best;
	if (vring_max <= 0 || newv < KEY0 || newv >= KEY0 + NK) { return; }
	if (ring_count(newv) < vring_max) { return; }
	best = pick_victim(newv);
	if (best < 0) { return; }
	fade_voice(best);
}

/*  ------------------------------------------------------------------------
    A CAP ON COST, NOT ON GONGS.

    A cap of six gongs is the wrong shape, because six gongs are not six of
    anything. Six Sine gongs at four partials is 57 % of an audio block and six
    Two-sine gongs at eight is 130 % - the same six gongs, and only one of them
    fits. So the cap counts what a block will cost and spends a budget.

    THE MODEL is four constants measured off the unit's true per-block peak -
    24 chorded readings, rms 0.29 points over 12 % to 130 % of a block:

        a block costs   0.655 %                    with nothing sounding
                      + 2.04 %                     once anything is sounding
                      + 4.873 % a ringing voice
                      + 1.0579 % a partial, times the voice's wave weight

    THE WAVE WEIGHT comes from vsw, which is the engine's own switch for the
    second table, so a wave cannot be misclassified and a new one cannot be
    left out by being forgotten:

        vsw 0   one table    x1.00   MEASURED on the unit, and it is one number
                                     for all six: Sine, Triangle, Half-sine,
                                     Folded sine, Metal and Bottle came back
                                     within 2392..2425 us of each other at six
                                     gongs and eight partials, which is each
                                     wave's own strike-to-strike spread. The
                                     partial loop does not care what is in the
                                     table, and at four partials all six read
                                     1655 us to the microsecond.
        vsw 1   Two-sine     x1.93   MEASURED on the unit.
        vsw 2   One rate     x1.93   MEASURED on the unit, and measured BEFORE
                                     the shared shimmer phase, which should take
                                     it to about x1.07. That has not been read
                                     off the unit, so the cap keeps the measured
                                     figure: One rate then costs LESS than the
                                     cap believes, which is cautious and never
                                     unsafe.
        vsw 3   + centre     x2.01   NOT MEASURED on the unit - + centre is not
                                     on the device's wave menu, so it cannot be
                                     reached from the panel. The figure is
                                     Two-sine's, raised by the 3.9 % the Mac
                                     benchmark puts between them. Said plainly
                                     here because the cap should not pretend.

    WHAT IT DOES, gentlest action first: it shrinks the NEW strike's
    partial count first, down to CC_MINP, and only steals a ringing gong when
    even that will not fit. After a steal it gives the new strike its partials
    back as far as the budget now allows, so the gentle action is always
    preferred and a steal is never wasted.

    A ringing voice is costed at its LIVE partial count, not the count it was
    struck with, which is where retiring a partial pays twice: a gong two
    seconds into its decay has retired most of its bank, and the cap lets
    another one in on the strength of it.

    OFF BY DEFAULT (ceiling 0). The ceiling is a policy, and the policy lives in
    the app that has the knob; the engine's default leaves Max and the
    bit-identical gate untouched.
    ------------------------------------------------------------------------ */
#define CC_FLOOR GBK(0.655)       /* a block with nothing sounding            */
#define CC_BLOCK GBK(2.04)        /* once anything is                         */
#define CC_GONG  GBK(4.873)       /* a voice, before its first partial        */
#define CC_PART  GBK(1.0579)      /* a partial, one table                     */
#define CC_MINP  2                /* a strike is never shrunk below this      */
static gbreal CC_CEIL = GBK(0.0); /* the one setting: % of a block, 0 is off  */
static long cap_shrinks = 0, cap_steals = 0;   /* what it has done, for the tests */

static gbreal wave_weight(gbreal sw)
{
	if (sw == GBK(1.0) || sw == GBK(2.0)) { return GBK(1.93); }
	if (sw == GBK(3.0)) { return GBK(2.01); }
	return GBK(1.0);
}

static gbreal voice_cost(gbreal sw, int np)
{
	return CC_GONG + CC_PART * (gbreal)np * wave_weight(sw);
}

/*  What every OTHER voice is costing the NEXT BLOCK - which is not the same as
    what is ringing.

    A FADING voice is counted at its full cost. It has been stolen, but it is
    still rendered for the 4 ms its fade runs, and eight keys arrive inside ten
    - so at the moment that matters the stolen gongs are all still there.
    Counting them as already gone is what let a chord of eight reach 109 % of a
    block with the ceiling set to 85, measured on the unit at 99.8 % and on the
    Mac at 109.4 %. The cap has to spend what the block will actually cost.

    A silent voice that is NOT fading is left out: it is about to be handed back
    and the reclaim is what hands it. */
static gbreal ringing_cost(int newv)
{
	gbreal c = CC_FLOOR + CC_BLOCK;
	int i;
	for (i = 0; i < NV; i++) {
		int np;
		if (i == newv || vnp[i] <= 0) { continue; }
		if (vfade[i] >= GBK(1.0) && amp[i * NPMAX] <= vdead[i]) { continue; }
		np = (vna[i] > 0) ? vna[i] : vnp[i];     /* what it still runs */
		c += voice_cost(vsw[i], np);
	}
	return c;
}

/*  THE CEILING IS A STEADY-STATE TARGET, not a guarantee about the next block,
    and it cannot be anything else: room is freed by fading a gong, and a fade
    takes STEALMS to finish. A chord struck faster than that is over the ceiling
    until the fades land, whatever the cap does. What the cap CAN promise is
    that the overshoot is bounded - one steal a strike, and every strike that
    does not fit shrunk to CC_MINP - so the block does not overrun, which is the
    thing that is actually audible. Set the ceiling to leave room for that: the
    worst transient is the ceiling plus the voices still fading, each of them
    shrunk. */
static int cost_cap(int newv, gbreal sw, int want)
{
	gbreal have;
	int np = want, victim;
	if (CC_CEIL <= GBK(0.0) || want <= 0) { return want; }
	have = ringing_cost(newv);
	while (np > CC_MINP && have + voice_cost(sw, np) > CC_CEIL) { np--; }
	if (have + voice_cost(sw, np) > CC_CEIL) {
		/*  ONE steal, and one only. A stolen gong goes on costing until its
		    fade finishes, so stealing again inside the same 4 ms frees nothing
		    and would empty the keyboard one gong a strike. The room arrives
		    when the fade does, and the next strike is the one that spends it. */
		victim = pick_victim(newv);
		if (victim >= 0) { fade_voice(victim); cap_steals++; }
	}
	/*  Counted at the END: a strike shrunk and then given its partials back
	    was not shrunk. */
	if (np < want) { cap_shrinks++; }
	return np;
}

/*  THE BACKSTOP, and it is on the true per-block time, not on LOAD.

    The model can be wrong - an untested wave, a setting nobody measured, a
    block that lands badly - and LOAD cannot catch that, because it is smoothed
    over sixteen blocks and a single overrun disappears into it. fm1-base times
    every block itself and calls app_overload() when one took over 90 % of its
    own time (main_fm1.c, the platform's APP_OVERLOAD hook); the app calls this.

    One voice a block, the same victim rule and the same 4 ms fade a steal uses,
    so the backstop sounds like the cap rather than like a fault. It runs in the
    audio interrupt, so it only ever writes vfade and vfadek - two floats whose
    worst race with a strike is a voice faded twice, which is harmless. */
void gb_shed(void)
{
	int victim = pick_victim(-1);
	if (victim < 0) { return; }
	fade_voice(victim);
	cap_steals++;
}

void  gb_set_ceiling(float pct) { CC_CEIL = (gbreal)pct; }
float gb_get_ceiling(void)      { return (float)CC_CEIL; }
long  gb_cap_shrinks(void)      { return cap_shrinks; }
long  gb_cap_steals(void)       { return cap_steals; }

/* ---- THE PARTIAL POOL'S FOLD ------------------------------------------
 *
 *  GB_POOLRENDER is OFF unless a build asks for it, and with it off not one
 *  line below is compiled: the engine is the gated one, untouched.
 *
 *  With it on, the gate stops being a filter the voice runs every sample and
 *  becomes two numbers settled at the strike: a LEVEL for each partial (the
 *  filter's gain at that partial's own frequency, with the corner where CUTOFF
 *  and KEYTRACK put it) and an addition to each partial's DECAY RATE (the
 *  vactrol's droop, which slides the corner LPGOCT octaves down as the note
 *  dies, so a partial above the corner loses gain as it goes).
 *
 *  The level is exact for a partial that is one frequency. The decay is a fit:
 *  the gain is matched where the gate's own envelope has halved, which is right
 *  over the body of the note and wrong by a few dB through the two-pole's knee.
 *
 *  With LPG off there is no gate, nothing is folded, and the pool is the gated
 *  engine to the bit - which is the test that this arithmetic is right.  */
#ifndef GB_POOLRENDER
#define GB_POOLRENDER 0
#endif
#if GB_POOLRENDER
/*  gtab holds tan(pi f / SR) on a log index from GF_LO to its top; this is
    the same read the gate's own corner does, between two points. */
static gbreal pool_gtab(gbreal ix)
{
	int i;
	if (ix < GBK(0.0)) { ix = GBK(0.0); }
	if (ix > (gbreal)NGTAB) { ix = (gbreal)NGTAB; }
	i = (int)ix;
	if (i >= NGTAB) { i = NGTAB - 1; }
	return gtab[i] + (gtab[i + 1] - gtab[i]) * (ix - (gbreal)i);
}
/*  the two-pole's low-pass magnitude at f, for a corner of fg. The topology is
    the trapezoidal state-variable one (ga1 = 1/(1 + g(g + k))), whose low-pass
    is 1 / ((1 - W^2) + jkW) with W = tan(pi f / SR) / g. */
static gbreal pool_lpmag(gbreal f, gbreal fg)
{
	gbreal fold = SR * GBK(0.499), t, w, a, b;
	t = tan(M_PI * (f < fold ? f : fold) / SR);
	w = t / fg;
	a = GBK(1.0) - w * w;
	b = FK_BW * w;
	return GBK(1.0) / sqrt(a * a + b * b);
}
static long pool_restruck = 0;    /* strikes folded onto a slot still ringing */
#endif

static void strike(int v, gbreal g)
{
	const gbreal nyq = SR * GBK(0.45);
	const gbreal ln1000 = GBK(6.907755278982137);
	const gbreal dbtoln = GBK(0.11512925464970229);
	const gbreal gspan = log(GBK(2000.0)) / log(GBK(2.0));
	gbreal f0 = tvfreq[v];      /* nudged by HUMAN's pitch roll below */
	int cyc = (v >= DRONE0) && (v < HOCK0);
	/* which KIND of voice this is - 0 a gong, 1 the
	   kick, 2 the hat - and a drum gets no HUMAN, because it is a machine
	   and a machine that wobbled would not be one. Every draw is exactly 1
	   at hu 0, so a drum is the same drum every hit. */
	int drm = ISDRUM(v) ? (v - DRUM0 + 1) : 0;
	gbreal hu = ISDRUM(v) ? GBK(0.0)
	            : ((v >= HOCK0) ? hock_human_eff()
	                            : (cyc ? cycle_human_eff() : human_eff()));
	gbreal hx = 0, u1, u2, u3, lsgn, lvar = 1, dvar = 1, pvar = 1;
	gbreal tvar = 1, fc, sp, th, kpos;
	int nact = 1;               /* how many to iterate */
	int npv;                    /* this half's count  */
	/* a drum's gate is its own. It is always in
	   circuit, because the gate is part of what a drum IS here; its corner
	   sits where that drum wants it - a couple of octaves over the kick's
	   tune, which is what keeps the ping woody, and up out of the way for
	   the hat, whose colour is its own band; it has no keytrack, because a
	   drum is not on a row; and DAMP is 0, open, exactly as the factory
	   gongs have it, so what shapes a drum is its own DECAY and the
	   millisecond the strike takes to arrive. The rim is pitched, so its
	   corner is over its own tune like the kick's; the clap is noise, so its
	   corner is out of the way like the hat's. */
	gbreal cut = ISDRUM(v)
	             ? ((v == KICKV || v == RIMV) ? (tvfreq[v] * KICKCUTX)
	                : (v == HATV) ? HATCUT : CLAPCUT)
	             : (cyc ? CUTOFF2 : CUTOFF);
	gbreal dmp = ISDRUM(v) ? GBK(0.0) : (cyc ? DAMP2 : DAMP);
	gbreal ktk = ISDRUM(v) ? GBK(0.0) : (cyc ? KEYTRACK2 : KEYTRACK);
	/* the waveform and the pluck are this half's too - and a drum has
	   no WAVE menu and no PLUCK switch.
	   The kick's partial is a sine, the only waveform a resonator has, and
	   the hat's is its envelope, because its sound is a band of noise and
	   not a table read at all. */
	int wv = drm ? 0 : (cyc ? WAVE2 : WAVE);
	int pk = drm ? 0 : (cyc ? PLUCK2 : PLUCK);
	/* and this half's partial count. The second player is not `cyc`,
	   so it gets STRIKE's, which is its part. A drum's count is one for the
	   plain sound plus however many METAL partials that voice carries - which
	   is 0 for all four of them until METAL leaves 0, so the kit opens on the
	   plain sound alone. */
	npv = drm ? (1 + ((DRUM_METAL > GBK(0.0)) ? MET_N[drm - 1] : 0))
	          : (cyc ? NP2 : NP);
	/*  the cost cap, before anything is written.
	    It may shrink this strike's partial count and it may fade a ringing
	    gong, and it has to run HERE: the partial loop below initialises
	    slots 0..npv-1, so shrinking npv is what actually makes the strike
	    cheaper rather than merely promising to. A drum is left alone - the
	    kit is one partial each and is not what overruns a block.
	    The weight is read from the same expression that sets vsw below, so
	    the two cannot drift apart. */
	if (!drm) {
		gbreal swv = (wv == 9) ? GBK(1.0) : (wv == 11) ? GBK(2.0)
		           : (wv == 12) ? GBK(3.0) : GBK(0.0);
		npv = cost_cap(v, swv, npv);
	}
	int i, base = v * NPMAX;
	/* WHAT IS ALREADY RINGING IN THIS BAR. Both of these have to be
	   read before the partial loop, because the loop overwrites both: vnp is
	   the count the run loop was iterating and amp[base] is the fundamental it
	   had got down to. The two together are the reclaim's own answer to
	   whether this bar has died away - see DEAD_FLOOR - so a bar the reclaim
	   would hand back is struck exactly as a cold one, to the bit. --restart
	   answers no to the question always, which is the plain cold restart. */
	/* WHAT IS ALREADY RINGING IN THIS BAR. Both of these have to be
	   read before the partial loop, because the loop overwrites both: vnp is
	   the count the run loop was iterating and amp[base] is the fundamental it
	   had got down to. The two together are the reclaim's own answer to
	   whether this bar has died away - see DEAD_FLOOR - so a bar the reclaim
	   would hand back is struck exactly as a cold one, to the bit. */
	int livenp = vnp[v], wasnp, agn, grew;
	/* --dumpstrike's numbers, and the wave and the shimmer flag THIS BAR WAS
	   RINGING WITH, which a re-strike may be about to change */
	gbreal dsring = 0, dscold = 0, dsafter = 0;
	int dswave0 = vwave[v];
	gbreal dssw0 = vsw[v];
	if (!(livenp > 0 && amp[base] > vdead[v])) { livenp = 0; }
	/* livenp is what IS ringing, which --dumpstrike measures either way;
	   wasnp is what the strike adds to, which --restart makes nothing. */
	wasnp = RESTART ? 0 : livenp;
	/* the growth window: the pluck's own attack time, in whole samples, and
	   never shorter than one of them */
	agn = (int)floor(ATKMS * GBK(0.001) * SR);
	if (agn < 1) { agn = 1; }
	/* and whether this strike has anything to grow into, which wasnp
	   already answers: it is only above 0 when the FUNDAMENTAL is above
	   the dead floor, and that is a ringing slot. The gen~ codebox cannot
	   count it in the partial loop - a local updated in one iteration of
	   a gen~ for loop is not carried into the next - so it is worked out
	   the same way in both layers. */
	grew = (wasnp > 0);
	/*  the voice's own shimmer phase.
	
	    Every slot of a One rate voice advances at this one constant, and every
	    COLD slot is set to 0.25 below, so a voice struck from silence has one
	    phase across its whole bank and keeps it for life. That is the identity
	    this stage trades on, and it is exact.
	
	    WHERE IT IS NOT. When wasnp is 0 the whole bank is cold and 0.25 is
	    exactly what every slot would have got, so the carry below is the same
	    number. When it is not 0 - a re-strike while the gong still rings - a
	    slot that was SILENT (above the old partial count, or one whose
	    amplitude had folded to exactly 0) would otherwise restart its shimmer
	    at 0.25 while its neighbours carried on from wherever the beat had
	    reached; it joins them instead. That is the only case in which one
	    shimmer phase for the voice differs from one per slot. */
	if (wv == 11) {
		vshk[v] = TWOHZ * GBK(0.5) / SR;
		if (wasnp == 0) { vsh[v] = GBK(0.25); }
	}
	/* the level this voice is finished at. On a re-strike the
	   fundamental has not reached the level of the hit yet - it grows into it
	   over the window - so the floor is measured under where it is HEADING,
	   which on a cold strike is the fundamental's own amplitude.

	   Worked out HERE, before the partial loop, and not inside it on
	   `i == 0`, because the gen~ codebox cannot do that: a local assigned in
	   one iteration of a gen~ for loop is not carried out of it. The two
	   lines below are the loop's own first iteration, to the bit -
	   pow(tvar, 0) is exactly 1, so the multiply they leave out cannot move
	   a number. Taken AFTER the strike's gain, HUMAN's level roll and the
	   level law, so a note struck softly is handed back proportionally
	   sooner; a fundamental over the fold leaves it at 0, and the voice is
	   handed back once its vactrol flash and its noise burst are done. */
	{
		gbreal f0r = f0 * tratio[base];
		gbreal lv0 = tlevel[base] * g * lvar * (f0r < nyq ? GBK(1.0) : GBK(0.0));
		gbreal a00 = (livenp > 0) ? amp[base] : GBK(0.0);
		vdead[v] = (a00 + lv0) * DEAD_FLOOR;
	}

	/* Per-strike variation, rolled once per strike, never per sample. Each
	   of the three banks has its own amount, because STRIKE, CYCLE and the
	   second player are three players. */
	hcount += 1;                /* how many have fired, for the trace     */
	hx = 0;
	/* READ, not rolled. issue_draws() put them here
	   when this strike was issued. */
	u1 = tvhum[v][0];
	u2 = tvhum[v][1];
	u3 = tvhum[v][2];
	/* the level and - off the SAME draw - the brightness */
	lsgn = u1 * 2 - 1;
	lvar = exp(lsgn * H_LEV_DB * hu * dbtoln);
	tvar = exp(lsgn * H_TILT_DB * hu * dbtoln);
	dvar = 1 + (u2 * 2 - 1) * H_DEC * hu;
	/* and the pitch, in cents: one pow at the strike, never per sample */
	pvar = pow(GBK(2.0), (u3 * 2 - 1) * H_CENTS * hu / GBK(1200.0));
	/* the voice's own fundamental, nudged. The table is untouched: this is
	   the playing, not the instrument, and the next strike rolls its own. */
	f0 *= pvar;

	/* the two-sine shimmer: half the difference between two sines TWOCENTS
	   apart, as a multiple of the partial's own frequency.
	   vsw is a CODE and not a flag - 0 none, 1 two-sine, 2 one rate,
	   3 + centre - because three of the thirteen waves read the second table
	   and they read it differently. */
	th = (pow(GBK(2.0), TWOCENTS / GBK(2400.0)) - pow(GBK(2.0), -TWOCENTS / GBK(2400.0))) * GBK(0.5);
	vsw[v] = (wv == 9) ? GBK(1.0) : (wv == 11) ? GBK(2.0) : (wv == 12) ? GBK(3.0) : GBK(0.0);

	/*  THE GATE'S NUMBERS ARE SETTLED HERE, ahead of the
	    partial loop, because the partial loop is where the pool needs them.
	    Nothing between here and where they used to be reads any of them, and
	    nothing they read is written in between, so this is a reordering and
	    not a change: both 38-case gates are bit-identical across it. */
	vfon[v] = drm ? 1 : LPG;
	/* keytrack follows physical position, not pitch. STRIKE's sixteen and the
	   hocket bank's sixteen each span their own row; CYCLE's eight span
	   theirs, which runs from the gong up to the kethuk. */
	/* read at the strike with the pan, out of the
	   table the js writes. It used to be
	   `(v < NK) ? v/(NK-1) : (v >= HOCK0 ? (v-HOCK0)/(NK-1)
	                                      : (v-DRONE0)/(ND+NC-1))`
	   and build_tables writes exactly those numbers, so nothing moves. */
	kpos = tkpos[v];
	fc = clampd(cut * pow(GBK(2.0), ktk * KTOCT * (kpos - GBK(0.5))),
	            GF_LO, GF_HI);
	/* Which way the corner sweeps, and it is only ever one way:
	   CUTOFF is how far the gate opens, the corner rests there and
	   slides LPGOCT octaves DOWN as the gate shuts, eating the bar from the
	   top. That is the fixed amount by which the high partials die faster
	   than the low ones, and there is no control on it. */
	{
		gbreal ix = NGTAB * (log(fc / GF_LO) / log(GBK(2.0))) / gspan;
		sp = NGTAB * LPGOCT / gspan;
		vfspan[v] = sp;
		vfbase[v] = ix - sp;
	}
	vping[v] = PINGMS * GBK(0.001) * SR;
	vclose[v] = (dmp > 0) ? (pow(DAMP_SPAN, dmp - 1) / (DAMP_T1 * SR)) : GBK(0.0);

#if GB_POOLRENDER
	/*  WHAT THE STRIKE FOLDS IN, worked out once for this
	    strike. ixo is the index of the corner where the gate RESTS, ixh where
	    it has drooped to half its travel, and thalf is how long in samples the
	    gate's envelope takes to halve - 0 at DAMP 0, where the corner never
	    moves and nothing is added to any decay. */
	gbreal pf_fgo = GBK(0.0), pf_fgh = GBK(0.0), pf_thalf = GBK(0.0);
	if (livenp > 0 && amp[base] > GBK(0.0)) { pool_restruck++; }
	if (vfon[v]) {
		pf_fgo = pool_gtab(vfbase[v] + vfspan[v] * OTGT_V);
		pf_fgh = pool_gtab(vfbase[v] + vfspan[v] * OTGT_V * GBK(0.5));
		pf_thalf = (vclose[v] > GBK(0.0))
		         ? GBK(0.6931471805599453) / vclose[v] : GBK(0.0);
	}
#endif

	for (i = 0; i < npv; i++) {
		int k = base + i;
		/*  What this slot was RUNNING at, read before the two lines below
		    overwrite them. The wake has to advance a retired slot at its old
		    increment, not this strike's: HUMAN rolls the pitch every strike,
		    and one cent of difference over a hundred thousand samples is
		    nearly three whole turns of error. */
		gbphase oinc = inc[k];
		gbreal oinc2 = inc2[k], odec = amul[k];
		gbreal f = f0 * tratio[k];
		/* HUMAN's brightness: pow(tvar, i), the same form the gen~ code
		   has to use because gen~ unrolls its partial loop and cannot carry
		   an accumulator through it. The fundamental is untouched, so the
		   tilt is a shape and not a level. */
		gbreal lv = tlevel[k] * g * lvar * pow(tvar, (gbreal)i)
		            * (f < nyq ? GBK(1.0) : GBK(0.0));
		gbreal d = exp(-ln1000 / (tdecay[k] * dvar * SR));
#if GB_POOLRENDER
		/*  THE FOLD, AND WHY IT IS HERE AND NOT AFTER THE LOOP. Folding
		    the gate by walking the slots once the strike has written them -
		    amp[k] *= g0, amul[k] *= mul - is right for a cold bar and wrong for
		    every re-strike. On a bar still ringing, amp[k] is the OLD strike's
		    ring, which already carries the gate gain it was struck with, so
		    multiplying it again applies the fold twice; and amul/dmul are SET by
		    the strike, not accumulated, so multiplying them compounds the droop
		    once per hit until a rolled bar dies in a fraction of its decay.
		    Here there is nothing to get wrong. lv is this strike's own
		    contribution and d is the decay this strike is asking for, both before
		    they meet the ring, so each hit carries its own gate gain and its own
		    folded decay and the ring keeps the one it was struck with. A roll
		    costs exactly what one note costs, which is the whole point of the
		    pool. */
		if (vfon[v]) {
			gbreal g0 = pool_lpmag(f, pf_fgo);
			lv *= g0;
			if (pf_thalf > GBK(0.0)) {
				gbreal g1 = pool_lpmag(f, pf_fgh);
				d *= exp(-log(g0 / g1) / pf_thalf);
			}
		}
		/*  which table THIS PARTIAL reads. Everything but a
		    Metal partial under a working gate reads the voice's own wave, exactly
		    as before. */
		wsel[k] = (unsigned char)wv;
#if GB_METFIX
		if (wv == 8 && vfon[v] && pf_fgo > GBK(0.0)) {
			gbreal fw = f < SR * GBK(0.499) ? f : SR * GBK(0.499);
			gbreal ww = tan(M_PI * fw / SR) / pf_fgo;
			int b = (int)floor(log(ww / MET_WLO) / log(GBK(2.0)) + GBK(0.5));
			if (b < 0) { b = 0; }
			if (b > GB_METBANDS - 1) { b = GB_METBANDS - 1; }
			wsel[k] = (unsigned char)(NWAVE + b);
		}
#endif
#endif
		/* ITERATE ONLY THE PARTIALS BELOW NYQUIST. A partial over the
		   fold has its level set to exactly 0 on the line above - and would
		   then be multiplied, phase-advanced, table-read and added every sample
		   for the rest of its life, to produce exactly nothing. nact is the
		   count the run loop needs: one past the HIGHEST slot that is
		   under Nyquist, not the number of them, because at BRIGHT 1 the
		   ratios are in the order they were rolled and a low slot can
		   carry a high ratio, so the live ones are not a prefix. A slot
		   inside the count that is over the fold still costs its update
		   and still adds its exact zero, so this is bit-identical by
		   construction; at BRIGHT 0, where the ratios are sorted, it is
		   also the exact count. */
		if (f < nyq) { nact = i + 1; }
		inc[k] = PH_SET(f / SR);
		/* one rate's pair is TWOHZ apart whatever the
		   partial is, so its half-difference is a constant and not a
		   multiple of f. Every other wave's is f * th, which is 0 for the
		   ten that do not read the second table at all. */
		inc2[k] = (wv == 11) ? (TWOHZ * GBK(0.5) / SR) : (f * th / SR);
		/* The phase this strike's own partial starts at: the ramp pluck
		   starts every partial in phase, the burst scatters them, which is
		   the whole of the difference between the two, both of them reading the
		   wavetable. The scatter is slot 3 + partial of this strike's draws,
		   which is hash32's stream 16 + partial - an integer hash and not a
		   float stepped by 37.1 and run through sin(). */
		{
			gbreal ps = (pk == 0) ? GBK(0.0) : tvhum[v][3 + i];
			/* and what this slot's resonator already holds */
			gbreal a0 = (i < livenp) ? amp[k] : GBK(0.0);
			gbreal ad;
			/*  THE AMPLITUDE IS LEFT WHERE IT FROZE, on purpose.
			    A retired slot's envelope stopped too, so it sits just under the
			    dead floor instead of far below it. Advancing it as well looks
			    right and is a trap: for a fast-decaying high partial over a
			    long gap the correction is pow(0.9984, 110000) = 1e-75, which
			    takes a float amplitude clean through its smallest normal to
			    EXACTLY ZERO - and the GROW_FLOOR clamp below only rescues a
			    POSITIVE amplitude, so the slot drops into the cold branch and
			    resets the phase this fix just went to the trouble of advancing.
			    Celesta at DECAY 8 did exactly that, and stayed at -33 dB while
			    every other case came down to -60.
			    It costs nothing to leave it: the growth window ends on
			    (ad + lv) * d^agn and lv dominates, so where the amplitude
			    restarts from cannot be heard. Measured: the slot amplitudes
			    100 ms after a re-strike agree to 0.02 dB either way. */
			(void)odec;
			/* GROW_FLOOR, above: a denormal ring makes an infinite
			   growth factor and a NaN two samples later */
			if (a0 > GBK(0.0) && a0 < lv * GROW_FLOOR) {
				a0 = lv * GROW_FLOOR;
			}
			ad = (i < wasnp) ? a0 : GBK(0.0);
			gbreal p0 = PH_TURNS(ph[k]), q0 = ph2[k];
			/* the plain decay this strike asked for, which is what the slot
			   runs on once the growth window is over */
			amul[k] = d;
			if (ad == GBK(0.0)) {
				/* A COLD SLOT: a bar that has died away, a slot the run
				   loop was not iterating, or one over the fold whose
				   amplitude is exactly 0. The plain assignment, to the bit. */
				ph[k] = PH_SET(ps);
				ph2[k] = GBK(0.25);
				amp[k] = lv;
				dmul[k] = d;
			} else {
				/* A RINGING SLOT IS NOT TOUCHED. Its
				   phase, its shimmer phase and its amplitude all go on from
				   where they were, so the waveform has no step in it; the
				   strike's own lv arrives over the growth window as a
				   multiplier on top of the new decay. A slot struck with
				   lv 0 - one that has just gone over the fold - grows by
				   exactly 1, so it simply carries on with the new ring.
				   The amplitude is written back because GROW_FLOOR may
				   have lifted it; where it did not, this writes the number
				   that was already there. */
				amp[k] = ad;
				dmul[k] = d * pow((ad + lv) / ad, GBK(1.0) / agn);
				/*  AND IF IT HAD RETIRED, wake it where it would have been.
				    It stopped advancing on sample vret[k]; the turns it missed
				    are oinc per sample, and only the fraction of a turn means
				    anything. In float the product carries about 1e-4 of a turn
				    at a gong's gap and 1 % of one at eight seconds of a high
				    partial, which is inaudible as an absolute phase - and the
				    alternative, advancing retired slots as they sit, would put
				    the work back in the audio block that retiring them took
				    out. */
				if (vret[k] != 0) {
					/*  MINUS ONE, and it is worth a line. The sweep drops a slot AFTER the
				    partial loop has run for sample j, so the slot has already advanced
				    for that sample; the gap to the next one to be rendered is
				    samp_now - 1 - vret[k]. Off by that one, the woken phase lands a
				    whole increment out - which for the eighth partial of a gong is a
				    tenth of a turn, and measurably wrong. With it, the woken phase
				    matches a slot that never retired to about 1e-3 of a turn, which
				    is the float product's own precision. */
					gbreal gap = (gbreal)(samp_now - vret[k] - 1);
					gbreal adv;
#if GB_INT_PHASE
					/*  AN INTEGER PHASE MAKES THE FIRST HALF OF THIS EXACT. A
					    32-bit phase times a sample count wraps mod 2^32 by
					    itself, which is precisely the turns-modulo-one
					    wanted, so there is no float product and none of the
					    1e-3 of a turn a float phase leaves behind. */
					ph[k] = (gbphase)(ph[k] + oinc * (gbphase)(samp_now - vret[k] - 1));
					p0 = PH_TURNS(ph[k]);
#else
					adv = oinc * gap;
					adv -= floor(adv);
					p0 += adv; p0 -= floor(p0);
					ph[k] = p0;
#endif
					adv = oinc2 * gap;
					adv -= floor(adv);
					q0 += adv; q0 -= floor(q0);
					ph2[k] = q0;
				}
			}
			vret[k] = 0;              /* running again, either way */
			if (DUMPSTRIKE) {
				/* THE CLICK, IN ONE NUMBER. Three partial sums, all of them
				   before the gate, the attack ramp and the master, because
				   the partial sum is where the click is born:
				     ring   what this voice was sounding on the sample
				            before the strike
				     cold   what the strike's own partial sounds on its
				            first sample, which on a silent bar is the whole
				            of it and is the step the instrument has always
				            had at a cold strike
				     after  what the voice is sounding on the sample after
				   and step = after - ring is what the strike moved. It is
				   exactly 0 on a ringing bar and `cold` on a silent one. A
				   strike that RESTARTS a ringing bar reads cold - ring
				   instead: the whole ring, thrown away in one sample. */
				gbreal m0 = shim(dssw0, q0);
				gbreal mn = shim(vsw[v], ph2[k]);
				dsring += a0 * wav_at(dswave0, p0) * m0;
				/* a cold partial starts at ph2 0.25, where the shimmer is
				   exactly 1, so the strike's own term needs no factor */
				dscold += lv * wav_at(wv, ps);
				dsafter += amp[k] * wav_at(wv, PH_TURNS(ph[k])) * mn;
			}
		}
	}
#ifndef GB_EMBED
	if (DUMPSTRIKE) {
		printf("strike v=%d pluck=%d wave=%d np=%d ringing=%d "
		       "ring=%.17g cold=%.17g after=%.17g step=%.17g\n",
		       v, pk, wv, npv, livenp, (double)dsring, (double)dscold,
		       (double)dsafter, (double)(dsafter - dsring));
	}
#endif
	/* the growth window, and the ramp pluck's 1 ms
	   fade-in, which is for a bar that was SILENT. On a ringing one that
	   ramp cut the ring to zero for a sample and faded it back in, which at
	   PARTIALS 1 was the whole of the click. A bar with a growth window
	   keeps whatever the ramp had got to - the ring is never scaled. */
	vagr[v] = grew ? agn : 0;
	if (!grew) { vatk[v] = (pk == 0) ? GBK(0.0) : GBK(1.0); }
	/* what a drum latches at the strike, beside
	   everything a gong latches. */
	vdrm[v] = drm;
	if (drm == 1) {
		/* THE KICK'S PITCH DROP. The ping starts KDROP above its tune and
		   falls back to it, which is what hitting a resonator sounds like
		   and is the whole difference between a woody thump and a sine.
		   vki is the increment it is falling back TO - what the partial
		   loop just wrote - so the drop is one multiply a sample on one
		   voice and nothing per partial. */
		vki[v] = PH_TURNS(inc[base]);
		vkd[v] = GBK(1.0) + DR_KDROP;
	}
	if (drm == 2 || drm == 3) {
		/* THE HAT'S BAND - AND THE CLAP'S, which is the same band at its
		   own centre and its own width, which is why the clap is not new
		   DSP. Latched here like every other thing a voice renders with,
		   so a RECAST cannot reach a hit that is still sounding. A
		   state-variable band-pass: its three coefficients are fixed for
		   the length of a hit, so the divide is here and not per sample,
		   and vhk holds the band's peak gain at 1 whatever RECAST chose
		   for its width. */
		gbreal cf = (drm == 2) ? DR_HCF : DR_CCF;
		gbreal qq = (drm == 2) ? DR_HQ : DR_CQ;
		gbreal hgt = tan(M_PI * clampd(cf, GBK(200.0), SR * GBK(0.45)) / SR);
		gbreal hkk = GBK(1.0) / qq;
		gbreal ha1 = GBK(1.0) / (GBK(1.0) + hgt * (hgt + hkk));
		vha1[v] = ha1;
		vha2[v] = hgt * ha1;
		vha3[v] = hgt * hgt * ha1;
		vhk[v] = hkk;
	}
	/* THE RIM'S CLICK. The burst pluck's own noise transient, which a
	   drum otherwise never gets - a millisecond of noise over one very short
	   tone, which is what a rim shot is. No new DSP, and the only place in the
	   kit where the noise is a transient rather than a band. */
	if (drm == 4) {
		vbur[v] = RIMCLKMS * GBK(0.001) * SR;
		vnoi[v] = g * lvar * RIMCLK * DR_RCLK;
	} else {
		vbur[v] = (pk == 0) ? GBK(0.0) : BURSTMS * GBK(0.001) * SR;
		vnoi[v] = g * lvar * BGAIN;
	}
	/* --keepvoices turns the lifecycle off WHOLE: the full partial
	   count as well as the voice that never dies, so that the flag means one
	   thing and the frozen regressions get exactly that arithmetic. */
	cap_keys(v);                          /* a gong past the cap takes its room */
	vgnew[v] = 1;                         /* the gate's control-rate grid starts here */
	vfade[v] = GBK(1.0);                  /* this slot is not a stolen one any more */
	vfadek[v] = GBK(0.0);
	vstart[v] = ++strike_seq;             /* for "the oldest", next time */
	vnp[v] = RECLAIM ? nact : npv;
	{   /* the whole bank is in the running again, in slot order */
		int q;
		for (q = 0; q < vnp[v]; q++) { plist[base + q] = (unsigned char)q; }
		vna[v] = vnp[v];
		vpct[v] = GBCTL;
	}
	if (vnp[v] > 0) { live_add(v); }      /* it is sounding now */
	vramp[v] = GBK(1000.0) / (ATKMS * SR);
	vwave[v] = wv;
	vpl[v] = tpanL[v];
	vpr[v] = tpanR[v];

	/* which VOICE this half is on, and if it is the Tine, the
	   pickup's drive for THIS strike. The drive comes off the strike's own
	   force and off this strike's HUMAN level draw - the same draw, so a hit
	   that rolls louder also barks harder. At HUMAN 0 lvar is exactly 1, so
	   two strikes of the same force are identical. vdc1 and vdc2 are left
	   alone on purpose, like vlg and the filter states: a strike resets
	   nothing here. */
	{
		int tn = cyc ? VOICE2 : VOICE;
		gbreal tdrv = g * lvar;
		gbreal tpg = 1 + VMPDR[tn] * tdrv;
		gbreal tpi = VMPIN[tn];
		vtin[v] = NOPICKUP ? GBK(0.0) : VMPK[tn];
		vpre[v] = tpi * tpg;
		/* The drive is a gain INTO the shaper and comes all the way back
		   out after it, so a soft strike passes the pickup at unity and a
		   hard one is compressed by the shaper's own curve - which is what
		   a pickup and the amp behind it do, and is why the VOICE switch is
		   not also a volume control. */
		vpost[v] = GBK(1.0) / (tpi * tpg);
		vasym[v] = VMPAS[tn] * tdrv;
	}
	/* vlg, fic1 and fic2 are deliberately left alone: a strike pings the
	   gate, it does not reset it */
}

/* A division of TEMPO: DIVTICKS ticks of 60000/(TEMPO*STEP_TICKS) ms each,
   clamped to the four seconds of tape the line actually holds - four, because
   two bars is four seconds at the factory tempo. The same arithmetic as
   divMs() and clampMs() in gb_roll.js, and the numbers the panel shows. */
static gbreal div_ms(int d)
{
	return DIVTICKS[d] * (GBK(60000.0) / (TEMPO * STEP_TICKS));
}

static gbreal clamp_ms(gbreal ms)
{
	if (ms < MS_LO) { ms = MS_LO; }
	if (ms > MS_HI) { ms = MS_HI; }
	return ms;
}

/* the box if it has been dragged since, otherwise the division worked out at
   the tempo in force. */
static gbreal echo_ms(void)
{
	return clamp_ms(ECHO_FREE ? ECHO_MS : div_ms(ECHO_DIV));
}

static gbreal hock_ms_now(void)
{
	return clamp_ms(HOCK_FREE ? HOCK_MS : div_ms(HOCK_DIV));
}

#ifdef GB_NO_SPACE
/*  SPACE left out, for the FM-1 (the firmware builds this file with -DGB_NO_SPACE).

    The tape echo and the plate are the whole of SPACE, and their lines come to
    1,828,236 bytes of static memory - more than the chip has in .bss and pool put
    together - against about 175 KB for everything else in this file.

    Leaving them out cannot change what the pool app sounds like. Both effects are
    SENDS: run_sample adds `ecwet * ECHO_AMT + rvwl * REV_AMT` to the dry sum, and
    that app gives neither amount a control, so both amounts are zero and both
    terms are exactly zero already. The stub returns the zeros the real code returns
    when nothing has been sent into it.

    run_sample's own source is untouched by this, so the reference build (without
    GB_NO_SPACE) is the same program it was and the bit-identical gate still
    measures the whole of it.  */
static void space_init(void) { }

static void space_run(gbreal ecdry, gbreal rvdry,
                      gbreal *ecout, gbreal *wlout, gbreal *wrout)
{
	(void)ecdry; (void)rvdry;
	*ecout = 0; *wlout = 0; *wrout = 0;
}
#else
/* ---- SPACE: the tape echo, then the plate ------------------------------
   A transcription of the same block in the gen~ codebox, line for line. The
   plate is Jon Dattorro's, from "Effect Design, Part 1:
   Reverberator and Other Filters", JAES 45(9), 1997: a bandwidth filter,
   four input diffusers, and a tank of two halves in a figure of eight, each
   half a modulated allpass, a long delay, a damping filter, a second
   allpass and a second delay, with fourteen output taps read from inside
   the tank's lines. His lengths are samples at 29761 Hz and are scaled here.

   Charles Vestal's AMB-1 for the FM-1 (GPL-3.0-only) is credited in
   README.md for showing that this plate runs on the device. It is not
   borrowed from: this is written from the paper, which is also where AMB-1's
   came from, so no GPL code is in this file.

   Both effects are SENDS, and at amount 0 the wet terms are multiplied by
   zero and added, so the dry path is bit for bit the instrument without
   SPACE - which is a measurement and not a claim. Both also stop running
   once they have gone quiet, so an effect that is off is free. */
static GB_POOL gbreal rvd1[462], rvd2[350], rvd3[1230], rvd4[900];
static GB_POOL gbreal rvl1[2240], rvl2[14400], rvl3[5830], rvl4[12030];
static GB_POOL gbreal rvr1[3000], rvr2[13640], rvr3[8600], rvr4[10240];
static gbreal ecln[384008];   /* four seconds at 96 kHz */
static int rvp1, rvp2, rvp3, rvp4, rvq1, rvq2, rvq3, rvq4;
static int rvs1, rvs2, rvs3, rvs4, ecp;
/* the twelve line lengths and the fourteen taps, Dattorro's numbers scaled
   to this samplerate once at boot */
static const int RV_LEN[12] = { 142, 107, 379, 277,
                                672, 4453, 1800, 3720,
                                908, 4217, 2656, 3163 };
static const int RV_TAP[14] = { 266, 2974, 1913, 1996, 1990, 187, 1066,
                                353, 3627, 1228, 2673, 2111, 335, 121 };
static int rvn1, rvn2, rvn3, rvn4, rvm1, rvm2, rvm3, rvm4;
static int rvo1, rvo2, rvo3, rvo4;
static int rvtl1, rvtl2, rvtl3, rvtl4, rvtl5, rvtl6, rvtl7;
static int rvtr1, rvtr2, rvtr3, rvtr4, rvtr5, rvtr6, rvtr7;
static gbreal rvxc, rvbw, rvdl_, rvdr_, rvlc, rvls, rvlx, rvly, rvrun;
/* which room scale the lengths above were built for, so that REVERB SIZE
   rebuilds them and holding it still costs a compare */
static gbreal rvlast = -1;
static gbreal rvsc_;
static gbreal ecmax, eclp, eck, ecms, ecrun;
/* the tape's loop coefficient against ECHO TONE, built
   at boot exactly as the gen~ code builds its ectab, plus the tilt's own
   fixed pole and the three tilt states */
static GB_POOL gbreal ectab[129];
static gbreal spctk, ectlt, rvtll, rvtlr;

/* the twelve lengths and the fourteen taps, at this
   samplerate and in this room. Everything scales by the one factor, so the
   plate is the same figure in a smaller box and no tap can outrun the line
   it reads from. Called when REVERB SIZE has moved and not per sample - the
   same rule the gen~ code follows, where rebuilding twenty-six constants a
   sample would be twenty-six for nothing. */
static void space_room(gbreal room)
{
	gbreal sc = rvsc_ * room;
	int n[12], t[14], i;
	rvlast = room;
	for (i = 0; i < 12; i++) {
		n[i] = (int)floor(RV_LEN[i] * sc);
		if (n[i] < 1) { n[i] = 1; }
	}
	for (i = 0; i < 14; i++) {
		t[i] = (int)floor(RV_TAP[i] * sc);
		if (t[i] < 1) { t[i] = 1; }
	}
	rvn1 = n[0];  rvn2 = n[1];  rvn3 = n[2];  rvn4 = n[3];
	rvm1 = n[4];  rvm2 = n[5];  rvm3 = n[6];  rvm4 = n[7];
	rvo1 = n[8];  rvo2 = n[9];  rvo3 = n[10]; rvo4 = n[11];
	rvtl1 = t[0]; rvtl2 = t[1]; rvtl3 = t[2]; rvtl4 = t[3];
	rvtl5 = t[4]; rvtl6 = t[5]; rvtl7 = t[6];
	rvtr1 = t[7]; rvtr2 = t[8]; rvtr3 = t[9]; rvtr4 = t[10];
	rvtr5 = t[11]; rvtr6 = t[12]; rvtr7 = t[13];
	rvxc = 16 * sc;
}

/* the law itself: the room scale and the tank decay
   this REVERB SIZE asks for. One function, so gen~ has one shape to match. */
static gbreal rev_room(gbreal size)
{
	if (size < REV_SPLIT) {
		return REV_SMIN + (1 - REV_SMIN) * (size / REV_SPLIT);
	}
	return GBK(1.0);
}

static gbreal rev_dec(gbreal size)
{
	if (size < REV_SPLIT) {
		return REV_DLO + (REV_DMIN - REV_DLO) * (size / REV_SPLIT);
	}
	return REV_DMIN + REV_DSPAN * (size - REV_SPLIT) / (1 - REV_SPLIT);
}

static void space_init(void)
{
	int i;
	rvsc_ = (SR < GBK(96000.0) ? SR : GBK(96000.0)) / GBK(29761.0);
	rvlast = -1;
	space_room(rev_room(REV_SIZE));
	/* the excursion LFO as a rotating pair: no sin or cos per sample */
	rvlc = cos(2 * M_PI * REV_LFOHZ / SR);
	rvls = sin(2 * M_PI * REV_LFOHZ / SR);
	rvlx = 1; rvly = 0;
	ecmax = floor(4 * SR); if (ecmax > 384000) { ecmax = 384000; }
	ecms = GBK(0.25) * SR;
	eck = 1 - exp(-2 * M_PI * ECHO_DARK / SR);
	/* the loop filter's coefficient against ECHO TONE,
	   log-spaced around ECHO_DARK, and the tilt's own fixed pole */
	for (i = 0; i < 129; i++) {
		gbreal hz = ECHO_DARK * pow(ECHO_TONESPAN, i / GBK(64.0) - GBK(1.0));
		gbreal k = 1 - exp(-2 * M_PI * hz / SR);
		ectab[i] = clampd(k, GBK(0.00001), GBK(0.999));
	}
	spctk = 1 - exp(-2 * M_PI * SPC_PIV / SR);
	ectlt = 0; rvtll = 0; rvtlr = 0;
	TPDCR = 1 - 2 * M_PI * TP_DCHZ / SR;
	kdropk = exp(-GBK(1.0) / (KDROPMS * GBK(0.001) * SR));
	memset(rvd1, 0, sizeof rvd1); memset(rvd2, 0, sizeof rvd2);
	memset(rvd3, 0, sizeof rvd3); memset(rvd4, 0, sizeof rvd4);
	memset(rvl1, 0, sizeof rvl1); memset(rvl2, 0, sizeof rvl2);
	memset(rvl3, 0, sizeof rvl3); memset(rvl4, 0, sizeof rvl4);
	memset(rvr1, 0, sizeof rvr1); memset(rvr2, 0, sizeof rvr2);
	memset(rvr3, 0, sizeof rvr3); memset(rvr4, 0, sizeof rvr4);
	memset(ecln, 0, sizeof ecln);
	rvp1 = rvp2 = rvp3 = rvp4 = 0;
	rvq1 = rvq2 = rvq3 = rvq4 = 0;
	rvs1 = rvs2 = rvs3 = rvs4 = 0;
	ecp = 0;
	rvbw = rvdl_ = rvdr_ = rvrun = 0;
	eclp = ecrun = 0;
}

/* dry in, the echo's return and the plate's two channels out */
/* the tape's in-loop coefficient, read off the table
   with the same linear interpolation the gen~ code uses. */
static gbreal echo_k(void)
{
	gbreal x = clampd(ECHO_TONE, 0, 1) * GBK(128.0);
	int i0 = (int)x;
	gbreal fr = x - i0;
	int i1 = (i0 + 1 > 128) ? 128 : i0 + 1;
	return ectab[i0] * (1 - fr) + ectab[i1] * fr;
}

/* each effect gets its own dry send, because the
   accompaniment may be in one and not the other. */
static void space_run(gbreal ecdry, gbreal rvdry,
                      gbreal *ecout, gbreal *wlout, gbreal *wrout)
{
	gbreal ecwet = 0, rvwl = 0, rvwr = 0;
	gbreal rvri = 0, rvz = 0, rvv = 0, rvy = 0, rvx = 0, rvrd = 0, rvfr = 0;
	gbreal rvdec, rvin, rvnx, rvny, rvlout, rvrout, rvwla, rvwra;
	gbreal ecwant, eri, efr, ecin;
	int rvi0, rvi1, ei0, ei1;

	/* ---- the tape echo. One mono head; the time is a division of TEMPO,
	   which gb_roll.js works out. The head GLIDES to a new time instead of
	   jumping, which is what tape does and what stops the click, and the
	   one-pole is inside the feedback loop, so every repeat comes back
	   darker than the one before. */
	if (ECHO_AMT > 0) { ecrun = ECHO_TAIL * SR; }
	if (ecrun > 0) {
		ecrun -= 1;
		ecwant = clampd(echo_ms() * GBK(0.001) * SR, 1, ecmax - 2);
		ecms = ecms + (ecwant - ecms) * ECHO_GLIDE;
		eri = ecp - ecms;
		if (eri < 0) { eri += ecmax; }
		ei0 = (int)floor(eri);
		efr = eri - ei0;
		ei1 = ei0 + 1; if (ei1 >= (int)ecmax) { ei1 -= (int)ecmax; }
		ecwet = ecln[ei0] * (1 - efr) + ecln[ei1] * efr;
		/* how fast the repeats darken, off the table */
		eck = echo_k();
		eclp = eclp + (ecwet - eclp) * eck;
		ecin = (ECHO_AMT > 0) ? ecdry : 0;
		ecln[ecp] = ecin + eclp * ECHO_FB;
		ecp += 1; if (ecp >= (int)ecmax) { ecp = 0; }
		/* ---- TONE, on the wet and nothing else.
		   A first-order tilt: one pole at SPC_PIV splits the repeats into
		   a low half and a high half and the knob trades one for the
		   other, so at 0.5 the two gains are 1 and 1 and low + high is
		   the signal back to the bit. Before the plate, so the plate
		   hears the repeats as TONE leaves them. */
		{
			gbreal tl = ECHO_TONE * 2 - 1;
			ectlt = ectlt + (ecwet - ectlt) * spctk;
			ecwet = ectlt * (1 - tl) + (ecwet - ectlt) * (1 + tl);
		}
		/* it runs on while there is anything left to hear, and then stops:
		   the line flushes itself, so switching the send back on never
		   replays something from four seconds ago */
		if (fabs(ecwet) > SPC_EPS) { ecrun = ECHO_TAIL * SR; }
	}

	/* ---- the plate */
	if (REV_AMT > 0) { rvrun = REV_TAIL * SR; }
	if (rvrun > 0) {
		rvrun -= 1;
		/* the law is rev_dec()/rev_room(), and the
		   lines are rebuilt only when the room has actually moved */
		rvdec = rev_dec(REV_SIZE);
		if (rev_room(REV_SIZE) != rvlast) { space_room(rev_room(REV_SIZE)); }
		rvin = (REV_AMT > 0) ? (rvdry + ecwet * ECHO_AMT) : 0;
		rvnx = rvlx * rvlc - rvly * rvls;
		rvny = rvlx * rvls + rvly * rvlc;
		rvlx = rvnx; rvly = rvny;
		rvbw = rvbw + (rvin - rvbw) * REV_BW;
		rvx = rvbw;
		rvri = rvp1 - rvn1;
		if (rvri < 0) { rvri += 462; }
		rvz = rvd1[(int)rvri];
		rvv = rvx + REV_ID1 * rvz;
		rvx = rvz - REV_ID1 * rvv;
		rvd1[(int)rvp1] = rvv;
		rvp1 += 1; if (rvp1 >= 462) { rvp1 = 0; }
		rvri = rvp2 - rvn2;
		if (rvri < 0) { rvri += 350; }
		rvz = rvd2[(int)rvri];
		rvv = rvx + REV_ID1 * rvz;
		rvx = rvz - REV_ID1 * rvv;
		rvd2[(int)rvp2] = rvv;
		rvp2 += 1; if (rvp2 >= 350) { rvp2 = 0; }
		rvri = rvp3 - rvn3;
		if (rvri < 0) { rvri += 1230; }
		rvz = rvd3[(int)rvri];
		rvv = rvx + REV_ID2 * rvz;
		rvx = rvz - REV_ID2 * rvv;
		rvd3[(int)rvp3] = rvv;
		rvp3 += 1; if (rvp3 >= 1230) { rvp3 = 0; }
		rvri = rvp4 - rvn4;
		if (rvri < 0) { rvri += 900; }
		rvz = rvd4[(int)rvri];
		rvv = rvx + REV_ID2 * rvz;
		rvx = rvz - REV_ID2 * rvv;
		rvd4[(int)rvp4] = rvv;
		rvp4 += 1; if (rvp4 >= 900) { rvp4 = 0; }
		/* the cross-feeds, read before anything is written this sample: the two
		   long delays at the end of each half are what break the loop */
		rvri = rvs4 - rvo4;
		if (rvri < 0) { rvri += 10240; }
		rvrout = rvr4[(int)rvri];
		rvri = rvq4 - rvm4;
		if (rvri < 0) { rvri += 12030; }
		rvlout = rvl4[(int)rvri];
		/* ---- the left half */
		rvy = rvx + rvdec * rvrout;
		rvrd = rvm1 + rvxc * rvlx;
		rvri = rvq1 - rvrd;
		if (rvri < 0) { rvri += 2240; }
		rvi0 = (int)floor(rvri);
		rvfr = rvri - rvi0;
		rvi1 = rvi0 + 1; if (rvi1 >= 2240) { rvi1 -= 2240; }
		rvz = rvl1[rvi0] * (1 - rvfr) + rvl1[rvi1] * rvfr;
		rvv = rvy + REV_DD1 * rvz;
		rvy = rvz - REV_DD1 * rvv;
		rvl1[(int)rvq1] = rvv;
		rvq1 += 1; if (rvq1 >= 2240) { rvq1 = 0; }
		rvri = rvq2 - rvm2;
		if (rvri < 0) { rvri += 14400; }
		rvz = rvl2[(int)rvri];
		rvl2[(int)rvq2] = rvy;
		rvq2 += 1; if (rvq2 >= 14400) { rvq2 = 0; }
		rvdl_ = rvdl_ + (rvz - rvdl_) * (1 - REV_DAMP);
		rvy = rvdl_ * rvdec;
		rvri = rvq3 - rvm3;
		if (rvri < 0) { rvri += 5830; }
		rvz = rvl3[(int)rvri];
		rvv = rvy + REV_DD2 * rvz;
		rvy = rvz - REV_DD2 * rvv;
		rvl3[(int)rvq3] = rvv;
		rvq3 += 1; if (rvq3 >= 5830) { rvq3 = 0; }
		rvl4[(int)rvq4] = rvy;
		rvq4 += 1; if (rvq4 >= 12030) { rvq4 = 0; }
		/* ---- the right half */
		rvy = rvx + rvdec * rvlout;
		rvrd = rvo1 + rvxc * rvly;
		rvri = rvs1 - rvrd;
		if (rvri < 0) { rvri += 3000; }
		rvi0 = (int)floor(rvri);
		rvfr = rvri - rvi0;
		rvi1 = rvi0 + 1; if (rvi1 >= 3000) { rvi1 -= 3000; }
		rvz = rvr1[rvi0] * (1 - rvfr) + rvr1[rvi1] * rvfr;
		rvv = rvy + REV_DD1 * rvz;
		rvy = rvz - REV_DD1 * rvv;
		rvr1[(int)rvs1] = rvv;
		rvs1 += 1; if (rvs1 >= 3000) { rvs1 = 0; }
		rvri = rvs2 - rvo2;
		if (rvri < 0) { rvri += 13640; }
		rvz = rvr2[(int)rvri];
		rvr2[(int)rvs2] = rvy;
		rvs2 += 1; if (rvs2 >= 13640) { rvs2 = 0; }
		rvdr_ = rvdr_ + (rvz - rvdr_) * (1 - REV_DAMP);
		rvy = rvdr_ * rvdec;
		rvri = rvs3 - rvo3;
		if (rvri < 0) { rvri += 8600; }
		rvz = rvr3[(int)rvri];
		rvv = rvy + REV_DD2 * rvz;
		rvy = rvz - REV_DD2 * rvv;
		rvr3[(int)rvs3] = rvv;
		rvs3 += 1; if (rvs3 >= 8600) { rvs3 = 0; }
		rvr4[(int)rvs4] = rvy;
		rvs4 += 1; if (rvs4 >= 10240) { rvs4 = 0; }
		/* ---- the fourteen output taps. Each channel reads four places in the
		   OTHER half and three in its own, with Dattorro's signs, which is what
		   makes one mono tank come out as two decorrelated channels. */
		rvwla = 0;
		rvri = rvs2 - rvtl1;
		if (rvri < 0) { rvri += 13640; }
		rvwla += rvr2[(int)rvri];
		rvri = rvs2 - rvtl2;
		if (rvri < 0) { rvri += 13640; }
		rvwla += rvr2[(int)rvri];
		rvri = rvs3 - rvtl3;
		if (rvri < 0) { rvri += 8600; }
		rvwla -= rvr3[(int)rvri];
		rvri = rvs4 - rvtl4;
		if (rvri < 0) { rvri += 10240; }
		rvwla += rvr4[(int)rvri];
		rvri = rvq2 - rvtl5;
		if (rvri < 0) { rvri += 14400; }
		rvwla -= rvl2[(int)rvri];
		rvri = rvq3 - rvtl6;
		if (rvri < 0) { rvri += 5830; }
		rvwla -= rvl3[(int)rvri];
		rvri = rvq4 - rvtl7;
		if (rvri < 0) { rvri += 12030; }
		rvwla -= rvl4[(int)rvri];
		rvwra = 0;
		rvri = rvq2 - rvtr1;
		if (rvri < 0) { rvri += 14400; }
		rvwra += rvl2[(int)rvri];
		rvri = rvq2 - rvtr2;
		if (rvri < 0) { rvri += 14400; }
		rvwra += rvl2[(int)rvri];
		rvri = rvq3 - rvtr3;
		if (rvri < 0) { rvri += 5830; }
		rvwra -= rvl3[(int)rvri];
		rvri = rvq4 - rvtr4;
		if (rvri < 0) { rvri += 12030; }
		rvwra += rvl4[(int)rvri];
		rvri = rvs2 - rvtr5;
		if (rvri < 0) { rvri += 13640; }
		rvwra -= rvr2[(int)rvri];
		rvri = rvs3 - rvtr6;
		if (rvri < 0) { rvri += 8600; }
		rvwra -= rvr3[(int)rvri];
		rvri = rvs4 - rvtr7;
		if (rvri < 0) { rvri += 10240; }
		rvwra -= rvr4[(int)rvri];
		rvwl = rvwla * REV_TAP;
		rvwr = rvwra * REV_TAP;
		/* and the plate's own tilt - the same two
		   lines a channel, on the wet taps and nowhere near the dry sum */
		{
			gbreal tl = REV_TONE * 2 - 1;
			rvtll = rvtll + (rvwl - rvtll) * spctk;
			rvwl = rvtll * (1 - tl) + (rvwl - rvtll) * (1 + tl);
			rvtlr = rvtlr + (rvwr - rvtlr) * spctk;
			rvwr = rvtlr * (1 - tl) + (rvwr - rvtlr) * (1 + tl);
		}
		if (fabs(rvwl) + fabs(rvwr) > SPC_EPS) { rvrun = REV_TAIL * SR; }
	}
	*ecout = ecwet; *wlout = rvwl; *wrout = rvwr;
}
#endif  /* GB_NO_SPACE */

/*  ONE VOICE FOR A WHOLE BLOCK.
 *
 *  Rendering a SAMPLE at a time - for each sample, walk the sounding voices and add
 *  each one in - makes every voice re-read its own thirty-odd scalars out of the
 *  arrays on every single sample: the gate's vactrol and its two filter states, the
 *  attack, the burst counter, the pickup's two DC states, the pan pair, and the rest.
 *  The fixed cost of HAVING a voice is then most of what a four-partial gong costs
 *  at all.
 *
 *  WHAT A BLOCK COSTS, measured on the unit against the TRUE per-block peak with the
 *  blocks timed one by one (a figure read off LOAD cannot see a single block at all,
 *  because LOAD is smoothed over sixteen of them):
 *
 *      nothing sounding            0.655 %      19 us   (the nlive == 0 shortcut)
 *      anything sounding, per block  2.04 %      59 us
 *      per gong                      4.87 %     141 us
 *      per partial, one table      1.0579 %    30.7 us
 *      two-table waves                x1.93             per partial, not per gong
 *
 *  over 24 readings from one gong to six and four partials to eight, 12 % to 130 % of
 *  a block, rms error 0.29 points and worst 0.68. THE PER-BLOCK TERM HAS TO BE ITS
 *  OWN: the mix buffers, the output stage and its tanh cost the same whether one gong
 *  is ringing or six, so charging them to the gongs overestimates a chord and
 *  underestimates a single strike.
 *
 *  AMB-1 (fm1-amb, the same platform) does not do this. It renders a BLOCK at a time:
 *  each voice runs for 256 samples with its state in registers, writing into a mix
 *  buffer, and only then does the next voice start. This is that shape.
 *
 *  WHAT MAKES IT BIT-IDENTICAL, which is the whole of this stage:
 *
 *    - The order of the additions is unchanged. A sample's mix is still built by
 *      adding the voices in ascending slot order, because voice v adds into mixL[j]
 *      before voice v+1 does, exactly as before. Floating-point addition is not
 *      associative, so this is the thing that had to be preserved and the only
 *      reason the gate can still be 32/32.
 *    - A voice that the reclaim empties mid-block stops contributing from that
 *      sample on, which is what the old live-list compaction did a sample later.
 *    - A block never spans a scheduled strike: gb_render stops the run at the sample
 *      a pending strike lands on, as AMB-1's en_render stops at a clock pulse.
 *    - THE NOISE. noise_() is one generator for the whole instrument, so the ORDER of
 *      the draws is audible. With one drawing voice or none, running it for a whole
 *      block consumes the generator in exactly the order the sample loop did. With
 *      two or more - two bursts inside 2 ms, or a hat beside a burst - it does not,
 *      so the driver falls back to a sample at a time for that block. It is the same
 *      body either way: voice_block(v, j, 1) IS the old inner loop. One engine.
 *      The device never reaches that path at all (PLUCK is 0 there, so vbur is 0, and
 *      the firmware strikes no drums), which is why it costs nothing where it counts.
 */
static long   NOW = 0;          /* the sample clock: the hocket is free of
                                   the tick, so it needs one - and the gate's
                                   control grid hangs off it, so it is declared
                                   up here where the render can see it     */

static GB_POOL gbreal mixL[GBLK], mixR[GBLK], mixC[GBLK], mixD[GBLK];
static GB_POOL gbreal obL[GBLK], obR[GBLK];

/*  One voice, n samples from j0, added into the mix. Its own state is read out of
 *  the arrays once here and written back once at the end; everything between is in
 *  registers, which is the saving. */
static void voice_block(int v, int j0, int n)
{
	const int base = v * NPMAX;
	/*  ONLY WHAT EVERY SAMPLE READS IS HELD HERE.
	
	    Everything the voice owns is some thirty-five scalars, and holding them
	    all here keeps every one alive from the first sample to the last. The
	    machine has sixteen registers, so most of them live on the stack
	    instead, and a float add in the tail becomes a load, a load, an add and
	    a store. So the values a gong NEVER READS are not carried past it.
	
	    What is left out: the kick's two, the hat and clap's six, the pickup's
	    five, the corner's three, One rate's two, and the burst's, the fade's
	    and the attack ramp's one each. Each is read from its array inside the
	    branch that wants it, which is the same load off a different base
	    register - and for a gong, a branch that never runs. Twenty-three
	    scalars and their spill slots, with not one arithmetic operation
	    moved.  */
	int   vnp_ = vnp[v], vwave_ = vwave[v], vfon_ = vfon[v], vagr_ = vagr[v];
	gbreal vsw_ = vsw[v];
	gbreal vatk_ = vatk[v], vbur_ = vbur[v];
	gbreal vlg_ = vlg[v], vping_ = vping[v], vclose_ = vclose[v];
	gbreal fic1_ = fic1[v], fic2_ = fic2[v];
	gbreal ge_ = vge[v], ged_ = vged[v];
	gbreal ga1_ = vga1[v], ga2_ = vga2[v], ga3_ = vga3[v];
	gbreal gd1_ = vgd1[v], gd2_ = vgd2[v], gd3_ = vgd3[v];
	int    vctl_ = vctl[v], vgnew_ = vgnew[v];
	int    na_ = vna[v], pct_ = vpct[v];
	unsigned char *pl = plist + base;
	gbreal vfade_ = vfade[v], vdead_ = vdead[v];
	gbreal vpl_ = vpl[v], vpr_ = vpr[v];
	int i, j, nv;
	/*  the things that cannot change inside a voice's
	    block, lifted clear of the sample loop.
	
	    They were declared inside it. The C said they were invariant and the
	    compiler did not believe it where it mattered: the wavetable row was
	    rebuilt every PARTIAL - reload the wave index off the stack, multiply
	    it by 260 with an integer multiply, add the array base - six
	    instructions of 39 for a pointer that is the same for the whole voice.
	    That is what register pressure looks like from the inside: voice_block
	    hoists some thirty-five per-voice scalars and the machine has sixteen
	    registers, so it spilled the loop's own values and rematerialised what
	    it could instead. Lifting these gives the allocator one fact it cannot
	    throw away. */
	const gbreal *wa = wavetab[vwave_];
/*  per-partial tables, and ONLY when the Metal fix is
    built in. Without it this is the same hoisted pointer it has always been,
    which is why nothing below needs a second copy and both 38-case gates are
    untouched. */
#if GB_POOLRENDER && GB_METFIX
#define GB_WA(K) (wavetab[wsel[K]])
#else
#define GB_WA(K) wa
#endif
	gbreal sw = vsw_;
	/* One rate is the one wave whose beat does not scale with pitch */
#ifdef GB_NO_ONE_COSINE
	int onerate = 0;
	/*  the shimmer's phase and rate are read inside the branch, so there is
	    nothing held here to mark used when the shared phase is held off. */
#else
	int onerate = (vwave_ == 11);
#endif
	/*  is this voice's plain sound a band of noise? The
	    hat and the clap, and nothing else - and it cannot change inside the
	    block either. */
	int noz = (vdrm[v] == 2 || vdrm[v] == 3);
#if GB_POOLRENDER
	/*  in a pooled render the gate is in the partials, so this voice has none -
	    which also puts the reclaim on the amplitude alone, as a pool's would be. */
	vfon_ = 0;
#endif
	/*  the other two tests on a float that cannot change inside the block. The
	    comparison is the same comparison; what changes is that a gong no longer
	    keeps two floats alive to make it every sample. */
	int iskick = (vdrm[v] == 1);
	int istine = (vtin[v] != 0);
	for (j = j0; j < j0 + n; j++) {
		gbreal vsl, vsr;
		gbreal s = 0;
		nv = vnp_;
		cost_part += na_;   /* what the loop actually runs, not what was struck */
		cost_voice += (nv > 0);
		if (nv > 0) {
			gbreal mv1 = GBK(1.0);
			/* the kick's pitch falls back to its tune.
			   One multiply and one multiply-add, OUTSIDE the partial loop,
			   because the kick has one partial and a gong must not pay for
			   this. */
			if (iskick) {
				gbreal kd = GBK(1.0) + (vkd[v] - GBK(1.0)) * kdropk;
				vkd[v] = kd;
				inc[base] = PH_SET(vki[v] * kd);
			}
			/*  ONE COSINE A VOICE. One rate's beat is
			    0.2 Hz in every slot and the slots share one phase, so this is
			    the SAME arithmetic the partial loop was doing - once instead
			    of once a partial. Eight partials paid for eight identical
			    phase advances, eight floors, eight index splits and eight
			    interpolated reads to arrive at eight copies of one number.
			    Not a control rate and not an approximation: it runs every
			    sample, so there is no staircase on the beat to interpolate
			    away, and what is left inside the loop is the one multiply
			    that was always there. */
			if (onerate) {
				gbreal p2 = vsh[v] + vshk[v], f2;
				int i2;
				p2 -= GB_TRUNC(p2);
				vsh[v] = p2;
				f2 = p2 * WLEN;
				i2 = (int)f2;
				f2 -= i2;
				mv1 = WREAD(wavetab[0], i2, f2);
			}
			/*  the partial bank, as ONE body and two
			    specialisations. Ten of the thirteen waves never read the
			    second table, and `sw` cannot change inside a voice's block,
			    so the test belongs outside the loop and not in it. The
			    arithmetic is the macro, written once; only the test moves,
			    which is why this is still bit-identical.

			    It has to be done by hand. At -O2 clang unswitched this loop
			    itself; once the loop moved inside voice_block, which is a
			    much bigger function, it stopped - and a plain Sine partial
			    went from 39 issue slots to 50, paying for a branch and the
			    register pressure of a second oscillator it never uses.

			    The hat and the clap keep their envelope in slot 0 and their
			    SOUND in the band below, so slot 0's table read is not added -
			    and METAL's partials, in the slots above it, are.  */
/*  ONE partial: the body, for the odd one left over and for a bank of one. */
#define GB_ONE(IDX, SECOND, ADD, n)                                     \
				{                                                       \
				int pi = IDX(n), k = base + pi, idx;                    \
				gbreal e, fr, wm;                                       \
				gbphase p;                                              \
				e = amp[k] * dmul[k];                                   \
				amp[k] = e;                                             \
				p = PH_STEP(ph[k], inc[k]);                             \
				ph[k] = p;                                              \
				idx = PH_INDEX(p);                                      \
				fr  = PH_FRACT(p);                                      \
				wm = WREAD(GB_WA(k), idx, fr);                          \
				SECOND(k, wm)                                           \
				ADD(pi, e, wm)                                          \
				}
/*  TWO PARTIALS IN ONE BODY.
 *
 *  One partial at a time, the loop is 86 cycles a sample for 39 issue slots -
 *  0.45 instructions a cycle against a dual-issue ceiling of 2 - because it is
 *  one serial chain fourteen operations long and every float op waits on the
 *  one before. Taking instructions out of it removes less time than it removes
 *  instructions. What fills the stalls is a SECOND, INDEPENDENT chain, which
 *  AMB-1 gets for free from having five unrelated state updates a sample and
 *  this loop never has.
 *
 *  So two partials are done side by side, their operations interleaved in pairs
 *  so the compiler cannot help but overlap them. It is bit-identical because
 *  the only thing that has to hold is the ORDER OF THE ADDITIONS, and s takes
 *  partial n before partial n+1 exactly as it did - float addition is not
 *  associative and that is the whole of what the gate is watching.
 *
 *  The risk is registers: two chains need twice the live values and the machine
 *  has sixteen. The disassembly says whether it spilled. */
#define GB_PARTIAL(IDX, SECOND, ADD)                                    \
			for (i = 0; i + 1 < na_; i += 2) {                          \
				int pi = IDX(i), k = base + pi, idx;                    \
				int pj = IDX(i + 1), k2 = base + pj, idx2;              \
				gbreal e, fr, wm;                                       \
				gbreal e2, fr2, wm2;                                    \
				gbphase p, p2;                                          \
				e  = amp[k]  * dmul[k];                                 \
				e2 = amp[k2] * dmul[k2];                                \
				amp[k]  = e;                                            \
				amp[k2] = e2;                                           \
				p  = PH_STEP(ph[k],  inc[k]);                           \
				p2 = PH_STEP(ph[k2], inc[k2]);                          \
				ph[k]  = p;                                             \
				ph[k2] = p2;                                            \
				idx  = PH_INDEX(p);                                     \
				idx2 = PH_INDEX(p2);                                    \
				fr   = PH_FRACT(p);                                     \
				fr2  = PH_FRACT(p2);                                    \
				wm  = WREAD(GB_WA(k),  idx,  fr);                       \
				wm2 = WREAD(GB_WA(k2), idx2, fr2);                      \
				SECOND(k,  wm)                                          \
				SECOND(k2, wm2)                                         \
				ADD(pi, e,  wm)                                         \
				ADD(pj, e2, wm2)                                        \
			}                                                           \
			if (i < na_) { GB_ONE(IDX, SECOND, ADD, i) }
/*  the hat's test, hoisted - the last one left in the
    loop. noz cannot change inside a voice, and it cost five instructions a
    partial: build a mask from the slot index, load noz off the stack, and a
    branch round the whole table read. It is only ever TRUE FOR A DRUM, and a
    drum's wave is wave 0 (wv = drm ? 0 : ...), so sw is 0 and One rate is off -
    which means the skipping variant is needed in the one-table paths and
    nowhere else. Eight instantiations of the body, not twelve. */
#define GB_ADD(PI, E, WM)      s += E * WM;
#define GB_ADD_NOZ(PI, E, WM)  if (PI != 0) { s += E * WM; }
/*  which slot an iteration is on: straight while the bank is whole, through the
    retirement list once something has gone */
#define GB_IX_FLAT(n)  (n)
#define GB_IX_LIST(n)  (pl[n])
			/*  the second table: two-sine, one rate, and + centre, which is
			    the same read in a different sum - the pair plus the plain
			    sine between them, over 3 so that it peaks at 1 like the
			    other two. */
/* One rate's second table, read once a voice above - so all that is left of
   it here is the multiply. */
#define GB_SECOND_1R(K, WM)   WM = WM * mv1;
#define GB_SECOND_NONE(K, WM)
#define GB_SECOND(K, WM)                                                \
				{                                                       \
					gbreal q = ph2[K] + inc2[K], f2, mv;                \
					int i2;                                             \
					q -= GB_TRUNC(q);                                   \
					ph2[K] = q;                                         \
					f2 = q * WLEN;                                      \
					i2 = (int)f2;                                       \
					f2 -= i2;                                           \
					mv = WREAD(wavetab[0], i2, f2);                     \
					if (sw == 3) { mv = (GBK(1.0) + GBK(2.0) * mv) * ONETHIRD; } \
					WM = WM * mv;                                       \
				}
			/*  Four ways through the same body. The second table is one axis
			    (ten of the thirteen waves never read it); whether anything has
			    RETIRED yet is the other. While the whole bank is still live the
			    loop walks the slots straight, with no index to load and the
			    pointer arithmetic the compiler likes - which is the attack, where
			    the load is highest - and it only pays for the indirection once
			    there is something to skip. */
			if (na_ == nv) {
				if (onerate)      { GB_PARTIAL(GB_IX_FLAT, GB_SECOND_1R, GB_ADD) }
				else if (sw != 0) { GB_PARTIAL(GB_IX_FLAT, GB_SECOND, GB_ADD) }
				else if (noz)     { GB_PARTIAL(GB_IX_FLAT, GB_SECOND_NONE, GB_ADD_NOZ) }
				else              { GB_PARTIAL(GB_IX_FLAT, GB_SECOND_NONE, GB_ADD) }
			} else {
				if (onerate)      { GB_PARTIAL(GB_IX_LIST, GB_SECOND_1R, GB_ADD) }
				else if (sw != 0) { GB_PARTIAL(GB_IX_LIST, GB_SECOND, GB_ADD) }
				else if (noz)     { GB_PARTIAL(GB_IX_LIST, GB_SECOND_NONE, GB_ADD_NOZ) }
				else              { GB_PARTIAL(GB_IX_LIST, GB_SECOND_NONE, GB_ADD) }
			}
			/*  the sweep. Once every control window, drop
			    the slots that have fallen under this voice's own dead floor -
			    DEAD_FLOOR below the level the strike put into its fundamental,
			    which is the same number the voice's own reclaim is measured on,
			    so a partial is never dropped while it is louder than a whole
			    voice would have to be to be handed back. Slot 0 stays whatever
			    happens. Not while the growth window is open: a slot is climbing
			    then, and one that started under the floor is on its way up. */
			if (--pct_ <= 0) {
				pct_ = GBCTL;
				/*  GB_NO_RETIRE holds the retirement off, which is what proves
				    the shared shimmer phase exact: with nothing retiring, every
				    live slot advances its shimmer every sample, so the whole
				    bank stays on one phase and one cosine a voice is the same
				    number eight times over. It is also the knob for hearing
				    retirement on its own. */
#ifndef GB_NO_RETIRE
				if (vagr_ <= 0 && !KEEPDEAD) {
					int w = 0, q;
					for (q = 0; q < na_; q++) {
						int pi = pl[q];
						if (pi == 0 || amp[base + pi] > vdead_) { pl[w++] = (unsigned char)pi; }
						else { vret[base + pi] = blk_base + j; }   /* the sample it stopped on */
					}
					na_ = w;
				}
#endif
			}
			/* the growth window. One compare a voice a
			   sample; on the sample it runs out, the plain decays this
			   strike asked for are copied back over the grown ones. The
			   partial loop above has already used this sample's growth, so
			   the window is exactly agn samples long. */
			if (vagr_ > 0) {
				vagr_ -= 1;
				if (vagr_ == 0) {
					int q;
					for (q = 0; q < nv; q++) { dmul[base + q] = amul[base + q]; }
				}
			}
			/* THE HAT is a band of noise through the same gate, and the CLAP
			   goes through the same four lines at its own centre and width, so
			   the kit needs no second filter. The partial loop above has
			   already run the
			   envelope, one slot decaying at its own DECAY like any other
			   ring, and has left slot 0's table read out of the sum,
			   because neither of these two has a pitch. A state-variable
			   band-pass whose three coefficients were worked out at the
			   strike: four multiplies, four adds and no divide. */
			if (noz) {
				/* not the same noise gen~ makes - this file has its
				   own generator and gen~ has noise(), which the burst
				   pluck lives with. The hat and the clap are the same
				   INSTRUMENT in both layers and not the same samples; what
				   is held to gen~ is the band. */
				gbreal b1 = hb1[v], b2 = hb2[v], a2 = vha2[v];
				gbreal hx = noise_();
				gbreal hv3 = hx - b2;
				gbreal hv1 = vha1[v] * b1 + a2 * hv3;
				gbreal hv2 = b2 + a2 * b1 + vha3[v] * hv3;
				hb1[v] = GBK(2.0) * hv1 - b1;
				hb2[v] = GBK(2.0) * hv2 - b2;
				/* the band at unity peak gain, times the envelope - read
				   off the amplitude itself, which is what divides the
				   wavetable read back out. ADDED, not assigned: at METAL 0
				   the sum above is exactly 0 and this is the plain hat to
				   the bit, and above 0 the metal rings with it. */
				s += amp[base] * hv1 * vhk[v];
			}
			/*  the ramp lands on EXACTLY 1.0 - the clamp above
			    puts it there - and multiplying a float by exactly 1.0 returns
			    that float, every value of it, zeros and infinities included.
			    So once the attack is over the multiply is an identity and the
			    test that was already here can cover it. A strike's first few
			    milliseconds pay what they always paid; every sample after is
			    one multiply and one load lighter, which is most of the life of
			    every note.
			
			    It is bit-exact by IEEE 754, not by approximation, and both
			    38-case gates say so. */
			if (vatk_ < GBK(1.0)) {
				vatk_ += vramp[v];
				if (vatk_ > GBK(1.0)) { vatk_ = GBK(1.0); }
				s *= vatk_;
			}
			if (vbur_ > 0) {
				s += noise_() * vnoi[v];
				vbur_ -= 1;
			}
			/* ---- the pickup. Tine voices only, and
			   before the gate, because the pickup sits at the tine and the
			   gate is the instrument's own ring. A magnetic pickup in front
			   of a vibrating steel tongue is not a linear microphone: it
			   saturates, and it saturates LOPSIDEDLY, because the tine
			   swings nearer to it on one side of its travel than the other.
			   So a cubic soft clip for the saturation and a squared term for
			   the lopsidedness, both driven by how hard this strike was -
			   which is the bark. The squared term makes a DC offset and an
			   offset in a voice would only thump, so a 20 Hz one-pole takes
			   it straight off again. */
			if (istine) {
				gbreal txa = clampd(s * vpre[v], -TP_CLIP, TP_CLIP);
				gbreal txb = txa * txa;
				gbreal tsh = txa - txb * txa / TP_CUBE + vasym[v] * txb;
				gbreal tdy = tsh - vdc1[v] + TPDCR * vdc2[v];
				vdc1[v] = tsh;
				vdc2[v] = tdy;
				s = tdy * vpost[v];
			}
			if (vfon_ && SLOWGATE) {
				/*  --SLOWGATE: THE GATE WITHOUT ITS CONTROL GRID, sample by
				    sample. This is the arithmetic the frozen references were
				    taken with, copied and not re-derived - the
				    flash stepping by kopen once a sample, the droop taken once a
				    sample, the corner looked up afresh every sample, and the
				    table read as gtab[i]*(1-f) + gtab[i+1]*f, which is NOT the
				    same last bit as the gtab[i] + (gtab[i+1]-gtab[i])*f the
				    grid uses. There is no control grid here at all,
				    so ge/ga1..ga3 and vctl are left where they stand; vlg is
				    still the vactrol, which is what the reclaim rule reads.  */
				const gbreal kopen = GBK(1000.0) / (OPENMS * SR);
				gbreal e = vlg_, fg, i1, i2, q1, q2, q3, a1, a2, a3;
				gbreal gi, gfr;
				int gidx;
				/* the vactrol: a flash of PINGMS opens it in OPENMS, then it
				   closes at DAMP's rate, slowing as it goes - the droop */
				if (vping_ > 0) {
					/* driven at OTGT and clamped, so a full flash lands on
					   exactly 1.0 and the open gate is transparent */
					e = fmin(GBK(1.0), e + (OTGT_V - e) * kopen);
					vping_ -= 1;
				} else {
					/* DAMP_EPS floors what the rate is applied to, so near zero
					   the drain is constant and the gate lands on exactly 0
					   instead of approaching it for ever. DAMP 0 is still a
					   rate of zero. */
					e = e - (e + DAMP_EPS) * vclose_
					        * (DROOPFL + (1 - DROOPFL) * e);
					if (e < 0) { e = 0; }
				}
				vlg_ = e;

				gi = clampd(vfbase[v] + vfspan[v] * e, 0, NGTAB);
				gidx = (int)gi;
				if (gidx >= NGTAB) { gidx = NGTAB - 1; }
				gfr = gi - gidx;
				fg = gtab[gidx] * (1 - gfr) + gtab[gidx + 1] * gfr;
				i1 = fic1_;
				i2 = fic2_;
				q3 = s - i2;
				a1 = GBK(1.0) / (1 + fg * (fg + FK_BW));
				a2 = fg * a1;
				a3 = fg * a2;
				q1 = a1 * i1 + a2 * q3;
				q2 = i2 + a2 * i1 + a3 * q3;
				fic1_ = 2 * q1 - i1;
				fic2_ = 2 * q2 - i2;
				/* and the low-pass, which is the only
				   band the gate has: the corner is wherever the gate has
				   dragged it to, so the top of the bar dies first by the
				   fixed LPGOCT octaves. q1 is the band-pass, kept because
				   the two states are what produce q2. */
				s = q2;
				/* and the gate's own curve on the amplitude */
				s = s * e;
			} else if (vfon_) {
				gbreal i1, i2, q1, q2, q3;
				/*  THE VACTROL AND THE CORNER MOVE AT A CONTROL RATE.
				
				    Both are slow things. The vactrol's flash is OPENMS and its
				    droop is slower still, and the corner only ever follows the
				    vactrol - yet worked out per sample the corner costs a clamp,
				    a table index, a table interpolation, a DIVIDE and three
				    multiplies on every sample of every voice, which is most of
				    what a gong costs before its first partial.
				
				    So that work happens once every GBCTL samples and the four
				    numbers it produces are walked to linearly in between, which
				    is what AMB-1 does with its own coefficients (pad_coefs,
				    "every 32 samples"). A sample costs four adds.
				
				    INTERPOLATED, not held, and that is the point: a
				    held value would step eight times through a strike's own
				    attack, and a step in a gate's corner is a click. Walked to,
				    the attack is a ramp of ramps and reads as one curve.
				
				    THE GRID IS THE VOICE'S OWN, anchored at its strike (vgnew),
				    not at a block boundary - so Max and the firmware put their
				    control points on the same samples however either one happens
				    to be blocked up.
				
				    Two approximations, both named: the flash is a one-pole, so
				    its 32-sample step is exact (kopen32 = 1 - (1-kopen)^32,
				    worked out once at gb_init); the droop is not - it slows as it
				    goes - so its rate is simply taken 32 times at the control
				    point, which runs it a shade fast on the steepest part of the
				    curve and is why --slowgate exists to A/B against. */
				if (vgnew_) {           /* a strike: take the corner as it is now */
					gbreal gi = clampd(vfbase[v] + vfspan[v] * vlg_, 0, NGTAB), gfr, fg;
					int gidx = (int)gi;
					if (gidx >= NGTAB) { gidx = NGTAB - 1; }
					gfr = gi - gidx;
					fg = gtab[gidx] + (gtab[gidx + 1] - gtab[gidx]) * gfr;
					ge_ = vlg_;
					ga1_ = GBK(1.0) / (1 + fg * (fg + FK_BW));
					ga2_ = fg * ga1_;
					ga3_ = fg * ga2_;
					ged_ = gd1_ = gd2_ = gd3_ = GBK(0.0);
					vctl_ = 0;
					vgnew_ = 0;
				}
				if (vctl_ <= 0) {
					gbreal en = ge_, gi, gfr, fg, a1n, a2n, a3n;
					int gidx;
					if (vping_ > 0) {
						/* driven at OTGT and clamped, so a full flash lands on
						   exactly 1.0 and the open gate is transparent */
						en = fmin(GBK(1.0), en + (OTGT_V - en) * kopen32);
						vping_ -= GBK((gbreal)GBCTL);
						if (vping_ < 0) { vping_ = 0; }
					} else {
						/* DAMP_EPS floors what the rate is applied to, so near
						   zero the drain is constant and the gate lands on
						   exactly 0 instead of approaching it for ever.
						   DAMP 0 is still a rate of zero. */
						en = en - (en + DAMP_EPS) * vclose_ * GBK((gbreal)GBCTL)
						          * (DROOPFL + (1 - DROOPFL) * en);
						if (en < 0) { en = 0; }
					}
					gi = clampd(vfbase[v] + vfspan[v] * en, 0, NGTAB);
					gidx = (int)gi;
					if (gidx >= NGTAB) { gidx = NGTAB - 1; }
					gfr = gi - gidx;
					fg = gtab[gidx] + (gtab[gidx + 1] - gtab[gidx]) * gfr;
					a1n = GBK(1.0) / (1 + fg * (fg + FK_BW));
					a2n = fg * a1n;
					a3n = fg * a2n;
					ged_ = (en - ge_) * GBK(1.0 / (gbreal)GBCTL);
					gd1_ = (a1n - ga1_) * GBK(1.0 / (gbreal)GBCTL);
					gd2_ = (a2n - ga2_) * GBK(1.0 / (gbreal)GBCTL);
					gd3_ = (a3n - ga3_) * GBK(1.0 / (gbreal)GBCTL);
					vctl_ = GBCTL;
				}
				ge_ += ged_;
				ga1_ += gd1_;
				ga2_ += gd2_;
				ga3_ += gd3_;
				vctl_ -= 1;
				vlg_ = ge_;
				i1 = fic1_;
				i2 = fic2_;
				q3 = s - i2;
				q1 = ga1_ * i1 + ga2_ * q3;
				q2 = i2 + ga2_ * i1 + ga3_ * q3;
				fic1_ = 2 * q1 - i1;
				fic2_ = 2 * q2 - i2;
				/* the low-pass, which is the only band the gate
				   has: the corner is wherever the vactrol has dragged it to, so
				   the top of the bar dies first by the fixed LPGOCT octaves. q1
				   is the band-pass, kept because the two states are what produce
				   q2. Then the gate's own curve on the amplitude. */
				s = q2 * ge_;
			}
			/* ---- THE VOICE IS HANDED BACK. ---------------------------
			   Two conditions, and the voice has to pass both.

			   THE FUNDAMENTAL IS UNDER DEAD_DB of the level this strike
			   put into it. The fundamental and not the sum, because it is
			   the loudest partial and the last one to die (see DEAD_DB),
			   and it is one compare on a number the loop has just written
			   rather than a second pass over the bank.

			   AND THE GATE IS SHUT, which takes some saying exactly.

			   It cannot be `vlg == 0` alone: at DAMP 0, which is the
			   factory, the vactrol's rate is exactly zero and the gate
			   NEVER reaches 0, so a rule written that way would reclaim
			   nothing at all on a factory patch.

			   It cannot be the flash being over alone either, and a NULL
			   TEST is what shows it - the same key struck on each half,
			   subtracted, which stops reaching zero and leaves -15.4 dB.
			   A strike does not reset the vactrol, so that a retriggered
			   key opens the gate from where it had got to instead of
			   clicking - and handing a voice back STOPS the vactrol where
			   it stands. Two voices whose gates were part way down from
			   different earlier notes then open from different places, and
			   the first two milliseconds of the next note differ.
			   Inaudible on its own; not nothing, and not nulls.

			   So: the gate must have nowhere left to go. Either it has
			   ARRIVED at 0, or its rate is exactly zero - DAMP 0, where
			   it is pinned at 1 and freezing it changes nothing at all -
			   or it is out of circuit, where there is no vactrol to
			   freeze. The flash is in the test as well, because while it
			   is on `e` is still rising towards 1 and amp * e can rise
			   with it, which is what makes the amplitude test an upper
			   bound on everything still to come. And vping is only
			   counted down inside the gate's own block, so asking for
			   `vping <= 0` with the gate off would reclaim nothing -
			   which is exactly how the frozen regressions render.

			   What this costs is the reclaim between -96 dB and the
			   moment the gate finally lands, on a patch with DAMP up: at
			   DAMP 0.4 a half-second note is inaudible after 0.8 s and
			   handed back after 2.4. The factory patch loses nothing.

			   The noise burst is in the test for the same reason: it is
			   added after the partial sum, so a voice whose bank is silent
			   - every partial over the fold - still owes two milliseconds
			   of noise.

			   WHAT THIS DELIBERATELY DOES NOT RECLAIM, and it was tried.
			   A voice whose gate has shut hard - DAMP high - is multiplied
			   by exactly 0 and stays that way, so handing it back is
			   bit-exact for everything it mixes from then on, and it is
			   the biggest saving on the table: a phrase at DAMP 1 falls
			   from 15.5 % of the ceiling to 0.2 %. It is still wrong. The
			   bank behind the shut gate is often still ringing LOUDLY, and
			   it is what drives the gate's own filter and the pickup's DC
			   blocker; those two states are the voice's memory, and a
			   retriggered key opens the gate onto them. Reclaiming freezes
			   them, and the retriggered note then differs by as much as
			   -13.6 dB of the peak - measured, not guessed. So the work
			   stays. It is the one case left where a silent voice costs
			   anything, and the FM-1 is where it is worth revisiting: the
			   filter could be settled to zero when the gate shuts, which
			   is what a shut gate physically does, and that is a change to
			   the instrument rather than an optimisation of it. */
			/*  a stolen gong on its way out. Not reached
			    at all while nothing has been stolen - vfade is exactly 1 -
			    so the samples below the cap are unchanged. */
			if (vfade_ < GBK(1.0)) {
				s *= vfade_;
				vfade_ -= vfadek[v];
				if (vfade_ <= GBK(0.0)) { vfade_ = GBK(1.0); vnp_ = 0; }
			}
			if (RECLAIM && amp[base] <= vdead_ && vbur_ <= 0
			    && (!vfon_ || (vping_ <= 0
			                     && (vclose_ <= 0 || vlg_ <= 0)))) {
				vnp_ = 0;
			}
		}
		vsl = s * vpl_;
		vsr = s * vpr_;
		mixL[j] += vsl;
		mixR[j] += vsr;
		/* 16 to 23 are the accompaniment, and what it
		   puts into the mix is kept apart so a send can be asked for the
		   mix WITHOUT it. Nothing is taken out of L and R. */
		/* THE KIT HAS A SHARE OF ITS OWN and two send switches of its
		   own, rather than riding the accompaniment's, because a kit dry over
		   a wet band is a thing a player wants and one pair of switches cannot
		   ask for it. Both open on, so the factory room is the same either
		   way. The LAYER is a CYCLE voice - it is cast and pitched like one -
		   so it goes into the accompaniment's share and not the kit's. */
		if (v >= DRONE0 && v < HOCK0) { mixC[j] += (vsl + vsr) * GBK(0.5); }
		if (ISDRUM(v)) { mixD[j] += (vsl + vsr) * GBK(0.5); }
		if (v >= LAYER0) { mixC[j] += (vsl + vsr) * GBK(0.5); }
		if (vnp_ <= 0) { break; }   /* reclaimed or faded out: nothing more from it */
	}
	/*  the kick's, the band's, the pickup's and One rate's state is
	    written where it is computed now, inside the branch that owns it, so it
	    is not written back here and not carried in between. */
	vnp[v] = vnp_; vagr[v] = vagr_;
	vatk[v] = vatk_; vbur[v] = vbur_;
	vlg[v] = vlg_; vping[v] = vping_;
	fic1[v] = fic1_; fic2[v] = fic2_;
	vge[v] = ge_; vged[v] = ged_;
	vga1[v] = ga1_; vga2[v] = ga2_; vga3[v] = ga3_;
	vgd1[v] = gd1_; vgd2[v] = gd2_; vgd3[v] = gd3_;
	vctl[v] = vctl_; vgnew[v] = vgnew_;
	vna[v] = na_; vpct[v] = pct_;
	vfade[v] = vfade_;
}

/*  One sub-block: every sounding voice for n samples, then SPACE and the master once
 *  a sample. n is GBLK or less and never spans a strike. */
static void run_block(int n)
{
	int ai, aj, j, ndraw = 0, ngrp = 0;
	/*  the absolute sample this block starts on, so a slot that retires inside
	    it can be stamped with the sample it stopped on and woken against it */
	blk_base = samp_now;
	samp_now += n;
#ifdef GB_NO_SPACE
	/*  Nothing is sounding and there is no tail to run out: the block is silence,
	    and without this the floor is four buffers zeroed and 256 tanh(0)s. With
	    SPACE in, the plate and the tape can still be ringing with no voice live, so
	    this shortcut is the firmware's only - which is where the floor matters. */
	if (nlive == 0) {
		for (j = 0; j < n; j++) { obL[j] = obR[j] = GBK(0.0); }
		cost_samp += n;
		return;
	}
#endif
	for (ai = 0; ai < nlive; ai++) {
		int v = live[ai];
		/* whose noise order would be audible */
		if (vdrm[v] == GBK(2.0) || vdrm[v] == GBK(3.0) || vbur[v] > GBK(0.0)) { ndraw++; }
	}
	(void)ngrp;
	for (j = 0; j < n; j++) { mixL[j] = mixR[j] = mixC[j] = mixD[j] = GBK(0.0); }
	if (ndraw > 1) {
		for (j = 0; j < n; j++) {
			for (ai = 0; ai < nlive; ai++) { voice_block(live[ai], j, 1); }
		}
	} else {
		for (ai = 0; ai < nlive; ai++) { voice_block(live[ai], 0, n); }
	}
	for (ai = 0, aj = 0; ai < nlive; ai++) {
		if (vnp[live[ai]] > 0) { live[aj++] = live[ai]; }
	}
	nlive = aj;
	cost_samp += n;
	for (j = 0; j < n; j++) {
		gbreal ecwet = 0, rvwl = 0, rvwr = 0, smon;
		gbreal L = mixL[j], R = mixR[j];
		/* SPACE, outside the voices: the two sends, added. At amount 0 both terms
		   are exactly zero, so the dry path is untouched to the bit. A mono send,
		   so the AVERAGE and not the sum; the accompaniment's and the kit's own
		   shares are subtracted back out of a send whose switch is off, and with
		   all four on nothing is subtracted. */
		smon = (L + R) * GBK(0.5);
		space_run(smon - mixC[j] * (1 - ACC_ECHO) - mixD[j] * (1 - DRM_ECHO),
		          smon - mixC[j] * (1 - ACC_REV) - mixD[j] * (1 - DRM_REV),
		          &ecwet, &rvwl, &rvwr);
		L += ecwet * ECHO_AMT + rvwl * REV_AMT;
		R += ecwet * ECHO_AMT + rvwr * REV_AMT;
		obL[j] = tanh(L * MASTER);
		obR[j] = tanh(R * MASTER);
	}
}

/* one sample: the block machinery, asked for one. The CLI renders this way. */
static void run_sample(gbreal *outL, gbreal *outR)
{
	run_block(1);
	*outL = obL[0];
	*outR = obR[0];
}

/* ---- the schedule: transcription of gb_roll.js's clock ----------------- */

/* Every decision the instrument makes leaves by one of two doors, as
   gb_roll.js's two strike outlets do, and is logged on the way so that
   --dumpsched can be diffed against the js and against tools/parity.py's own
   copy. An immediate strike carries ms = 0; a hocket strike is logged where
   it is scheduled, with the delay it was given, because that is the decision
   - the sample it lands on follows from it. */
typedef struct { int tick; int voice; gbreal gain; gbreal ms; } Sev;
static GB_POOL Sev slog[MAXEV];
static int nslog = 0;

typedef struct { long smp; int voice; gbreal gain; } Pend;

static int    clk = 0;          /* the index of the next tick to process */
/* THERE IS NO RUN AND NO RESET. The clock always runs, and a section starts
   on its own first step when its MODE knob leaves Off - so each keeps the tick
   it counts from, which is what a RESET would do by putting the shared clock
   back to zero.

   AND THE ORIGIN IS THE NEXT BEAT, not the raw tick the knob was turned on. A
   tick is a SIXTEENTH, so two parts switched on at two moments would sit a
   sixteenth or two apart for ever after; rounded the same way, every part is
   on one grid. See the comment on nextBeat() in gb_roll.js. */
static int    cycle_origin = 0;
static int    arp_origin = 0;
static int    astep = 0;        /* where the arpeggiator has got to      */
static int    hkcount = 0;      /* how many hocket strikes scheduled     */
static GB_POOL Pend   pend[MAXPEND];
static int    npend = 0;
static GB_POOL int    held[NK];
static int    nheld = 0;
static GB_POOL gbreal heldVel[NK];

static void logev(int v, gbreal g, gbreal ms)
{
	if (nslog < MAXEV) {
		slog[nslog].tick = clk;
		slog[nslog].voice = v;
		slog[nslog].gain = g;
		slog[nslog].ms = ms;
		nslog++;
	}
}

/* this strike's nineteen draws, rolled where
   gb_roll.js's schedOf() rolls them - which is at the moment the strike is
   ISSUED, not the moment it fires. */
static void issue_draws(int v)
{
	int i;
	jcount += 1;
	tvhum[v][0] = uni_strike(HUMANSEED, jcount, 0);
	tvhum[v][1] = uni_strike(HUMANSEED, jcount, 1);
	tvhum[v][2] = uni_strike(HUMANSEED, jcount, 2);
	for (i = 0; i < NPMAX; i++) {
		tvhum[v][3 + i] = uni_strike(HUMANSEED, jcount, 16 + i);
	}
}

static void strike_voice(int v, gbreal g)
{
	logev(v, g, GBK(0.0));
	issue_draws(v);
	strike(v, g);
}

/* the hocket strikes that have come due, drained per sample: not logged
   again, because the schedule above already holds the decision */
static void drain_pending(void)
{
	int i, j = 0;
	for (i = 0; i < npend; i++) {
		if (pend[i].smp <= NOW) {
			strike(pend[i].voice, pend[i].gain);
		} else {
			pend[j++] = pend[i];
		}
	}
	npend = j;
}

/*  Samples until the next scheduled strike, or -1 if nothing is waiting. A block
 *  stops there, so a hocket answer still lands on the sample it was given. */
static long pend_next(void)
{
	long best = -1;
	int i;
	for (i = 0; i < npend; i++) {
		long d = pend[i].smp - NOW;
		if (d < 0) { d = 0; }
		if (best < 0 || d < best) { best = d; }
	}
	return best;
}

/*  the CLI renders in blocks too, so that the bit-identical
 *  gate exercises the shape the firmware actually runs rather than a one-sample
 *  special case of it. These two answer "the first sample at which this is due",
 *  exactly, without trusting ceil() on a value that may be a ULP either side.
 *  The CLI's half of the file only: the firmware links no libm and has no ceil. */
#ifndef GB_EMBED
static long first_at_secs(double secs, double sr)
{
	long g = (long)ceil(secs * sr);
	if (g < 0) { g = 0; }
	while (g > 0 && (double)(g - 1) / sr >= secs) { g--; }
	while ((double)g / sr < secs) { g++; }
	return g;
}

static long first_at_frame(double want)
{
	long g = (long)ceil(want);
	if (g < 0) { g = 0; }
	while (g > 0 && (double)(g - 1) >= want) { g--; }
	while ((double)g < want) { g++; }
	return g;
}
#endif  /* GB_EMBED */

static gbreal db_gain(gbreal db) { return pow(GBK(10.0), db / GBK(20.0)); }

static void add_held(int p, gbreal vel)
{
	int i;
	for (i = 0; i < nheld; i++) {
		if (held[i] == p) { heldVel[p] = vel; return; }
	}
	if (nheld < NK) { held[nheld++] = p; }
	heldVel[p] = vel;
}

static void drop_held(int p)
{
	int i, j = 0;
	for (i = 0; i < nheld; i++) { if (held[i] != p) { held[j++] = held[i]; } }
	nheld = j;
}

/* the second player answers a fixed time after the strike it is answering,
   following the melody and never the clock. HOCKET DELAY is milliseconds -
   50 to 500, 150 at the factory - so a fast arpeggiator does not drag the
   answer along with it, and the answer is still slightly wrong each time,
   like a person: HOCK_JIT of the delay either way, off a deterministic
   stream. */
static void sched_hock(int voice, gbreal g)
{
	int i = hkcount;
	gbreal u, ms;
	hkcount++;
	/* HOCKET PROBABILITY: the chance it answers this note at
	   all. Indexed by how many notes it has been OFFERED rather than by how
	   many it took, so thinning the answers does not move the wobble on the
	   ones it does take - the rule ARP PROBABILITY follows - and off its own
	   stream from the same counter, so the dial does not re-roll the
	   timing. */
	if (HOCK_PROB < GBK(1.0) &&
	    (gbreal)hash32(HOCK_RSEED, (uint32_t)i, 1u) / GBK(4294967296.0)
	        >= HOCK_PROB) { return; }
	u = (gbreal)hash32(HOCK_RSEED, (uint32_t)i, 0u) / GBK(4294967296.0);
	ms = hock_ms_now() * (GBK(1.0) + (u * 2 - 1) * HOCK_JIT);
	if (ms < GBK(1.0)) { ms = GBK(1.0); }
	logev(voice, g, ms);
	/* THE ANSWER IS SAMPLE-ACCURATE, and Max's own per-voice ring is
	   the same arithmetic: it lands on NOW + round(ms*SR/1000), the sample it
	   is due on, counted from the sample the note it answers actually fired
	   on. A `pipe` in the patch instead can only reach the start of a signal
	   block, which puts this renderer and the instrument up to 64 samples
	   apart on every answer. */
	/* the draws are rolled HERE, when the answer is
	   issued, exactly where gb_roll.js's strikeVoiceLater() rolls them -
	   and read again when it fires, which is what makes the two layers the
	   same instrument. */
	issue_draws(voice);
	if (npend < MAXPEND) {
		pend[npend].smp = NOW + (long)(ms * SR / GBK(1000.0) + GBK(0.5));
		pend[npend].voice = voice;
		pend[npend].gain = g;
		npend++;
	}
}

/* strike a voice a fixed number of milliseconds
   from now, with no jitter and no probability of its own - which is what the
   clap's second hit and the LAYER's second note at x2 both want. The hocket
   above goes the same way; it has its own wobble and its own dice, so it
   keeps its own door. Logged with its delay, exactly as an answer is, so
   tools/parity.py sees the same decision in both layers. */
static void strike_later(int v, gbreal g, gbreal ms)
{
	if (ms < GBK(0.0)) { ms = GBK(0.0); }
	logev(v, g, ms);
	issue_draws(v);
	if (npend < MAXPEND) {
		pend[npend].smp = NOW + (long)(ms * SR / GBK(1000.0) + GBK(0.5));
		pend[npend].voice = v;
		pend[npend].gain = g;
		npend++;
	}
}

/* A played note: the panel buttons, MIDI, the score and the arpeggiator all
   arrive here. pos is 1-16. */
static void play_key(int pos, gbreal vel, int from_arp)
{
	int p = pos - 1, q;
	gbreal hg;
	if (p < 0 || p >= NK) { return; }
	if (!from_arp) {
		add_held(p, vel);
		/* with ARP on, a key feeds the arpeggiator and
		   NOTHING else - it does not sound as you press it and it gets no
		   hocket answer of its own, because the arpeggiator's notes are the
		   notes being played. Four keys held down are an arpeggio of four. */
		if (ARP >= 1) { return; }
	}

	/* AMOUNT is the second player's level. Every mode ANSWERS what is
	   played rather than playing it, so one level serves all of them - a mode
	   that played the line instead would have to take STRIKE's own level.

	   AND IT IS UNDER STRIKE LEVEL, dB below the gongs and not dB absolute,
	   so turning STRIKE LEVEL down brings the answer down with it instead of
	   leaving the second player ringing over a quiet keyboard. At the factory
	   STRIKE LEVEL is 0 dB, so the two readings agree there. */
	hg = vel * db_gain(STRIKE_DB + HOCK_DB);

	strike_voice(KEY0 + p, vel * db_gain(STRIKE_DB));

	if (HOCKET == HOCK_ECHO) {
		sched_hock(HOCK0 + p, hg);
	} else if (HOCKET == HOCK_INTERLOCK || HOCKET == HOCK_SHADOW ||
	           HOCKET == HOCK_PAIR) {
		/* The three that answer somewhere else on the board - all by KEY and
		   not by pitch, so the layout decides what answers.
		     Interlock  the next bar UP by position, wrapping 16 to 1
		     Shadow     the next bar DOWN, wrapping 1 to 16
		     Pair       the bar in the same place on the other hand, which is
		                position 17 - n: 1 answers 16, 8 answers 9
		   All three wrap, so every bar has an answer. */
		q = (HOCKET == HOCK_INTERLOCK) ? ((p + 1) % NK)
		  : (HOCKET == HOCK_SHADOW) ? ((p + NK - 1) % NK)
		  : (NK - 1 - p);
		sched_hock(HOCK0 + q, hg);
	}
}

/* one step of the mode in, in ticks - never less than a tick, which is the
   finest the shared clock has */
static int cycle_step_ticks(void)
{
	int d = DIVTICKS[CYCLE_DIV], st;
	st = CYCLE ? d / CYCLE_MODES[CYCLE].sub : d;
	return st > 0 ? st : 1;
}

/* one whole cycle of whatever mode is in, in ticks */
static int cycle_ticks(void)
{
	return CYCLE ? CYCLE_MODES[CYCLE].len * cycle_step_ticks()
	             : DIVTICKS[CYCLE_DIV];
}

/* A scale degree, in semitones above the root. 1, 5 and 8 are anchored - the
   root, the degree nearest a fifth, and the octave - because every tuning has
   those three whatever its size; every other degree is the scale's own nth
   note, wrapping into the next octave when the scale runs out. */
static gbreal degree_semis(int d)
{
	int n = TUNINGS[TUNING].n, i, oc;
	if (d == 1) { return degree1_semis(); }
	if (d == 5) { return degree5_semis(); }
	if (d == 8) { return degree1_semis() + GBK(12.0); }
	i = d - 1;
	oc = i / n;
	return TUNINGS[TUNING].c[i % n] / GBK(100.0) + GBK(12.0) * oc;
}

/* the MIDI note a row asks for, read off the tuning in force NOW */
static gbreal cycle_row_note(int degree, int octv)
{
	/* a row's own octave offset is relative to
	   CYCLE's octave, so Ground stays two octaves under it. */
	return ROOT + GBK(12.0) * (COCT + octv) + degree_semis(degree);
}

/* the next beat of the shared clock at or after now */
static int next_beat(void)
{
	int r = clk % STEP_TICKS;
	return r ? clk + (STEP_TICKS - r) : clk;
}

static void cycle_origin_now(void) { cycle_origin = next_beat(); }
static void arp_origin_now(void)   { arp_origin = next_beat(); }
/* and the drums', which the first HITS to leave 0 sets
   - the one part of the instrument with no MODE knob to hang it off. */
static void drum_origin_now(void)  { drum_origin = next_beat(); }

/* CYCLE: one tick of whichever pattern is in. */
static void cycle_tick(void)
{
	const CMode *m;
	int st, step, i, v, t;
	gbreal g;
	if (CYCLE < 1) { return; }
	m = &CYCLE_MODES[CYCLE];
	st = cycle_step_ticks();
	/* counted from the tick CYCLE's own MODE knob started it on */
	t = clk - cycle_origin;
	if (t < 0 || t % st != 0) { return; }
	step = (t / st) % m->len;
	g = db_gain(CYCLE_DB);
	for (i = 0; i < m->n; i++) {
		const CRow *row = &m->rows[i];
		if (row->step != step) { continue; }
		/* CYCLE PROBABILITY: the chance this stroke fires. Indexed by the
		   tick and the row rather than counted, so it is a function of the
		   clock alone - thinning does not shift what is left, and two takes
		   of the same bar thin identically. */
		if (CYCLE_PROB < 1) {
			gbreal u = (gbreal)hash32(CYCLE_RSEED, (uint32_t)clk,
			                          (uint32_t)i) / GBK(4294967296.0);
			if (u >= CYCLE_PROB) { continue; }
		}
		v = (row->voice < ND) ? (DRONE0 + row->voice)
		                      : (CYCLE0 + row->voice - ND);
		/* the pitch is looked up HERE, as the note
		   fires, from the tuning in force now. Nothing is cached at mode
		   select, so a running cycle shows a tuning change on its next
		   stroke - and the notes already ringing keep the pitch they were
		   struck with, which is the latch rule. */
		tvfreq[v] = freq_of(cycle_row_note(row->degree, row->octave));
		strike_voice(v, g * db_gain(row->db));
	}
}

/* The arpeggiator's sequence, as key positions: it cycles positions, not
   pitches, so TUNING, ROOT, ALLOY and LAYOUT all apply the moment they move.
   OCTAVES asks for the key that holds the same note an octave up, and where
   the board does not reach that high the octave is dropped. */
typedef struct { int pos; int pitch; gbreal vel; } Anote;

static int arp_sequence(Anote *out, int max)
{
	int map[NK], n = TUNINGS[TUNING].n;
	Anote base[NK * 3];
	int nb = 0, i, o, q, pi, j, seen, k, nout;

	layout_table(map);
	for (i = 0; i < nheld; i++) {
		pi = map[held[i]];
		for (o = 0; o < ARP_OCT; o++) {
			/* A HELD KEY IS TAKEN STRAIGHT at the unison, rather than having
			   its pitch looked back up, because on Twins a pitch is on two
			   keys and pos_of_pitch answers with the lower. On the eight
			   layouts that are permutations the two readings are the same
			   key. */
			q = (o == 0) ? held[i] : pos_of_pitch(map, pi + o * n);
			if (q < 0) { continue; }
			seen = 0;
			for (j = 0; j < nb; j++) { if (base[j].pos == q) { seen = 1; } }
			if (!seen && nb < NK * 3) {
				base[nb].pos = q;
				base[nb].pitch = pi + o * n;
				base[nb].vel = heldVel[held[i]];
				nb++;
			}
		}
	}
	if (nb == 0) { return 0; }
	if (ARP == 5) {
		for (i = 0; i < nb && i < max; i++) { out[i] = base[i]; }
		return nb < max ? nb : max;
	}
	/* Sort ascending by POSITION, not by pitch: the arpeggiator walks the
	   keyboard, so each layout makes a different shape out of the same held
	   bars. The positions are distinct, so there is exactly one order and the
	   js's sort agrees with this one. */
	for (i = 1; i < nb; i++) {
		Anote t = base[i];
		for (j = i - 1; j >= 0 && base[j].pos > t.pos; j--) {
			base[j + 1] = base[j];
		}
		base[j + 1] = t;
	}
	if (ARP == 1 || ARP == 4) {
		for (i = 0; i < nb && i < max; i++) { out[i] = base[i]; }
		return nb < max ? nb : max;
	}
	if (ARP == 2) {
		for (i = 0; i < nb && i < max; i++) { out[i] = base[nb - 1 - i]; }
		return nb < max ? nb : max;
	}
	/* up-down, without striking either end twice */
	nout = 0;
	for (i = 0; i < nb && nout < max; i++) { out[nout++] = base[i]; }
	for (k = nb - 2; k >= 1 && nout < max; k--) { out[nout++] = base[k]; }
	return nout;
}

/* the body of one layer note. The two voices are taken
   in turn, so two notes issued in one control pass never share a table -
   see NLY. */
static void layer_strike(int pos, int pitch, gbreal g, int octs, gbreal ms)
{
	int v;
	if (pos < 0 || pos >= NK) { return; }
	v = LAYER0 + layer_turn;
	layer_turn = (layer_turn + 1) % NLY;
	roll_key(CYCLE_ALLOY, (int)CYCLE_CAST + pitch, CDECAY1,
	         cycle_strange_eff(), BRIGHT2, tratio, tlevel, tdecay,
	         v * NPMAX, VOICE2, NP2);
	tvfreq[v] = freq_of(note_of(pitch) + GBK(12.0) * octs);
	tkpos[v] = (gbreal)pos / (NK - 1);
	if (ms > GBK(0.0)) { strike_later(v, g, ms); } else { strike_voice(v, g); }
}

/* and which note of the walk it plays, at this speed. The slow layers thin
   the walk on its strong steps; the fast one plays this note and the next
   position along, half a division behind it. */
static void layer_play(const Anote *seq, int n, int idx, long st)
{
	gbreal g = db_gain(STRIKE_DB + LAYER_DB);
	if (LAYER == 1) {
		if (st % 2 != 0) { return; }
		layer_strike(seq[idx].pos, seq[idx].pitch, seq[idx].vel * g, -1, GBK(0.0));
	} else if (LAYER == 2) {
		if (st % 4 != 0) { return; }
		layer_strike(seq[idx].pos, seq[idx].pitch, seq[idx].vel * g, -2, GBK(0.0));
	} else {
		int j = (idx + 1) % n;
		layer_strike(seq[idx].pos, seq[idx].pitch, seq[idx].vel * g, 1, GBK(0.0));
		layer_strike(seq[j].pos, seq[j].pitch, seq[j].vel * g, 1,
		             DIVTICKS[ARP_DIV] * tick_ms() * GBK(0.5));
	}
}

static void arp_tick(void)
{
	Anote seq[NK * 6];
	int n = arp_sequence(seq, NK * 6), idx;
	long st;
	gbreal u, pu;
	if (n == 0) { return; }
	if (ARP == 4) {
		u = (gbreal)hash32(ARP_RSEED, (uint32_t)astep, 0u) / GBK(4294967296.0);
		idx = (int)(u * n);
		if (idx >= n) { idx = n - 1; }
	} else {
		idx = astep % n;
	}
	/* ARP PROBABILITY: the chance this step fires. The step is skipped, not
	   dropped - the sequence keeps its place, so a half-full arpeggio is the
	   same line with holes in it rather than a different one. Its own stream,
	   so turning the dial does not re-roll which note Random picks. */
	pu = (gbreal)hash32(ARP_RSEED, (uint32_t)astep, 1u) / GBK(4294967296.0);
	st = astep;
	astep++;
	if (pu >= ARP_PROB) { return; }
	play_key(seq[idx].pos + 1, seq[idx].vel, 1);
	/* and the LAYER, after the note it layers and off
	   the same step number - so it follows the arpeggiator's PROBABILITY, and
	   a note that is dropped takes the layer's with it. */
	if (LAYER >= 1) { layer_play(seq, n, idx, st); }
}

/* One tick of the shared clock: a quarter of a beat. The order is the order
   gb_roll.js uses, so a render here and a take played in Max put the same
   things on the same tick. */
/* RAMP, as dB for a hit at this place in its own
   voice's cycle. POSITIONAL, which is the whole point of it: the level comes
   off the step's place in the cycle and not off which hit of the figure this
   is, so a hit PROBABILITY drops never shifts the shape, and the same figure
   over twice the steps is the same figure with a swell twice as long. Zero
   at the near end whichever way the dial is turned, so RAMP never changes
   how loud the kit is, only where in the cycle it is loudest. */
static gbreal drum_ramp_db(int vd, int step)
{
	int n = DRUM_STEPS[vd];
	int j = step % n;
	if (DRUM_RAMP == GBK(0.0) || n <= 1) { return GBK(0.0); }
	if (j < 0) { j += n; }
	return DRUM_RAMP * RAMP_DB * (gbreal)j / (gbreal)(n - 1);
}

/* DRUMS: one tick of the kit's four figures. The step is counted from the
   tick the section came on, so a figure begins on its own first step however
   long the clock has been running - the same rule the other parts follow,
   which the drums have no MODE knob to hang off. */
static void drum_tick(void)
{
	int d = DIVTICKS[DRUM_DIV], step, vd, any = 0;
	long t;
	gbreal g, u, gv;
	for (vd = 0; vd < NDR; vd++) {
		if (DRUM_HITS[vd] > 0) { any = 1; }
	}
	if (!any) { return; }
	t = clk - drum_origin;
	if (t < 0 || t % d != 0) { return; }
	step = (int)(t / d);
	g = db_gain(DRUM_DB);
	/* Each voice in turn, each with its own figure, its own level and its
	   own probability draw. Indexed by the tick and the voice rather than
	   counted, like CYCLE's: thinning the kit does not shift what is left,
	   and two takes of the same bar thin identically. */
	for (vd = 0; vd < NDR; vd++) {
		if (DRUM_HITS[vd] <= 0) { continue; }
		if (!euclid(step, DRUM_HITS[vd], DRUM_STEPS[vd], DRUM_ROT[vd])) {
			continue;
		}
		u = (DRUM_PROB < GBK(1.0))
		    ? (gbreal)hash32(DRUM_RSEED, (uint32_t)clk, (uint32_t)vd)
		      / GBK(4294967296.0)
		    : GBK(0.0);
		if (u >= DRUM_PROB) { continue; }
		gv = g * db_gain(DRUM_LEV[vd] + drum_ramp_db(vd, step));
		strike_voice(DRUM0 + vd, gv);
		/* THE CLAP'S SECOND HIT. A clap is two hands arriving not quite
		   together, so the clap is one voice struck twice - the same voice,
		   a few milliseconds later and a little softer. It is a RE-STRIKE,
		   and it is only clean because a strike does not restart a ringing
		   bar: restarting one clicks on every clap. */
		if (vd == 2) { strike_later(CLAPV, gv * CLAP2, DR_CGAP); }
	}
}

static void clock_tick(void)
{
	if (CYCLE >= 1) { cycle_tick(); }
	/* the drums, after the accompaniment and before
	   the arpeggiator, which is the order gb_roll.js uses. */
	drum_tick();
	if (ARP >= 1 && clk >= arp_origin &&
	        (clk - arp_origin) % DIVTICKS[ARP_DIV] == 0) { arp_tick(); }
	/* the hocket is not on the clock at all: it answers the strike it is
	   answering a fixed number of milliseconds later */
	clk++;
}

static gbreal tick_ms(void) { return GBK(60000.0) / (TEMPO * STEP_TICKS); }

#ifdef GB_EMBED
/* ---- the handles the firmware drives this engine by --------------------

   There is no second copy of the voice: this is the same file the reference
   renderer is, with its scores, its WAV writer and its main() left out, and
   these few functions added in their place.

   Two rules, and where they are kept:

   * EVERY CHANGE LANDS ON THE NEXT STRIKE, never on a gong that is already
     ringing. Every setter below writes a parameter and nothing else. The
     rolling happens inside the strike, in roll_key(), exactly as it does in
     Max - so a knob turned while sixteen gongs ring changes none of them.

   * NO CHANGE TOUCHES THE AUDIO PATH. The parameters that need the tables
     rebuilt - the tuning, the layout, the root, the octave, the pitch
     reference, the voice, the wave, the partial count and BRIGHT - only set
     a flag here. gb_settle() does the work, and the firmware calls it from
     its UI frame, never from the render.  */

static long gb_frame;            /* the sample clock: an integer, as on the device */
static int  gb_dirty;            /* a table rebuild is owed */

void gb_init(void)
{
	build_modes();
	build_tables();
	engine_init();                /* main()'s own order */
	gb_frame = 0;
	gb_dirty = 0;
}

/*  Called from the UI frame, off the audio path. Returns 1 if it did work,
    so the firmware can see what a rebuild costs.  */
int gb_settle(void)
{
	if (!gb_dirty) { return 0; }
	gb_dirty = 0;
	build_tables();
	return 1;
}

void gb_render(int32_t *lr, unsigned n, unsigned master_q12)
{
	/*  run_sample returns tanh(...), so |l| < 1. Full scale on this platform is
	    2^23 (host/plat_host.c divides by 8388608 to make a sample), and MASTER
	    arrives as 0..4096, so the one multiply is master_q12 * 2048.  */
	const gbreal g = (gbreal)master_q12 * GBK(2048.0);
	unsigned i = 0;
	/*  a block at a time, stopping at the sample a scheduled
	    strike lands on, exactly as the CLI does above. The firmware schedules none
	    - it has no hocket and no arpeggiator - so on the FM-1 this is one run of
	    256 and pend_next() returns -1 every time. */
	while (i < n) {
		unsigned k = n - i, j;
		long d;
		NOW = (long)gb_frame;
		drain_pending();
		if (k > (unsigned)GBLK) { k = GBLK; }
		d = pend_next();
		if (d >= 0 && (unsigned)d < k) { k = (unsigned)d; }
		if (k == 0) { k = 1; }
		run_block((int)k);
		for (j = 0; j < k; j++) {
			lr[2u * (i + j)]      = (int32_t)(obL[j] * g);
			lr[2u * (i + j) + 1u] = (int32_t)(obR[j] * g);
		}
		gb_frame += k;
		i += k;
	}
}

void gb_strike(int key, float vel)       /* key 0..15, left to right */
{
	if (key < 0 || key >= NK) { return; }
	play_key(key + 1, (gbreal)vel, 0);   /* play_key counts from one */
}

void gb_release(int key)
{
	if (key < 0 || key >= NK) { return; }
	drop_held(key);
}

/*  The alloy - the seed every gong's overtones are rolled from. The firmware
    rolls it (RECAST, on EDIT) and keeps it, so that the screen and the engine
    cannot drift apart; this only takes the number. It owes a rebuild, because
    build_tables() rolls each key's ratios from it.  */
void gb_set_alloy(unsigned a) { ALLOY = (uint32_t)a; gb_dirty = 1; }

/*  How many gongs are ringing, for the measuring build. A voice is ringing
    when its slot count is above zero and its first partial is still louder
    than the level the voice lifecycle calls dead.  */
int gb_ringing(void)
{
	int v, n = 0;
	for (v = 0; v < NK; v++) {
		if (vnp[v] > 0 && amp[v * NPMAX] > vdead[v]) { n++; }
	}
	return n;
}

/*  How many partials those gongs are made of, which is the number the work
    actually scales with: the readiness report's estimate was about 128
    sounding together. Liveness is judged exactly as above and as the engine
    itself judges it in run_sample - on the first partial - so a live voice
    counts all vnp of its partials.  */
void gb_set_maxring(int n)      /* 0 is no cap; the firmware asks for 8 */
{
	vring_max = n < 0 ? 0 : n;
}

/*  the interpolation switch, so the GLOBAL page can A/B it on the unit.
    With -DGB_NOINTERP the engine has no interpolating path to go back to, so the
    setter is a no-op there and the reader always says off. */
void gb_set_interp(int on)
{
#ifdef GB_NOINTERP
	(void)on;
#else
	wlerp = on ? 1 : 0;
#endif
}

int gb_interp(void)
{
#ifdef GB_NOINTERP
	return 0;
#else
	return wlerp;
#endif
}

int gb_partials(void)
{
	int v, n = 0;
	for (v = 0; v < NK; v++) {
		if (vnp[v] > 0 && amp[v * NPMAX] > vdead[v]) { n += vnp[v]; }
	}
	return n;
}

/* ---- the knobs: a parameter, and nothing else ---- */
void gb_set_level_db(float db)   { STRIKE_DB = (gbreal)db; }
void gb_set_decay(float sec)     { DECAY1 = (gbreal)sec; }
void gb_set_strange(float dial)  { SDIAL = (gbreal)dial; }
void gb_set_cutoff(float hz)     { CUTOFF = (gbreal)hz; }
void gb_set_damp(float x)        { DAMP = (gbreal)x; }
void gb_set_keytrack(float x)    { KEYTRACK = (gbreal)x; }
void gb_set_human(float dial)    { HDIAL = (gbreal)dial; }

/* ---- the ones that owe a rebuild ---- */
void gb_set_bright(float x)   { BRIGHT = (gbreal)x; gb_dirty = 1; }
void gb_set_voice(int v)      { VOICE = v;   gb_dirty = 1; }
void gb_set_wave(int w)       { WAVE = w;    gb_dirty = 1; }
void gb_set_tuning(int t)     { TUNING = t;  gb_dirty = 1; }
void gb_set_layout(int l)     { LAYOUT = l;  gb_dirty = 1; }
void gb_set_root(int midi)    { ROOT = midi; gb_dirty = 1; }
void gb_set_octave(int o)     { OCT = o;     gb_dirty = 1; }
void gb_set_a432(int on)      { A432 = on ? 1 : 0; gb_dirty = 1; }
void gb_set_partials(int n)   { NP = n;      gb_dirty = 1; }
#endif  /* GB_EMBED */

#ifndef GB_EMBED
/* ---- scores ------------------------------------------------------------ */

/*  The renderer's own clock and event times are double, not gbreal, and
    deliberately so. They are host-only scaffolding: the device has no score
    builder and no seconds, it has a sample counter. In single precision a
    time in seconds carried past a few seconds rounds to about a fiftieth of
    a sample, which is enough to move a strike one sample either way - a
    difference you cannot hear but which swamps any measurement of what the
    precision does to the VOICE. Keeping the clock exact leaves the A/B
    measuring the engine. The firmware's clock is an integer sample index
    (plat.h), so it has the same property for the same reason.  */
typedef struct { double t; int pos; gbreal vel; } Ev;

static int score_build(const char *name, Ev *ev, int max, double *tail)
{
	int n = 0, i;
	*tail = 1.0;
	if (!strcmp(name, "sweep")) {                /* every key, left to right */
		for (i = 0; i < NK && n < max; i++) {
			ev[n].t = 0.30 * i; ev[n].pos = i; ev[n].vel = 1.0; n++;
		}
	} else if (!strcmp(name, "one")) {            /* one key alone */
		/* which key, because the null test wants all sixteen one at a
		   time - one key a render, since the accompanying half answers on one
		   borrowed voice and sixteen at once would cut each other off there
		   and ring on here. 7 is the lowest key in the Centre layout and the
		   default, so a score that does not name a key gets that one. */
		ev[n].t = 0.1; ev[n].pos = ONEKEY; ev[n].vel = 1.0; n++;
	} else if (!strcmp(name, "fifth")) {          /* two keys a fifth apart */
		ev[n].t = 0.1; ev[n].pos = 7; ev[n].vel = 1.0; n++;
		ev[n].t = 0.1; ev[n].pos = 6; ev[n].vel = 1.0; n++;
	} else if (!strcmp(name, "retrig")) {      /* same key struck while ringing */
		ev[n].t = 0.10; ev[n].pos = 7; ev[n].vel = 1.0; n++;
		ev[n].t = 0.50; ev[n].pos = 7; ev[n].vel = 1.0; n++;
	} else if (!strcmp(name, "restrike")) {
		/* ONE BAR STRUCK RAPIDLY. retrig leaves 400 ms
		   between its two hits, which is a bar well into its decay; 120 ms
		   is a bar still near the top of it, which is where the restart's
		   step was biggest and is what a hand doing a roll on one gong
		   actually does. Key 7, the same bar retrig and one use. */
		double t = 0.10;
		for (i = 0; i < 6 && n < max; i++) {
			ev[n].t = t; ev[n].pos = 7; ev[n].vel = 1.0;
			t += 0.12; n++;
		}
		*tail = 1.5;
	} else if (!strcmp(name, "arpfast")) {
		/*  A FAST REPEATED ARPEGGIO. Four bars in turn,
		    90 ms apart, for two and a half seconds - so each bar comes round
		    again every 360 ms, which at the factory DECAY of 2.5 s is a bar
		    nowhere near finished. 28 strikes, 24 of them onto a ringing bar.
		    `restrike` is one bar rolled; this is the other thing a hand does,
		    and it is the case where the pool has to keep four bars' worth of
		    folded levels and decays apart. */
		static const int pat[] = { 7, 9, 11, 9 };
		double t = 0.10;
		for (i = 0; i < 28 && n < max; i++) {
			ev[n].t = t; ev[n].pos = pat[i & 3]; ev[n].vel = (i & 3) == 0 ? 1.0 : 0.82;
			t += 0.09; n++;
		}
		*tail = 2.0;
	} else if (!strcmp(name, "chord")) {
		ev[n].t = 0.10; ev[n].pos = 7; ev[n].vel = 1.0; n++;
		ev[n].t = 0.12; ev[n].pos = 9; ev[n].vel = 0.9; n++;
		ev[n].t = 0.14; ev[n].pos = 5; ev[n].vel = 0.8; n++;
		ev[n].t = 0.16; ev[n].pos = 11; ev[n].vel = 0.7; n++;
	} else if (!strcmp(name, "hold")) {           /* nothing: drone only */
		*tail = 0.0;
	} else if (!strcmp(name, "eight")) {
		/* ONE bar, struck eight times, which is the only way to hear what
		   HUMAN does: every other score changes the note as well. */
		double t = 0.1;
		for (i = 0; i < 8 && n < max; i++) {
			ev[n].t = t; ev[n].pos = 7; ev[n].vel = 1.0;
			t += 0.45; n++;
		}
		*tail = 1.5;
	} else if (!strcmp(name, "ends")) {
		/* the two ends of the board, which in the Centre layout hold the
		   top two pitches a tone apart - so keytrack's four octaves of
		   corner between them cannot be anything to do with pitch */
		static const int pat[] = { 0, 15, 1, 14 };
		double t = 0.1;
		for (i = 0; i < 4 && n < max; i++) {
			ev[n].t = t; ev[n].pos = pat[i]; ev[n].vel = 1.0;
			t += 0.30; n++;
		}
		*tail = 1.5;
	} else {                                      /* "phrase": thumbs playing */
		static const int pat[] = { 8, 9, 7, 10, 8, 6, 9, 11, 8, 7, 10, 9, 8, 12, 7, 8 };
		static const double dt[] = { .36,.18,.36,.18,.36,.36,.18,.18,.36,.18,.36,.18,.36,.36,.18,.72 };
		double t = 0.1;
		for (i = 0; i < NK && n < max; i++) {
			ev[n].t = t; ev[n].pos = pat[i]; ev[n].vel = (i % 4 == 0) ? 1.0 : 0.78;
			t += dt[i]; n++;
		}
		*tail = 1.5;
	}
	return n;
}

/* ---- wav out ----------------------------------------------------------- */

static void put32(FILE *f, uint32_t v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); fputc((v >> 16) & 255, f); fputc((v >> 24) & 255, f); }
static void put16(FILE *f, uint16_t v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }

static int write_wav(const char *path, const short *d, int frames)
{
	FILE *f = fopen(path, "wb");
	uint32_t bytes = (uint32_t)frames * 4;
	if (!f) { return 0; }
	fwrite("RIFF", 1, 4, f); put32(f, 36 + bytes); fwrite("WAVE", 1, 4, f);
	fwrite("fmt ", 1, 4, f); put32(f, 16); put16(f, 1); put16(f, 2);
	put32(f, (uint32_t)SR); put32(f, (uint32_t)SR * 4); put16(f, 4); put16(f, 16);
	fwrite("data", 1, 4, f); put32(f, bytes);
	fwrite(d, 2, (size_t)frames * 2, f);
	fclose(f);
	return 1;
}

/* ---- main -------------------------------------------------------------- */

static void dump_tables(void)
{
	int v, i;
	printf("alloy %u hockalloy %u sdial %.17g strange %.17g decay %.17g "
	       "root %d oct %d coct %d tuning %d np %d np2 %d layout %d "
	       "bright %.17g "
	       "bright2 %.17g a432 %d "
	       "width %.17g hdial %.17g human %.17g hhdial %.17g hockhuman %.17g "
	       "notes %d fifth %.17g degree5 %.17g hockpan %.17g "
	       "csdial %.17g cstrange %.17g cdecay %.17g chdial %.17g "
	       "chuman %.17g decaydial %.17g cdecaydial %.17g\n",
	       ALLOY, HOCK_ALLOY, SDIAL, strange_eff(), DECAY1, ROOT, OCT, COCT,
	       TUNING,
	       NP, NP2, LAYOUT, BRIGHT, BRIGHT2, A432, WIDTH, HDIAL, human_eff(), HHDIAL,
	       hock_human_eff(), TUNINGS[TUNING].n, drone_fifth_semis(),
	       degree5_semis(), hock_pan_pos(), CSDIAL, cycle_strange_eff(),
	       CDECAY1, CHDIAL, cycle_human_eff(),
	       dial_of_decay(DECAY1), dial_of_decay(CDECAY1));
	for (v = 0; v < NV; v++) {
		int pitch = (v < NK) ? MAP[v] : ((v >= HOCK0) ? MAP[v - HOCK0] : -1);
		printf("key %d pitch %d note %.17g freq %.17g panL %.17g "
		       "panR %.17g kpos %.17g\n",
		       v, pitch,
		       (v < NK) ? note_of(MAP[v])
		                : ((v >= HOCK0) ? note_of(MAP[v - HOCK0]) : GBK(0.0)),
		       tvfreq[v], tpanL[v], tpanR[v], tkpos[v]);
		for (i = 0; i < NPMAX; i++) {
			int k = v * NPMAX + i;
			printf("  p %d ratio %.17g level %.17g decay %.17g\n",
			       i, tratio[k], tlevel[k], tdecay[k]);
		}
	}
}

/* what the KIT'S OWN RECAST decides. Sound only - the figures' rotations are
   knobs, so nothing rolls them - and all of it Params rather than table
   entries, which is how tools/parity.py holds them to gb_roll.js's own
   kitRoll(). */
static void dump_drums(void)
{
	int vd, i;
	printf("drums dec %.17g %.17g %.17g %.17g kdrop %.17g "
	       "hcf %.17g hq %.17g ccf %.17g cq %.17g cgap %.17g "
	       "rtune %.17g rclk %.17g\n",
	       DR_DEC[0], DR_DEC[1], DR_DEC[2], DR_DEC[3], DR_KDROP,
	       DR_HCF, DR_HQ, DR_CCF, DR_CQ, DR_CGAP, DR_RTUNE, DR_RCLK);
	for (vd = 0; vd < NDR; vd++) {
		for (i = 0; i < MET_N[vd]; i++) {
			printf("metal %d %d rat %.17g lev %.17g dec %.17g\n", vd, i,
			       DR_MRAT[vd][i], DR_MLEV[vd][i], DR_MDEC[vd][i]);
		}
	}
}

static void dump_sched(void)
{
	int i;
	printf("SCHED %d\n", nslog);
	for (i = 0; i < nslog; i++) {
		printf("S %d %d %.17g %.17g\n", slog[i].tick, slog[i].voice,
		       slog[i].gain, slog[i].ms);
	}
}

/* a tick-indexed score, so the js, the C and the python can be driven over
   exactly the same ticks: --schedscore 0:8:1,4:9:0.8 */
static Ev sev[128];
static int nsev = 0;

static int parse_schedscore(char *s)
{
	char *p = s;
	nsev = 0;
	while (*p && nsev < 128) {
		int tk = atoi(p);
		char *c1 = strchr(p, ':');
		char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
		char *nx;
		if (!c1 || !c2) { return 0; }
		sev[nsev].t = tk;
		sev[nsev].pos = atoi(c1 + 1);
		sev[nsev].vel = atof(c2 + 1);
		nsev++;
		nx = strchr(p, ',');
		if (!nx) { break; }
		p = nx + 1;
	}
	return nsev;
}

/* which position a division is in, by its own name, so that a default says
   WHICH DIVISION it means and not which index that happens to be. */
static int div_named(const char *name)
{
	int i;
	for (i = 0; i < NDIV; i++) {
		if (!strcmp(DIVNAMES[i], name)) { return i; }
	}
	fprintf(stderr, "gb_ref: the division list has no %s\n", name);
	exit(2);
}

static void usage(void)
{
	printf(
"gb_ref [--alloy n] [--strange 0..1 (the knob)] [--strangex 0..1 (effective)]\n"
"       [--decay s] [--decaydial 0..1] [--strikelevel dB]\n"
"       [--root midi] [--octave -3..3] [--coctave -3..3] [--tuning 0..%d]\n"
"       [--custom c1 c2 ... (cents, any number of notes)] [--a432 0|1]\n"
"       [--partials 1..16] [--layout 0..8] [--bright 0..1] [--bright2 0..1]\n"
"       [--width 0..1]\n"
"       [--pluck 0|1] [--wave 0..%d]\n"
"       [--human 0..1 (the knob)] [--humanx 0..1 (effective)] [--humanseed n]\n"
"     STRIKE's gate, which the hocket bank shares:\n"
"       [--lpg 0|1] [--cutoff Hz] [--damp 0..1]\n"
"       [--keytrack 0..1]\n"
"     CYCLE: its own bars, its own alloy, its own wave and its own ring\n"
"       [--cycle 0..20] [--cyclediv 0..7] [--cyclelevel dB] [--calloy n]\n"
"       [--cstrange 0..1] [--cdecay s] [--cdecaydial 0..1] [--chuman 0..1]\n"
"       [--pluck2 0|1] [--wave2 0..%d]\n"
"     the VOICE switch, one per half, and SPACE\n"
"       [--voice 0..4] [--voice2 0..4]   0 Gong 1 Tine 2 Reed 3 Vibe\n"
"                                        4 Celesta\n"
"       [--cast n] [--ccast n]   which sixteen bars of each alloy a half is\n"
"                                cut from; 0 and 16 at the factory\n"
"       [--ckey]                 play the score on the ACCOMPANYING half\n"
"       [--onekey 0..15]         which key the score `one` strikes\n"
"       [--revamt 0..1] [--revsize 0..1]\n"
"       [--echoamt 0..1] [--echodiv 0..8] [--echoms ms] [--echofb 0..0.9]\n"
"       [--revtone 0..1] [--echotone 0..1] [--accrev 0|1] [--accecho 0|1]\n"
"       [--cutoff2 Hz] [--damp2 0..1] [--keytrack2 0..1]\n"
"       [--tempo bpm]\n"
"       [--arp 0..5] [--arplatch 0|1] [--arpdiv 0..7] [--arpoct 1..3]\n"
"       [--arpprob 0..1]\n"
"       [--hocket 0..4] [--hockamt dB] [--hockms 1..4000] [--hockdiv 0..8]\n"
"       [--hockprob 0..1]\n"
"       [--hockalloy n] [--hockpan 0..1] [--hockhuman 0..1]\n"
"     DRUMS: five kit-wide, and four voices with six each\n"
"       [--drumlevel dB] [--drumrate 0..7] [--drumprob 0..1]\n"
"       [--drumramp -1..1] [--drummetal 0..1] [--drumalloy n]\n"
"       [--kicklevel dB] [--kickhits n] [--kicksteps 1..16]\n"
"       [--kickrot 0..15] [--kicktune Hz] [--kickdecay s]\n"
"       [--hatlevel dB] [--hathits n] [--hatsteps 1..16]\n"
"       [--hatrot 0..15] [--hattone 0..1] [--hatdecay s]\n"
"       [--claplevel dB] [--claphits n] [--clapsteps 1..16]\n"
"       [--claprot 0..15] [--claptone 0..1] [--clapdecay s]\n"
"       [--rimlevel dB] [--rimhits n] [--rimsteps 1..16]\n"
"       [--rimrot 0..15] [--rimtune Hz] [--rimdecay s]\n"
"       [--drmrev 0|1] [--drmecho 0|1] [--drumat n]\n"
"       [--master x] [--bgain x] [--atkms x] [--burstms x]\n"
"       [--score phrase|sweep|one|fifth|chord|retrig|restrike|hold|ends|\n"
"        eight]\n"
"       [--seconds s] [--flipat s --flipwhat <control> --flipto n]\n"
"       [--schedscore tick:pos:vel,...] [--schedticks n] [--dumpsched]\n"
"       [--out f.wav] [--dump] [--cost] [--keepvoices] [--restart]\n"
"       [--keepdead] [--slowgate]\n"
"       [--dumphash] [--dumpstrike] [--dumpdrums]\n"
"\n"
"tunings (cents above the root):\n", NTUNING - 1, NWAVE - 1,
       NWAVE - 1);
	{
		int i, j;
		for (i = 0; i < NTUNING; i++) {
			printf("  %2d %-22s", i, TUNINGS[i].name);
			for (j = 0; j < TUNINGS[i].n; j++) {
				printf(" %g", TUNINGS[i].c[j]);
			}
			printf("\n");
		}
	}
	printf(
"layout: 0 centre, 1 fifths, 2 shuffle, 3 ladder\n"
"wave:   0 sine, 1 triangle, 2 soft square, 3 saw, 4 pulse, 5 half-sine,\n"
"        6 folded sine, 7 noise-tinted sine, 8 metal, 9 two-sine, 10 bottle.\n"
"        Both plucks read the table.\n"
"gate:   a vactrol lowpass gate per voice, in circuit at the factory and\n"
"        open. The strike pings it; --cutoff is how far it opens and --damp\n"
"        how fast it closes, and the one curve moves the filter and the\n"
"        amplitude together. STRIKE and the hocket bank share one set of the\n"
"        four knobs; CYCLE has its own, the 2 flags.\n"
"clock:  one TEMPO. A tick is a quarter beat and a step is a beat; div 0..4\n"
"        is 1/4, 1/2, 1, 2, 4 beats. The gong cycle is 16 CYCLE RATE steps.\n"
"arp:    0 off, 1 up, 2 down, 3 up-down, 4 random, 5 as played.\n"
"        --arpprob is the chance each step fires, 1 at the factory.\n"
"cycle:  0 off, 1 gong, 2 tambura, 3 kotekan, 4 bell, 5 iqa maqsum,\n"
"        6 iqa baladi, 7 ground, 8 chime, and twelve more:\n"
"        9 thirds, 10 falling thirds, 11 triad, 12 alberti,\n"
"        13 progression, 14 additive, 15 weave, 16 clave, 17 tresillo,\n"
"        18 tintal, 19 toll, 20 rain. --cycleprob thins any of them.\n"
"        (gong/kenong/kempul/kethuk off the one cycle)\n"
"hocket: 0 off, 1 echo, 2 interlock, 3 shadow, 4 pair. --hockamt is its\n"
"        level, and every mode answers under you. --hockdiv is\n"
"        a division of TEMPO, 0..4, and 5 is Free; --hockms is a number of\n"
"        milliseconds and sets Free, which is the factory state.\n"
"modeat: --modeat n turns CYCLE and ARP on at tick n of --schedticks\n"
"        instead of before the clock starts, which is how the rule that a\n"
"        part starts on the next BEAT and not the next tick is\n"
"        measured against the js and the python.\n"
"pluck:  0 = 1 ms attack ramp, 1 = scattered phases and a 2 ms noise burst\n"
"drums:  Two voices on the shared clock, each on a\n"
"        Euclidean figure of HITS in STEPS: the kick is the voice bank at\n"
"        one partial with a pitch drop, the hat is a band of noise through\n"
"        the same gate. HITS 0 is silent and is the factory. They ignore\n"
"        TUNING and ROOT: --kicktune is Hz. CYCLE's RECAST rolls the\n"
"        rotation of each figure and scatters the sound around the knobs.\n"
"        --drumat n turns the two HITS on at tick n instead of before the\n"
"        clock starts, which is how the figure's own first beat is measured.\n"
"restrike: a strike on a bar that is still ringing adds its energy to what\n"
"        is there - the phasor sum - and does not\n"
"        restart the phases, the amplitudes or the ramp. --restart puts back\n"
"        what it did before that fix, which is what the older\n"
"        regressions ask for.\n"
"decay:  --decay is seconds, 0.05 to 8; --decaydial is the knob, which is\n"
"        exponential over that range. Same for --cdecay / --cdecaydial.\n"
"flipwhat: np pluck wave pluck2 wave2 voice voice2 human strikelevel\n"
"        kicktune kickdecay hatdecay hattone drumlevel\n"
"        claptone clapdecay rimtune rimdecay drumramp drummetal\n"
"        recall - every control a preset holds, flipped at once\n"
"        master lpg revamt revsize echoamt echodiv echoms echofb\n"
"        revtone echotone accrev accecho cycle arp copyvoice\n"
"        cutoff damp keytrack cutoff2 damp2 keytrack2 chuman\n"
"        octave coctave cast ccast\n"
"        and every control that rebuilds a table:\n"
"        width hockpan root tuning a432 layout np voice voice2\n"
"        bright bright2 strange cstrange decay cdecay alloy calloy\n"
"        hockalloy\n"
"        hockhuman\n"
"voice:  five models on one engine - 0 Gong (the one the instrument\n"
"        started with), 1 Tine, 2 Reed, 3 Vibe, 4 Celesta. Each is a\n"
"        mode series the ratios are pulled towards instead of the harmonic\n"
"        series, a level law, a ping, what it does to DECAY, and on two of\n"
"        them a pickup that barks the harder it is hit. Per half: --voice\n"
"        serves the keys and the second player, --voice2 is CYCLE's.\n"
"cast:   which sixteen bars of an alloy a half is cut from - 0 and 16 at\n"
"        the factory, which is what the instrument has always done. Two\n"
"        halves with the same alloy AND the same cast are the same metal,\n"
"        which is what --flipwhat copyvoice makes them.\n"
"ckey:   plays the score on the ACCOMPANYING half - the same keys at the\n"
"        same moments, with CYCLE's voice, CYCLE's gate, CYCLE LEVEL and\n"
"        the key's own pitch, place on the row and pan. Two renders of one\n"
"        score, one with it and one without, subtract to silence after a\n"
"        copyvoice.\n"
"space:  a Dattorro plate and a tape echo, after both halves and outside\n"
"        the voices. Both are sends: at amount 0 the output is the dry sum\n"
"        to the bit. --revsize is the plate's size AND its decay:\n"
"        above 0.5 the plate is Dattorro's own and the decay runs\n"
"        0.40 to 0.78, and below it the whole box shrinks to 0.14 of its\n"
"        size with the decay down to 0.18 - a small, short room at 0.\n"
"        --echodiv is a division of TEMPO like the other three, off the one\n"
"        twelve-entry list in gb_divisions.h, and --echofb how much comes\n"
"        round again, each repeat darker than the one before.\n"
"STRANGE and HUMAN are knobs; the instrument uses their cubes.\n");
}

int main(int argc, char **argv)
{
	const char *out = NULL, *sc = "phrase";
	int dump = 0, dsched = 0, schedticks = 0, i, n, frames, f, tickno = 0;
	int docost = 0;             /* --cost             */
	int dhash = 0;              /* --dumphash         */
	int MODEAT = -1, want_cycle, want_arp;
	/* and the same question for the drums, which have
	   no MODE knob - the first HITS to leave 0 is what starts the figure. */
	int DRUMAT = -1, want_dh[NDR];
	const char *HKSUM = "";
	/* the kit's line and the LAYER's */
	const char *DRSUM = "";
	const char *LYSUM = "";
	Ev ev[64];
	double tail, last = 0, seconds = -1, next_tick;
	gbreal peak = 0, sum2 = 0;
	short *buf;

	/* the four division defaults, by name, before the
	   command line gets a chance to override any of them. */
	ECHO_DIV = div_named("1/4");
	ARP_DIV = div_named("1/8");
	CYCLE_DIV = div_named("1/4");
	/* the drums open on a sixteenth, which is one tick
	   of the shared clock */
	DRUM_DIV = div_named("1/16");
	HOCK_DIV = div_named("1/16");

	for (i = 1; i < argc; i++) {
		char *a = argv[i], *v = (i + 1 < argc) ? argv[i + 1] : NULL;
		if (!strcmp(a, "--help")) { usage(); return 0; }
		else if (!strcmp(a, "--dump")) { dump = 1; }
		else if (!strcmp(a, "--dumpsched")) { dsched = 1; }
		/* the strike's own draws, so that
		   tools/parity.py can hold this file's hash32 to gb_roll.js's and
		   to the python's - and to the arithmetic the gen~ codebox does
		   in doubles. Prints every stream of the first few strikes. */
		else if (!strcmp(a, "--dumphash")) { dhash = 1; }
		/* what the render cost the per-sample loop,
		   counted while it ran. */
		else if (!strcmp(a, "--cost")) { docost = 1; }
		/* no voice lifecycle at all. */
		else if (!strcmp(a, "--keepvoices")) { RECLAIM = 0; }
		/*  retirement off: every partial keeps being summed however quiet
		    it has become - see KEEPDEAD above.  */
		else if (!strcmp(a, "--keepdead")) { KEEPDEAD = 1; }
		/*  the control grid off: the vactrol and the corner are worked out
		    on every sample - see SLOWGATE above.  */
		else if (!strcmp(a, "--slowgate")) { SLOWGATE = 1; }
		else if (!strcmp(a, "--nopickup")) { NOPICKUP = 1; }
		else if (!strcmp(a, "--restart")) { RESTART = 1; }
		else if (!strcmp(a, "--dumpstrike")) { DUMPSTRIKE = 1; }
		else if (!strcmp(a, "--dumpdrums")) { DUMPDRUMS = 1; }
		else if (!v) { fprintf(stderr, "missing value for %s\n", a); return 2; }
		else if (!strcmp(a, "--alloy"))    { ALLOY = (uint32_t)strtoul(v, 0, 10); i++; }
		else if (!strcmp(a, "--strange"))  { SDIAL = atof(v); i++; }
		else if (!strcmp(a, "--strangex")) { SDIAL = pow(atof(v) < 0 ? 0 : atof(v), GBK(1.0)/GBK(3.0)); i++; }
		else if (!strcmp(a, "--decay"))    { DECAY1 = atof(v); i++; }
		else if (!strcmp(a, "--decaydial")) { DECAY1 = decay_of_dial(atof(v)); i++; }
		else if (!strcmp(a, "--cstrange")) { CSDIAL = atof(v); i++; }
		else if (!strcmp(a, "--cdecay"))   { CDECAY1 = atof(v); i++; }
		else if (!strcmp(a, "--cdecaydial")) { CDECAY1 = decay_of_dial(atof(v)); i++; }
		else if (!strcmp(a, "--chuman"))   { CHDIAL = atof(v); i++; }
		else if (!strcmp(a, "--strikelevel")) { STRIKE_DB = atof(v); i++; }
		else if (!strcmp(a, "--root"))     { ROOT = atoi(v); i++; }
		else if (!strcmp(a, "--coctave")) { COCT = atoi(v); i++; }
		else if (!strcmp(a, "--octave"))   { OCT = atoi(v); i++; }
		else if (!strcmp(a, "--tuning"))   { TUNING = atoi(v); i++; }
		else if (!strcmp(a, "--a432"))     { A432 = atoi(v); i++; }
		else if (!strcmp(a, "--width"))    { WIDTH = atof(v); i++; }
		else if (!strcmp(a, "--partials")) { NP = atoi(v); i++; }
		/* the cost cap's ceiling, % of one audio block, 0 off */
		else if (!strcmp(a, "--ceiling")) { gb_set_ceiling((float)atof(v)); i++; }
		/* CYCLE's own count. --partials alone is STRIKE's, so a script
		   that wants both says both. */
		else if (!strcmp(a, "--partials2")) { NP2 = atoi(v); i++; }
		else if (!strcmp(a, "--partialsboth")) {
			NP = atoi(v); NP2 = NP; i++;
		}
		else if (!strcmp(a, "--layout"))   { LAYOUT = atoi(v); i++; }
		else if (!strcmp(a, "--bright"))   { BRIGHT = atof(v); i++; }
		else if (!strcmp(a, "--bright2"))  { BRIGHT2 = atof(v); i++; }
		else if (!strcmp(a, "--pluck"))    { PLUCK = atoi(v); i++; }
		else if (!strcmp(a, "--wave"))     { WAVE = atoi(v); i++; }
		else if (!strcmp(a, "--pluck2"))   { PLUCK2 = atoi(v); i++; }
		else if (!strcmp(a, "--wave2"))    { WAVE2 = atoi(v); i++; }
		else if (!strcmp(a, "--voice"))    { VOICE = atoi(v); i++; }
		else if (!strcmp(a, "--voice2"))   { VOICE2 = atoi(v); i++; }
		/* which sixteen bars of each alloy a half is
		   cut from. 0 and 16 are the factory, which is where rounds 1.5 to
		   1.10 had them without being able to say so. */
		/* play the score on the ACCOMPANYING half
		   instead of on yours - the same keys, the same moments, the other
		   half's voice and gate. Two renders of one score, one with this
		   flag and one without, are what the null test subtracts. */
		else if (!strcmp(a, "--ckey"))     { CKEY = 1; }
		else if (!strcmp(a, "--onekey"))   { ONEKEY = atoi(v); i++; }
		else if (!strcmp(a, "--cast"))
			{ STRIKE_CAST = (uint32_t)strtoul(v, 0, 10); i++; }
		else if (!strcmp(a, "--ccast"))
			{ CYCLE_CAST = (uint32_t)strtoul(v, 0, 10); i++; }
		else if (!strcmp(a, "--revamt"))   { REV_AMT = atof(v); i++; }
		else if (!strcmp(a, "--revsize"))  { REV_SIZE = atof(v); i++; }
		else if (!strcmp(a, "--echoamt"))  { ECHO_AMT = atof(v); i++; }
		else if (!strcmp(a, "--echodiv"))  { ECHO_DIV = atoi(v);
		                                     ECHO_FREE = (ECHO_DIV >= DIV_FREE);
		                                     i++; }
		else if (!strcmp(a, "--echoms"))   { ECHO_MS = atof(v);
		                                     ECHO_FREE = 1; i++; }
		else if (!strcmp(a, "--accrev"))   { ACC_REV = atoi(v); i++; }
		else if (!strcmp(a, "--accecho"))  { ACC_ECHO = atoi(v); i++; }
		else if (!strcmp(a, "--revtone"))  { REV_TONE = atof(v); i++; }
		else if (!strcmp(a, "--echotone")) { ECHO_TONE = atof(v); i++; }
		else if (!strcmp(a, "--echofb"))   { ECHO_FB = atof(v); i++; }
		else if (!strcmp(a, "--calloy"))   { CYCLE_ALLOY = (uint32_t)strtoul(v, 0, 10); i++; }
		else if (!strcmp(a, "--human"))    { HDIAL = atof(v); i++; }
		else if (!strcmp(a, "--humanx"))   { HDIAL = sqrt(atof(v) < 0 ? 0 : atof(v)); i++; }
		else if (!strcmp(a, "--hockhuman")){ HHDIAL = atof(v); i++; }
		else if (!strcmp(a, "--humanseed")){ HUMANSEED = atof(v); i++; }
		else if (!strcmp(a, "--lpg"))      { LPG = atoi(v); i++; }
		else if (!strcmp(a, "--cutoff"))   { CUTOFF = atof(v); i++; }
		else if (!strcmp(a, "--damp"))     { DAMP = atof(v); i++; }
		else if (!strcmp(a, "--keytrack")) { KEYTRACK = atof(v); i++; }
		else if (!strcmp(a, "--cutoff2"))  { CUTOFF2 = atof(v); i++; }
		else if (!strcmp(a, "--damp2"))    { DAMP2 = atof(v); i++; }
		else if (!strcmp(a, "--keytrack2")){ KEYTRACK2 = atof(v); i++; }
		else if (!strcmp(a, "--tempo"))    { TEMPO = atof(v); i++; }
		else if (!strcmp(a, "--arp"))      { ARP = atoi(v); i++; }
		else if (!strcmp(a, "--arplatch")) { ARP_LATCH = atoi(v); i++; }
		else if (!strcmp(a, "--arpdiv"))   { ARP_DIV = atoi(v); i++; }
		else if (!strcmp(a, "--arpoct"))   { ARP_OCT = atoi(v); i++; }
		else if (!strcmp(a, "--arpprob"))  { ARP_PROB = atof(v); i++; }
		/* the arpeggiator's second voice */
		else if (!strcmp(a, "--layer"))    { LAYER = atoi(v); i++; }
		else if (!strcmp(a, "--layerlevel")) { LAYER_DB = atof(v); i++; }
		else if (!strcmp(a, "--cycle"))    { CYCLE = atoi(v); i++; }
		else if (!strcmp(a, "--modeat"))   { MODEAT = atoi(v); i++; }
		else if (!strcmp(a, "--cycleprob")){ CYCLE_PROB = atof(v); i++; }
		/* the kit. Five kit-wide, four a voice, and two sound knobs a
		   voice. */
		else if (!strcmp(a, "--drumlevel")) { DRUM_DB = atof(v); i++; }
		else if (!strcmp(a, "--drumrate"))  { DRUM_DIV = atoi(v); i++; }
		else if (!strcmp(a, "--drumprob"))  { DRUM_PROB = atof(v); i++; }
		else if (!strcmp(a, "--drumramp"))  { DRUM_RAMP = atof(v); i++; }
		else if (!strcmp(a, "--drummetal")) { DRUM_METAL = atof(v); i++; }
		else if (!strcmp(a, "--drumalloy")) {
			DRUM_ALLOY = (uint32_t)strtoul(v, NULL, 10); i++; }
		else if (!strcmp(a, "--kicklevel")) { DRUM_LEV[0] = atof(v); i++; }
		else if (!strcmp(a, "--hatlevel"))  { DRUM_LEV[1] = atof(v); i++; }
		else if (!strcmp(a, "--claplevel")) { DRUM_LEV[2] = atof(v); i++; }
		else if (!strcmp(a, "--rimlevel"))  { DRUM_LEV[3] = atof(v); i++; }
		else if (!strcmp(a, "--kickhits"))  { DRUM_HITS[0] = atoi(v); i++; }
		else if (!strcmp(a, "--hathits"))   { DRUM_HITS[1] = atoi(v); i++; }
		else if (!strcmp(a, "--claphits"))  { DRUM_HITS[2] = atoi(v); i++; }
		else if (!strcmp(a, "--rimhits"))   { DRUM_HITS[3] = atoi(v); i++; }
		else if (!strcmp(a, "--kicksteps")) { DRUM_STEPS[0] = atoi(v); i++; }
		else if (!strcmp(a, "--hatsteps"))  { DRUM_STEPS[1] = atoi(v); i++; }
		else if (!strcmp(a, "--clapsteps")) { DRUM_STEPS[2] = atoi(v); i++; }
		else if (!strcmp(a, "--rimsteps"))  { DRUM_STEPS[3] = atoi(v); i++; }
		else if (!strcmp(a, "--kickrot"))   { DRUM_ROT[0] = atoi(v); i++; }
		else if (!strcmp(a, "--hatrot"))    { DRUM_ROT[1] = atoi(v); i++; }
		else if (!strcmp(a, "--claprot"))   { DRUM_ROT[2] = atoi(v); i++; }
		else if (!strcmp(a, "--rimrot"))    { DRUM_ROT[3] = atoi(v); i++; }
		else if (!strcmp(a, "--kicktune"))  { KICK_TUNE = atof(v); i++; }
		else if (!strcmp(a, "--kickdecay")) { KICK_DEC = atof(v); i++; }
		else if (!strcmp(a, "--hattone"))   { HAT_TONE = atof(v); i++; }
		else if (!strcmp(a, "--hatdecay"))  { HAT_DEC = atof(v); i++; }
		else if (!strcmp(a, "--claptone"))  { CLAP_TONE = atof(v); i++; }
		else if (!strcmp(a, "--clapdecay")) { CLAP_DEC = atof(v); i++; }
		else if (!strcmp(a, "--rimtune"))   { RIM_TUNE = atof(v); i++; }
		else if (!strcmp(a, "--rimdecay"))  { RIM_DEC = atof(v); i++; }
		else if (!strcmp(a, "--drmrev"))    { DRM_REV = atoi(v); i++; }
		else if (!strcmp(a, "--drmecho"))   { DRM_ECHO = atoi(v); i++; }
		else if (!strcmp(a, "--drumat"))    { DRUMAT = atoi(v); i++; }
		else if (!strcmp(a, "--cyclediv")) { CYCLE_DIV = atoi(v); i++; }
		else if (!strcmp(a, "--cyclelevel")){ CYCLE_DB = atof(v); i++; }
		else if (!strcmp(a, "--hocket"))   { HOCKET = atoi(v); i++; }
		else if (!strcmp(a, "--hockamt")){ HOCK_DB = atof(v); i++; }
		else if (!strcmp(a, "--hockms"))   { HOCK_MS = atof(v);
		                                     HOCK_FREE = 1; i++; }
		else if (!strcmp(a, "--hockdiv"))  { HOCK_DIV = atoi(v);
		                                     HOCK_FREE = (HOCK_DIV >= DIV_FREE);
		                                     i++; }
		else if (!strcmp(a, "--hockprob")) { HOCK_PROB = atof(v); i++; }
		else if (!strcmp(a, "--hockalloy")){ HOCK_ALLOY = (uint32_t)strtoul(v, 0, 10); i++; }
		else if (!strcmp(a, "--hockpan")){ HOCK_PAN = atof(v); i++; }
		else if (!strcmp(a, "--master"))   { MASTER = atof(v); i++; }
		else if (!strcmp(a, "--bgain"))    { BGAIN = atof(v); i++; }
		else if (!strcmp(a, "--atkms"))    { ATKMS = atof(v); i++; }
		else if (!strcmp(a, "--burstms"))  { BURSTMS = atof(v); i++; }
		else if (!strcmp(a, "--score"))    { sc = v; i++; }
		else if (!strcmp(a, "--seconds"))  { seconds = atof(v); i++; }
		else if (!strcmp(a, "--schedscore")) {
			if (!parse_schedscore(v)) {
				fprintf(stderr, "--schedscore wants tick:pos:vel,...\n");
				return 2;
			}
			i++;
		}
		else if (!strcmp(a, "--schedticks")) { schedticks = atoi(v); i++; }
		else if (!strcmp(a, "--flipat"))   { FLIPAT = atof(v); i++; }
		else if (!strcmp(a, "--flipwhat")) { FLIPWHAT = v; i++; }
		else if (!strcmp(a, "--flipto"))   { FLIPTO = atof(v); i++; }
		else if (!strcmp(a, "--out"))      { out = v; i++; }
		else if (!strcmp(a, "--custom")) {
			/* any number of cents values: a tuning is a list of cents and
			   the keys fill as many octaves as it allows */
			int j = 0;
			while (i + 1 < argc && argv[i + 1][0] != '-' && j < MAXCENTS) {
				TUNINGS[NTUNING - 1].c[j++] = atof(argv[++i]);
			}
			if (j < 1) {
				fprintf(stderr, "--custom needs at least one cents value\n");
				return 2;
			}
			TUNINGS[NTUNING - 1].n = j;
		}
		else { fprintf(stderr, "unknown option %s\n", a); return 2; }
	}
	if (NP < 1) { NP = 1; } if (NP > NPMAX) { NP = NPMAX; }
	if (NP2 < 1) { NP2 = 1; } if (NP2 > NPMAX) { NP2 = NPMAX; }
	if (OCT < -OCT_MAX) { OCT = -OCT_MAX; } if (OCT > OCT_MAX) { OCT = OCT_MAX; }
	if (COCT < -OCT_MAX) { COCT = -OCT_MAX; }
	if (COCT > OCT_MAX) { COCT = OCT_MAX; }
	if (LAYOUT < 0) { LAYOUT = 0; }
	if (LAYOUT > NLAYOUT - 1) { LAYOUT = NLAYOUT - 1; }
	if (WAVE < 0) { WAVE = 0; } if (WAVE > NWAVE - 1) { WAVE = NWAVE - 1; }
	if (WAVE2 < 0) { WAVE2 = 0; }
	if (WAVE2 > NWAVE - 1) { WAVE2 = NWAVE - 1; }
	if (TUNING < 0) { TUNING = 0; } if (TUNING > NTUNING - 1) { TUNING = NTUNING - 1; }

	if (WIDTH < 0) { WIDTH = 0; } if (WIDTH > 1) { WIDTH = 1; }
	if (ARP < 0) { ARP = 0; } if (ARP > 5) { ARP = 5; }
	if (ARP_OCT < 1) { ARP_OCT = 1; } if (ARP_OCT > 3) { ARP_OCT = 3; }
	if (CYCLE < 0) { CYCLE = 0; }
	if (CYCLE > NCYCLE - 1) { CYCLE = NCYCLE - 1; }
	if (HOCKET < 0) { HOCKET = 0; } if (HOCKET > 4) { HOCKET = 4; }
	HOCK_MS = clamp_ms(HOCK_MS);
	/* NDIV, off the one list, rather than a 4 written here */
	if (CYCLE_DIV < 0) { CYCLE_DIV = 0; }
	if (CYCLE_DIV > NDIV - 1) { CYCLE_DIV = NDIV - 1; }
	if (ARP_DIV < 0) { ARP_DIV = 0; }
	if (ARP_DIV > NDIV - 1) { ARP_DIV = NDIV - 1; }
	if (ARP_PROB < 0) { ARP_PROB = 0; } if (ARP_PROB > 1) { ARP_PROB = 1; }
	/* the drums' own clamps, the same ones gb_roll.js
	   applies. HITS is NOT clamped to STEPS: euclid() returns a hit on
	   every step once hits reaches steps, which is the same figure a clamp
	   would have given, and leaving it alone means every position on the
	   menu is the number the engine is using. */
	if (DRUM_DIV < 0) { DRUM_DIV = div_named("1/16"); }
	if (DRUM_DIV > NDIV - 1) { DRUM_DIV = NDIV - 1; }
	if (DRUM_PROB < 0) { DRUM_PROB = 0; }
	if (DRUM_PROB > 1) { DRUM_PROB = 1; }
	if (KICK_TUNE < 30) { KICK_TUNE = 30; }
	if (KICK_TUNE > 200) { KICK_TUNE = 200; }
	if (KICK_DEC < GBK(0.02)) { KICK_DEC = GBK(0.02); }
	if (KICK_DEC > GBK(1.5)) { KICK_DEC = GBK(1.5); }
	if (HAT_TONE < 0) { HAT_TONE = 0; } if (HAT_TONE > 1) { HAT_TONE = 1; }
	if (HAT_DEC < GBK(0.005)) { HAT_DEC = GBK(0.005); }
	if (HAT_DEC > GBK(0.5)) { HAT_DEC = GBK(0.5); }
	if (CLAP_TONE < 0) { CLAP_TONE = 0; }
	if (CLAP_TONE > 1) { CLAP_TONE = 1; }
	if (CLAP_DEC < GBK(0.01)) { CLAP_DEC = GBK(0.01); }
	if (CLAP_DEC > GBK(0.6)) { CLAP_DEC = GBK(0.6); }
	if (RIM_TUNE < 300) { RIM_TUNE = 300; }
	if (RIM_TUNE > 6000) { RIM_TUNE = 6000; }
	if (RIM_DEC < GBK(0.003)) { RIM_DEC = GBK(0.003); }
	if (RIM_DEC > GBK(0.3)) { RIM_DEC = GBK(0.3); }
	if (DRUM_RAMP < -1) { DRUM_RAMP = -1; }
	if (DRUM_RAMP > 1) { DRUM_RAMP = 1; }
	if (DRUM_METAL < 0) { DRUM_METAL = 0; }
	if (DRUM_METAL > 1) { DRUM_METAL = 1; }
	{
		int vd;
		for (vd = 0; vd < NDR; vd++) {
			if (DRUM_STEPS[vd] < 1) { DRUM_STEPS[vd] = 1; }
			if (DRUM_STEPS[vd] > 16) { DRUM_STEPS[vd] = 16; }
			if (DRUM_HITS[vd] < 0) { DRUM_HITS[vd] = 0; }
			if (DRUM_HITS[vd] > 16) { DRUM_HITS[vd] = 16; }
			/* ROTATE is not clamped to STEPS, because euclid() takes it
			   modulo STEPS and every rotation is a figure - the same
			   reasoning that leaves HITS unclamped. The menu's own 0 to 15
			   is the only bound it needs. */
			if (DRUM_ROT[vd] < 0) { DRUM_ROT[vd] = 0; }
			if (DRUM_ROT[vd] > 15) { DRUM_ROT[vd] = 15; }
			if (DRUM_LEV[vd] < -24) { DRUM_LEV[vd] = -24; }
			if (DRUM_LEV[vd] > 6) { DRUM_LEV[vd] = 6; }
		}
	}
	DRM_REV = DRM_REV ? 1 : 0;
	DRM_ECHO = DRM_ECHO ? 1 : 0;
	if (TEMPO < 20) { TEMPO = 20; } if (TEMPO > 300) { TEMPO = 300; }
	if (DAMP < 0) { DAMP = 0; } if (DAMP > 1) { DAMP = 1; }
	if (DAMP2 < 0) { DAMP2 = 0; } if (DAMP2 > 1) { DAMP2 = 1; }
	if (DECAY1 < DEC_LO) { DECAY1 = DEC_LO; }
	if (DECAY1 > DEC_HI) { DECAY1 = DEC_HI; }
	if (CDECAY1 < DEC_LO) { CDECAY1 = DEC_LO; }
	if (CDECAY1 > DEC_HI) { CDECAY1 = DEC_HI; }
	if (HOCK_PAN < 0) { HOCK_PAN = 0; } if (HOCK_PAN > 1) { HOCK_PAN = 1; }
	/* five voices, clamped rather than coerced to 0/1, so a saved
	   record still selects the voice it selected and an out-of-range number
	   cannot pick a table that is not there. */
	if (VOICE < 0) { VOICE = 0; } if (VOICE > NVM - 1) { VOICE = NVM - 1; }
	if (VOICE2 < 0) { VOICE2 = 0; }
	if (VOICE2 > NVM - 1) { VOICE2 = NVM - 1; }
	if (ONEKEY < 0) { ONEKEY = 0; } if (ONEKEY > NK - 1) { ONEKEY = NK - 1; }
	if (STRIKE_CAST > 65520u) { STRIKE_CAST = 65520u; }
	if (CYCLE_CAST > 65520u) { CYCLE_CAST = 65520u; }
	if (REV_AMT < 0) { REV_AMT = 0; } if (REV_AMT > 1) { REV_AMT = 1; }
	if (REV_SIZE < 0) { REV_SIZE = 0; } if (REV_SIZE > 1) { REV_SIZE = 1; }
	if (ECHO_AMT < 0) { ECHO_AMT = 0; } if (ECHO_AMT > 1) { ECHO_AMT = 1; }
	if (ECHO_FB < 0) { ECHO_FB = 0; } if (ECHO_FB > GBK(0.9)) { ECHO_FB = GBK(0.9); }
	REV_TONE = clampd(REV_TONE, 0, 1);
	ECHO_TONE = clampd(ECHO_TONE, 0, 1);
	ACC_REV = ACC_REV ? 1 : 0;
	ACC_ECHO = ACC_ECHO ? 1 : 0;
	if (ECHO_DIV < 0) { ECHO_DIV = 0; }
	if (ECHO_DIV > DIV_FREE) { ECHO_DIV = DIV_FREE; }
	if (HOCK_DIV < 0) { HOCK_DIV = 0; }
	if (HOCK_DIV > DIV_FREE) { HOCK_DIV = DIV_FREE; }

	build_modes();
	build_tables();
	/* before anything else needs the engine: the strike draws, as
	   "H seed strike stream value". */
	if (dhash) {
		int st, sm;
		gbreal sd;
		for (sd = 0; sd <= 2; sd += 1) {
			for (st = 1; st <= 4; st++) {
				for (sm = 0; sm < 19; sm++) {
					int stream = (sm < 3) ? sm : (sm + 13);
					printf("H %.0f %d %d %.17g\n", sd, st, stream,
					       uni_strike(sd, (gbreal)st, stream));
				}
			}
		}
		if (!out && !schedticks && !dump) { return 0; }
	}
	if (DUMPDRUMS) { dump_drums(); }
	if (dump) { dump_tables(); if (!out && !schedticks) { return 0; } }
	if (DUMPDRUMS && !dump && !out && !schedticks) { return 0; }

	engine_init();

	/* the tick-indexed path: no audio, just the schedule, so the js and the
	   python can be driven over the same ticks and diffed */
	if (schedticks > 0) {
		int k, j;
		/* with --modeat the two MODE knobs are turned
		   on at tick n and not before the clock starts, so the origins are
		   set the way a hand sets them - and what has to come out is that
		   each part still starts on a BEAT. */
		want_cycle = CYCLE;
		want_arp = ARP;
		if (MODEAT >= 0) { CYCLE = 0; ARP = 0; }
		for (k = 0; k < NDR; k++) { want_dh[k] = DRUM_HITS[k]; }
		if (DRUMAT >= 0) {
			for (k = 0; k < NDR; k++) { DRUM_HITS[k] = 0; }
		}
		for (k = 0; k < schedticks; k++) {
			if (MODEAT == k) {
				if (want_cycle >= 1) { CYCLE = want_cycle; cycle_origin_now(); }
				if (want_arp >= 1) { ARP = want_arp; astep = 0; arp_origin_now(); }
			}
			if (DRUMAT == k) {
				int q;
				for (q = 0; q < NDR; q++) { DRUM_HITS[q] = want_dh[q]; }
				drum_origin_now();
			}
			NOW = (long)((gbreal)k * SR * GBK(60.0) / (TEMPO * STEP_TICKS) + GBK(0.5));
			for (j = 0; j < nsev; j++) {
				if ((int)sev[j].t == k) {
					if (CKEY) {
						cycle_key(sev[j].pos,
						          sev[j].vel * db_gain(CYCLE_DB));
					} else {
						play_key(sev[j].pos + 1, sev[j].vel, 0);
					}
				}
			}
			clock_tick();
		}
		if (dsched) { dump_sched(); }
		return 0;
	}

	if (!out) {
		fprintf(stderr, "nothing to do: pass --out file.wav, --dump or "
		        "--schedticks n\n");
		return 2;
	}

	n = score_build(sc, ev, 64, &tail);
	for (i = 0; i < n; i++) { if (ev[i].t > last) { last = ev[i].t; } }
	frames = (int)((last + DECAY1 + tail) * SR);
	if (CYCLE) {
		/* long enough for one whole cycle and the gong's own tail */
		int want = (int)((cycle_ticks() * tick_ms() / GBK(1000.0) + GBK(4.0)) * SR);
		if (frames < want) { frames = want; }
		if (want < (int)(GBK(8.0) * SR)) { want = (int)(GBK(8.0) * SR); }
		if (frames < want) { frames = want; }
	}
	if (ARP && frames < (int)(GBK(8.0) * SR)) { frames = (int)(GBK(8.0) * SR); }
	if (seconds > 0) { frames = (int)(seconds * SR); }
	buf = (short *)calloc((size_t)frames * 2, sizeof(short));
	if (!buf) { return 1; }

	next_tick = GBK(0.0);
	for (f = 0, i = 0; f < frames; f++) {
		gbreal l, r;
		double t = f / (double)SR;
		if (FLIPAT >= 0 && t >= FLIPAT) {
			/* Turn a knob mid-render, exactly as a hand would. Nothing here
			   is allowed to reach a voice that is already ringing. */
			/* PARTIALS, WIDTH, A432, ROOT, TUNING and HOCKET PAN also rewrite
			   the tables, because the roll owns them - in the patch the same
			   message goes to the js, and for PARTIALS to gen~ as well. */
			if      (!strcmp(FLIPWHAT, "np"))     { NP = (int)FLIPTO; build_tables(); }
			else if (!strcmp(FLIPWHAT, "np2"))    { NP2 = (int)FLIPTO; build_tables(); }
			/* the five controls that move a pan or a
			   pitch and nothing else take the small rebuild, exactly as
			   gb_roll.js's width(), a432(), root(), tuning() and
			   hockpan() do. */
			else if (!strcmp(FLIPWHAT, "width"))  { WIDTH = FLIPTO; re_pan(); }
			else if (!strcmp(FLIPWHAT, "a432"))   { A432 = (int)FLIPTO; re_pitch(); }
			else if (!strcmp(FLIPWHAT, "root"))   { ROOT = (int)FLIPTO; re_pitch(); }
			else if (!strcmp(FLIPWHAT, "tuning")) { TUNING = (int)FLIPTO; re_pitch(); }
			else if (!strcmp(FLIPWHAT, "hockpan")) { HOCK_PAN = FLIPTO; re_pan(); }
			/* the drums' own knobs, so that the
			   standing rule - a control change lands on the next strike
			   and never on a ringing voice - is measured on them too.
			   KICK TUNE and the two DECAYs are tables, so they take the
			   rebuild that owns them; the hat's band is the js's
			   arithmetic and goes to gen~ as a Param. */
			else if (!strcmp(FLIPWHAT, "kicktune")) {
				KICK_TUNE = FLIPTO; re_pitch();
			}
			else if (!strcmp(FLIPWHAT, "kickdecay")) {
				KICK_DEC = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "hatdecay")) {
				HAT_DEC = FLIPTO; build_tables();
			}
			/* a tone knob re-rolls the kit around its new centre, and
			   that re-rolls the METAL partials, which are in the three
			   tables - so it is a rebuild and not just a re-pitch */
			else if (!strcmp(FLIPWHAT, "hattone")) {
				HAT_TONE = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "claptone")) {
				CLAP_TONE = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "clapdecay")) {
				CLAP_DEC = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "rimtune")) {
				RIM_TUNE = FLIPTO; re_pitch();
			}
			else if (!strcmp(FLIPWHAT, "rimdecay")) {
				RIM_DEC = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "drumramp")) { DRUM_RAMP = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "drummetal")) {
				DRUM_METAL = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "drumlevel")) { DRUM_DB = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "pluck"))  { PLUCK = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "wave"))   { WAVE = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "pluck2")) { PLUCK2 = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "wave2"))  { WAVE2 = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "voice"))  { VOICE = (int)FLIPTO; build_tables(); }
			else if (!strcmp(FLIPWHAT, "voice2")) { VOICE2 = (int)FLIPTO; build_tables(); }
			else if (!strcmp(FLIPWHAT, "revamt")) { REV_AMT = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "revsize")) { REV_SIZE = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "echoamt")) { ECHO_AMT = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "echofb")) { ECHO_FB = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "accrev")) { ACC_REV = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "accecho")) { ACC_ECHO = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "revtone")) { REV_TONE = FLIPTO; }
			/* COPY VOICE, mid-render. The panel
			   does this by moving ELEVEN controls from one half onto
			   the other, so that is what this does - and because
			   every one of them reaches a voice through the roll or
			   through the strike's own latch, it lands on the next
			   strike and not on a gong that is already ringing,
			   which is what tools/check_latch.py measures. 0 is your
			   gongs onto the accompanying ones, 1 the other way. */
			else if (!strcmp(FLIPWHAT, "copyvoice")) {
				if ((int)FLIPTO == 0) {
					CSDIAL = SDIAL; CDECAY1 = DECAY1;
					CHDIAL = HDIAL; BRIGHT2 = BRIGHT;
					CUTOFF2 = CUTOFF; DAMP2 = DAMP;
					KEYTRACK2 = KEYTRACK; WAVE2 = WAVE;
					PLUCK2 = PLUCK; VOICE2 = VOICE;
					/* the thirteenth */
					NP2 = NP;
					CYCLE_ALLOY = ALLOY;
					CYCLE_CAST = STRIKE_CAST;
				} else {
					SDIAL = CSDIAL; DECAY1 = CDECAY1;
					HDIAL = CHDIAL; BRIGHT = BRIGHT2;
					CUTOFF = CUTOFF2; DAMP = DAMP2;
					KEYTRACK = KEYTRACK2; WAVE = WAVE2;
					PLUCK = PLUCK2; VOICE = VOICE2;
					NP = NP2;
					ALLOY = CYCLE_ALLOY;
					STRIKE_CAST = CYCLE_CAST;
				}
				build_tables();
			}
			else if (!strcmp(FLIPWHAT, "echotone")) { ECHO_TONE = FLIPTO; }
			/* the cast, mid-render. It re-rolls
			   every bar in the bank, which is the broadest table
			   change the instrument has, and it has to land on the
			   next strike like the narrowest. */
			/* an octave per half, mid-render. Both of them re-pitch a
			   whole bank, both have to land on the next strike, and
			   re-pitching is all they do. */
			else if (!strcmp(FLIPWHAT, "octave")) {
				OCT = (int)FLIPTO;
				re_pitch();
			}
			else if (!strcmp(FLIPWHAT, "coctave")) {
				COCT = (int)FLIPTO;
				re_pitch();
			}
			/* and the eight rebuild controls that would otherwise have
			   no flip, so that the audit in tools/check_audio.py can say
			   EVERY control that touches a table was tried against the
			   clock and not just most of them. */
			else if (!strcmp(FLIPWHAT, "layout")) {
				LAYOUT = (int)FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "strange")) {
				SDIAL = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "cstrange")) {
				CSDIAL = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "decay")) {
				DECAY1 = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "cdecay")) {
				CDECAY1 = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "alloy")) {
				ALLOY = (uint32_t)FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "calloy")) {
				CYCLE_ALLOY = (uint32_t)FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "hockalloy")) {
				HOCK_ALLOY = (uint32_t)FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "cast")) {
				STRIKE_CAST = (uint32_t)FLIPTO;
				build_tables();
			}
			else if (!strcmp(FLIPWHAT, "ccast")) {
				CYCLE_CAST = (uint32_t)FLIPTO;
				build_tables();
			}
			else if (!strcmp(FLIPWHAT, "echodiv")) {
				ECHO_DIV = (int)FLIPTO;
				ECHO_FREE = (ECHO_DIV >= DIV_FREE);
			}
			else if (!strcmp(FLIPWHAT, "echoms")) {
				ECHO_MS = FLIPTO; ECHO_FREE = 1;
			}
			/* the MODE knobs, mid-render. Leaving Off is what starts a
			   part, and what it starts on is the next BEAT of the shared
			   clock and not the sixteenth the knob happened to be turned
			   on. */
			else if (!strcmp(FLIPWHAT, "cycle")) {
				int was = CYCLE;
				CYCLE = (int)FLIPTO;
				if (CYCLE >= 1 && was == 0) { cycle_origin_now(); }
			}
			else if (!strcmp(FLIPWHAT, "arp")) {
				int was = ARP;
				ARP = (int)FLIPTO;
				astep = 0;
				if (ARP >= 1 && was == 0) { arp_origin_now(); }
			}
			/* A RECALL LANDS ON THE NEXT STRIKE like every other control
			   change and never on a ringing note. A recall is not one control
			   change, it is all of them at once, so this flips the whole
			   instrument in one go - every
			   control a preset holds that changes how a voice renders - and
			   tools/check_latch.py measures that a ringing note does not
			   move and the next strike does. */
			else if (!strcmp(FLIPWHAT, "recall")) {
				ALLOY = 858764u; CYCLE_ALLOY = 532268u;
				HOCK_ALLOY = 894700u;
				SDIAL = GBK(0.9); CSDIAL = GBK(0.7);
				DECAY1 = GBK(0.4); CDECAY1 = GBK(1.5);
				HDIAL = GBK(1.0); CHDIAL = GBK(0.8); HHDIAL = GBK(0.2);
				ROOT = 60; OCT = -1; TUNING = 11; A432 = 1;
				NP = 16; NP2 = 16; LAYOUT = 1; BRIGHT = 1; BRIGHT2 = GBK(0.6);
				WIDTH = GBK(0.2); PLUCK = 1; WAVE = 5; PLUCK2 = 1; WAVE2 = 8;
				VOICE = 1; VOICE2 = 1;
				LPG = 1; CUTOFF = 500; DAMP = GBK(0.6); KEYTRACK = GBK(0.9);
				CUTOFF2 = 700; DAMP2 = GBK(0.3); KEYTRACK2 = GBK(0.1);
				STRIKE_DB = -5; CYCLE_DB = -2; HOCK_PAN = GBK(0.2);
				build_tables();
			}
			else if (!strcmp(FLIPWHAT, "human"))  { HDIAL = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "strikelevel")) { STRIKE_DB = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "hockhuman")) { HHDIAL = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "master")) { MASTER = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "lpg"))    { LPG = (int)FLIPTO; }
			else if (!strcmp(FLIPWHAT, "cutoff")) { CUTOFF = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "damp"))   { DAMP = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "keytrack")) { KEYTRACK = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "chuman")) { CHDIAL = FLIPTO; }
			/* BRIGHT moves which rolled ratio sits in which slot, so
			   it is a TABLE value and the tables have to be rebuilt -
			   like np, root and tuning, and unlike the gate's knobs,
			   which gen~ latches per voice at the strike. The voices
			   already ringing are untouched either way: they read the
			   table at their own strike and keep what they read. */
			else if (!strcmp(FLIPWHAT, "bright")) {
				BRIGHT = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "bright2")) {
				BRIGHT2 = FLIPTO; build_tables();
			}
			else if (!strcmp(FLIPWHAT, "cutoff2")) { CUTOFF2 = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "damp2"))  { DAMP2 = FLIPTO; }
			else if (!strcmp(FLIPWHAT, "keytrack2")) { KEYTRACK2 = FLIPTO; }
			else { fprintf(stderr, "unknown --flipwhat %s\n", FLIPWHAT); return 2; }
			FLIPAT = -1;
		}
		NOW = f;
		while (i < n && ev[i].t <= t) {
			if (CKEY) { cycle_key(ev[i].pos, ev[i].vel * db_gain(CYCLE_DB)); }
			else      { play_key(ev[i].pos + 1, ev[i].vel, 0); }
			i++;
		}
		while ((double)f >= next_tick) {
			clock_tick();
			tickno++;
			next_tick = (double)tickno * (double)SR * 60.0 / ((double)TEMPO * STEP_TICKS);
		}
		/* the second player's answers, which are in milliseconds and so land
		   on a sample of their own rather than on a tick */
		drain_pending();
		/*  run to the next thing that is due and no further -
		 *  the next score event, the next clock tick, the knob flip, a hocket answer
		 *  - so every decision still lands on the sample it always landed on, and
		 *  everything between is one voice at a time for the whole run. */
		{
			long run = (long)frames - f, g, jj;
			if (run > GBLK) { run = GBLK; }
			if (i < n) { g = first_at_secs(ev[i].t, (double)SR) - f; if (g < run) { run = g; } }
			g = first_at_frame(next_tick) - f; if (g < run) { run = g; }
			if (FLIPAT >= 0) { g = first_at_secs(FLIPAT, (double)SR) - f; if (g < run) { run = g; } }
			g = pend_next(); if (g >= 0 && g < run) { run = g; }
			if (run < 1) { run = 1; }
			run_block((int)run);
			for (jj = 0; jj < run; jj++) {
				l = obL[jj];
				r = obR[jj];
				if (fabs(l) > peak) { peak = fabs(l); }
				if (fabs(r) > peak) { peak = fabs(r); }
				sum2 += l * l + r * r;
				buf[(f + jj) * 2]     = (short)lrint(l * GBK(32767.0) > 32767 ? 32767 : (l * GBK(32767.0) < -32768 ? -32768 : l * GBK(32767.0)));
				buf[(f + jj) * 2 + 1] = (short)lrint(r * GBK(32767.0) > 32767 ? 32767 : (r * GBK(32767.0) < -32768 ? -32768 : r * GBK(32767.0)));
			}
			f += run - 1;          /* the for's own f++ takes the last one */
		}
	}
	if (!write_wav(out, buf, frames)) { fprintf(stderr, "cannot write %s\n", out); return 1; }
	if (dsched) { dump_sched(); }
	/* the hocket's delay, in the summary line: the delay can be a
	   division of TEMPO or a number of milliseconds, so the line has to say
	   which. */
	{
		static char hk[64];
		if (HOCKET) {
			snprintf(hk, sizeof hk, " %.0f ms (%s)", hock_ms_now(),
			         HOCK_FREE ? "free" : DIVNAMES[HOCK_DIV]);
		} else {
			hk[0] = 0;
		}
		HKSUM = hk;
	}
	/* and the kit and the LAYER, so that a demo
	   render says what it was playing. Both print nothing at all when they
	   are off, which is where they open. */
	{
		static char dr[128];
		int vd, any = 0;
		for (vd = 0; vd < NDR; vd++) { if (DRUM_HITS[vd] > 0) { any = 1; } }
		if (any) {
			snprintf(dr, sizeof dr,
			         "  drums %d/%d+%d %d/%d+%d %d/%d+%d %d/%d+%d "
			         "ramp %.2f metal %.2f",
			         DRUM_HITS[0], DRUM_STEPS[0], DRUM_ROT[0],
			         DRUM_HITS[1], DRUM_STEPS[1], DRUM_ROT[1],
			         DRUM_HITS[2], DRUM_STEPS[2], DRUM_ROT[2],
			         DRUM_HITS[3], DRUM_STEPS[3], DRUM_ROT[3],
			         DRUM_RAMP, DRUM_METAL);
		} else {
			dr[0] = 0;
		}
		DRSUM = dr;
	}
	{
		static char ly[48];
		if (LAYER >= 1) {
			snprintf(ly, sizeof ly, " layer %s %.1f dB",
			         LAYERNAMES[LAYER], LAYER_DB);
		} else {
			ly[0] = 0;
		}
		LYSUM = ly;
	}
	fprintf(stderr, "%s  %s  alloy %u bars %u-%u strange %.2f->%.4f "
	        "decay %.2f %s%s oct %d "
	        "np %d/%d %s %s/%s %s pluck %d human %.2f->%.4f gate %s  "
	        "%.0f BPM  cycle %s (strange %.2f decay %.2f)  arp %s%s  "
	        "hocket %s%s%s%s  master %.4f (%.1f dB)  peak %.3f rms %.1f dBFS  "
	        "%.1fs\n",
	        out, sc, ALLOY, STRIKE_CAST, STRIKE_CAST + NK - 1,
	        SDIAL, strange_eff(), DECAY1, TUNINGS[TUNING].name,
	        A432 ? " A432" : "", OCT, NP, NP2, LAYOUTNAMES[LAYOUT],
	        VOICENAMES[VOICE], VOICENAMES[VOICE2], WAVENAMES[WAVE],
	        PLUCK, HDIAL, human_eff(),
	        LPG ? "low-pass" : "off", TEMPO,
	        CYCLENAMES[CYCLE], CSDIAL, CDECAY1, ARPNAMES[ARP],
	        ARP_PROB < 1 ? " thinned" : "", HOCKNAMES[HOCKET],
	        HKSUM, LYSUM, DRSUM,
	        MASTER, 20 * log10(MASTER + GBK(1e-12)),
	        peak, 20 * log10(sqrt(sum2 / (GBK(2.0) * frames)) + GBK(1e-12)), frames / SR);
#if GB_POOLRENDER
	/*  How many strikes in this render landed on a bar that was still
	    ringing, which is the case a folded gate can get wrong. 0 means a
	    render proves nothing about re-strikes. */
	fprintf(stderr, "pool  re-strikes onto a ringing bar: %ld\n", pool_restruck);
#endif
	/* the measurement, not an estimate. The ceiling is what the same
	   render would cost with no lifecycle at all, once every voice had been
	   struck - forty voices times the partial count - and what is printed is
	   how much of it was actually spent. */
	if (docost) {
		gbreal ceil_p = (gbreal)cost_samp * NV * NP;
		gbreal ceil_v = (gbreal)cost_samp * NV;
		fprintf(stderr, "cost  %lld samples  partial updates %lld "
		        "(%.1f%% of 40x%d = %lld)  voice updates %lld (%.1f%%)  "
		        "%.2f partial updates a sample\n",
		        cost_samp, cost_part,
		        ceil_p > 0 ? GBK(100.0) * cost_part / ceil_p : GBK(0.0), NP,
		        (long long)ceil_p, cost_voice,
		        ceil_v > 0 ? GBK(100.0) * cost_voice / ceil_v : GBK(0.0),
		        cost_samp ? (gbreal)cost_part / cost_samp : GBK(0.0));
	}
	free(buf);
	return 0;
}
#endif  /* GB_EMBED: the CLI half */
