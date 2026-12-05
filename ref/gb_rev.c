/*  THE REVERB. See gb_rev.h for what it is and gb_pool.c for where it is
 *  summed in.
 *
 *  ---------------------------------------------------------------------
 *  WHY IT IS BUILT THIS WAY. The costing behind these numbers is in
 *  `reverb-study/` on the branch `reverb-cost-study`; the decisions are not
 *  re-argued here:
 *
 *    - THE TANK PROGRAMS ARE ONE MACHINE. Plate, Hall, Room and Ambience are
 *      ref/gb_ref.c's Dattorro tank with different room scales, tank decays
 *      and damping, so they cost each other nothing: 223 issue slots an
 *      output sample, 6.01 % of a block, 174 us.
 *    - HALF RATE, FLOAT. The tank is clocked every other output sample and
 *      the return walked to in between. That halves both the chip time and
 *      the memory against full rate, for a difference the study measured at
 *      the top of the tail only.
 *    - BEFORE THE LIMITER, and before P_HEAD. The limiter is a gain that
 *      gives way, not a ceiling; after it the reverb would be the part that
 *      distorts, straight into tanh's knee, and the breakup would land on the
 *      tail - the quietest, most exposed part of the sound. Before it, the
 *      reverb ducks with everything else, which is what makes a reverb sound
 *      like a room the instrument is in.
 *    - OUTSIDE WIDTH. A mono send and a fixed stereo return. WIDTH is a pan
 *      law on the dry voices; turning it down does not narrow the room, and
 *      at WIDTH 0 the reverb is the only stereo the instrument has, which is
 *      a good sound rather than a bug.
 *    - TONE IS THE IN-TANK DAMPING, and the old 700 Hz output tilt is gone
 *      with it: the tilt was two filters and four multiplies, about 12 slots,
 *      and the damping coefficient is already inside the feedback loop, so
 *      TONE costs nothing and pays for PREDELAY, which costs 7.
 *
 *  ---------------------------------------------------------------------
 *  AND THE CHOICES THE COSTING DID NOT SETTLE:
 *
 *    - PREDELAY RUNS 0 TO 200 ms on a tank program, wider than the 120 ms the
 *      costing proposed, so that the useful end of the range is found by ear
 *      rather than guessed. 200 ms at half rate is 4,410 floats.
 *    - A PROGRAM SWITCH FADES THE WET OUT over 15 ms, clears the block,
 *      rebuilds, and fades back in, because a program change moves the
 *      geometry and an uncleared block would bang. Nothing else does.
 *    - THE BUDGET COMES DOWN BY WHAT THE PROGRAM COSTS, rounded UP so the cap
 *      is never optimistic: 7 overtones for a tank program, 3 for Echo, 0
 *      when it is Off. See rev_cost().
 */
/*  NO INCLUDES. This file is #included from the bottom of gb_pool.c, which
    has already pulled in math.h and string.h BEFORE the firmware's own
    fast-math macros rename cosf and friends. Including math.h again here
    lands after those macros and the SDK's declarations then collide with
    them - which is exactly what happened the first time.  */

const char *const REV_NAME[REV_NPROG] = {
	"Off", "Ambience", "Room", "Plate", "Hall", "Echo"
};

/* ---- Dattorro's own numbers, as ref/gb_ref.c has them ------------------ */
#define RV_BW     GBK(0.9995)    /* the input bandwidth one-pole            */
#define RV_ID1    GBK(0.75)      /* the two input diffusers                 */
#define RV_ID2    GBK(0.625)
#define RV_DD1    GBK(-0.7)      /* and the two in each half of the tank    */
#define RV_DD2    GBK(0.5)
#define RV_OUT    GBK(0.6)       /* the output taps' sum gain               */
#define RV_EPS    GBK(0.000001)  /* under this the tail has gone            */
#define RV_TAILS  GBK(1.0)       /* and how long it is given to go, seconds */

static const int RV_LEN[12] = { 142, 107, 379, 277,
                                672, 4453, 1800, 3720,
                                908, 4217, 2656, 3163 };
static const int RV_TAP[14] = { 266, 2974, 1913, 1996, 1990, 187, 1066,
                                353, 3627, 1228, 2673, 2111, 335, 121 };

/*  THE BUFFERS ARE SIZED FOR THE LARGEST PROGRAM, which is Hall. One block
    is shared by all six, so it has to hold the biggest.
 
    At half rate the scale factor is (SR/2)/29761, which is 0.741 at 44.1 kHz,
    and Hall's room is 1.4 - so the longest line is RV_LEN x 1.037. Sized at
    x 1.1 with four samples over, which is 24,747 floats, 98,988 B - Hall's
    own 97,176 B with the margin on.  */
#define RVN(i) (RV_LEN[i] * 11 / 10 + 4)
#define RVD1 (142 * 11 / 10 + 4)
#define RVD2 (107 * 11 / 10 + 4)
#define RVD3 (379 * 11 / 10 + 4)
#define RVD4 (277 * 11 / 10 + 4)
#define RVL1 (672 * 11 / 10 + 4)
#define RVL2 (4453 * 11 / 10 + 4)
#define RVL3 (1800 * 11 / 10 + 4)
#define RVL4 (3720 * 11 / 10 + 4)
#define RVR1 (908 * 11 / 10 + 4)
#define RVR2 (4217 * 11 / 10 + 4)
#define RVR3 (2656 * 11 / 10 + 4)
#define RVR4 (3163 * 11 / 10 + 4)

/*  ---- PREDELAY: 200 ms at the half-rate clock, 4,410 floats, 17,640 B.
 *
 *  AND THE LINE IS SIZED FOR A FULL SECOND, because Echo reads it as an ECHO
 *  TIME and wants the widest range the pool can afford.
 *
 *  WHAT A SECOND COSTS, priced before it was spent. The line runs at the
 *  tank's own half-rate clock, 22,050 Hz at 44.1 kHz, in float:
 *
 *       200 ms    4,416 floats    17,664 B   (what it was)
 *       500 ms   11,031 floats    44,124 B
 *     1,000 ms   22,056 floats    88,224 B   (this image)
 *     1,500 ms   33,081 floats   132,324 B
 *     2,000 ms   44,106 floats   176,424 B
 *
 *  The pool is 344,064 B and the image used 198,192 of it before this
 *  change, so there were 145,872 B free. A second takes 70,560 more than the
 *  200 ms did and leaves 75,312 - about a fifth of the pool still in hand.
 *  Two seconds does not fit at all. A second and a half fits and leaves
 *  31,212, which is under a tenth, and it is not taken: it buys echo times
 *  past the point where a repeat stops being a repeat, and it leaves nothing
 *  in the pool to build the next thing out of.
 *
 *  THE TANK PROGRAMS ARE UNTOUCHED BY THIS. Their PREDELAY still runs 0 to
 *  200 ms at 2 ms a click, because widening it would have changed what every
 *  saved preset's PREDELAY byte MEANS and cost the knob four fifths of its
 *  resolution on a control where 2 ms is audible. Only Echo reads the long
 *  end of the line: one knob, one meaning per program, with the milliseconds
 *  on the screen either way.  */
#define RV_PDMAX_MS GBK(200.0)
#define RV_PDN      22056
/*  ---- ECHO'S OWN RANGE. 10 ms to 1,000 ms.
 *
 *  IT DOES NOT START AT ZERO, and that is not tidiness. A delay line of no
 *  length fed back into itself is a zero-length comb: the write and the read
 *  are the same sample, and the feedback multiply has nothing between it and
 *  itself. 10 ms is the shortest slapback worth having and it means every
 *  position of the knob is an echo. It also means no turn of PREDELAY does
 *  nothing on this program, which is the rule tools/rev_check.py holds every
 *  knob to.  */
#define RV_ECHO_MIN_MS GBK(10.0)
#define RV_ECHO_MAX_MS GBK(1000.0)

/*  THERE ARE NO WINDOW BUFFERS HERE. A reverse program would need two, at
    2 x 4,416 floats = 35,328 B of the pool, and they could not safely share
    the tank's block even though a reverse program never runs the tank:
    overlaying two machines on one buffer is what makes a program switch
    bang. With no reverse program the question does not arise, and the pool
    keeps the 35,328 B.  */

/*  all float, which is what the study costed and half what a double would
    take. On the device gbreal is already float; on the Mac it is double, and
    the reverb is deliberately NOT double there - the point of these buffers
    is to be the device's.  */
/*  GB_POOL PUTS THEM IN THE POOL SECTION and not in .bss. Without it the
    linker said so in as many words - "region RAM overflowed by 78,768 bytes"
    - because .bss is the chip's 96 KB and these buffers are 150 KB. The pool
    is 336 KB and is exactly what it is for.  */
static GB_POOL float rvd1[RVD1], rvd2[RVD2], rvd3[RVD3], rvd4[RVD4];
static GB_POOL float rvl1[RVL1], rvl2[RVL2], rvl3[RVL3], rvl4[RVL4];
static GB_POOL float rvr1[RVR1], rvr2[RVR2], rvr3[RVR3], rvr4[RVR4];
static GB_POOL float rvpd[RV_PDN];

static int rvp1, rvp2, rvp3, rvp4, rvq1, rvq2, rvq3, rvq4;
static int rvs1, rvs2, rvs3, rvs4;
static int rvn1, rvn2, rvn3, rvn4, rvm1, rvm2, rvm3, rvm4;
static int rvo1, rvo2, rvo3, rvo4;
static int rvtl1, rvtl2, rvtl3, rvtl4, rvtl5, rvtl6, rvtl7;
static int rvtr1, rvtr2, rvtr3, rvtr4, rvtr5, rvtr6, rvtr7;

static gbreal RSR = GBK(44100.0);     /* the OUTPUT rate                    */
static gbreal RHZ = GBK(22050.0);     /* and the tank's, which is half it   */
static gbreal rvsc;                   /* lengths per Dattorro sample        */

static int    PROG = REV_OFF;
/*  ---- MIX IS A CROSSFADE AND NOT A SEND --------------------------------
 *
 *  A knob that multiplies the WET and adds it to an untouched dry does not
 *  reach wet: at MIX 100 on Plate the dry measures 57.1 % of the output by
 *  RMS, so the knob's top means "all of the wet" rather than "all wet".
 *
 *  So there are TWO gains, and K_MIX keeps its meaning as the wet one so that
 *  every reader of rev_mix() is right.
 *
 *  THE LAW IS EQUAL POWER - cos and sin of a quarter turn - and not a
 *  straight line. Two signals that are not copies of each other sum by
 *  POWER, so a straight-line crossfade sags about 3 dB in the middle, which
 *  is heard as a dip exactly where the knob is used most. cos/sin holds
 *  dry^2 + wet^2 at 1 the whole way across. At 0.5 both are 0.7071, which is
 *  equal parts dry and wet.
 *
 *  AND IT IS EXACT AT BOTH ENDS, which matters more than the shape between:
 *  cos(0) is 1 and sin(0) is 0 to the bit, so MIX 0 is the dry alone exactly
 *  as before - the frozen gate cases do not move - and at MIX 1 the dry gain
 *  is 0 and nothing of it survives.
 *
 *  COMPUTED HERE AND NOT IN THE RENDER. POOL_OUT runs per sample; this runs
 *  when the knob moves, which the panel pushes at frame rate - 60 trig pairs
 *  a second against 44,100 samples.  */
static gbreal K_MIX = GBK(0.0), K_MIXD = GBK(1.0), K_DEC = GBK(0.5);
static gbreal K_PRE = GBK(0.0), K_TONE = GBK(0.83);

/*  ---- TONE, AIMED AT THE BAND THE INSTRUMENT ACTUALLY HAS --------------
 *
 *  WHY THE RANGE IS WHAT IT IS. `damp` is the coefficient of the one-poles
 *  in the tank. Swept over 0.0005 to 0.5005 it covers a cutoff of about
 *  22 kHz down to about 5 kHz, and THE GONGS DO NOT GO THERE: the direct
 *  sound measures a centroid of 222 Hz with everything above 4 kHz already
 *  58 dB down, so such a knob sweeps a band the instrument does not produce
 *  and filters silence. Measured that way (tools/tone_check.py) the whole
 *  dial moves the energy above 1 kHz by 0.0 to 1.6 dB and the spectral
 *  centroid not at all - x1.00 on every program.
 *
 *  WHAT IT DOES NOW. The one-pole's own coefficient a = 1 - damp is swept by
 *  a CUBIC between REV_TONE_A_LO and REV_TONE_A_HI, which puts the cutoff at
 *  about 400 Hz, 1.3 kHz, 4.2 kHz and 22 kHz at dial 0, 50, 75 and 100. A
 *  cubic and not a logarithm because the device has no libm: a = ALO +
 *  (AHI - ALO) * t^3 is two multiplies, and it spaces the dial the way the
 *  ear hears a filter sweep, which a straight line does not.
 *
 *  AND IT IS WORKED OUT ONCE, not per sample: the dial only moves when a hand
 *  moves it, so two multiplies and an add 44,100 times a second to arrive at
 *  the same number would be waste.
 *
 *  THE POWER-ON VALUE IS 0.83, which is a cutoff of 6.4 kHz - the same place
 *  the linear sweep's 0.2 sat, so an instrument straight out of the box
 *  sounds as it always did and everything below 83 on the dial is territory
 *  the linear sweep could not reach. A saved preset's byte is carried across
 *  by the same arithmetic - see GB_SAVE_VER in pool/app.c.
 *
 *  a = 1 - exp(-2*pi*fc/fs) at 44.1 kHz:  400 Hz -> 0.0554, open -> 0.9995 */
#define REV_TONE_A_LO GBK(0.0554)
#define REV_TONE_A_HI GBK(0.9995)
/*  AND THE SAME SWEEP, SHALLOWER, ON THE RETURN - about 1.2 kHz at dial 0.
 *
 *  AMBIENCE NEEDED THIS AND THE OTHERS DID NOT. It is the one program with
 *  `early` set: it reads the output taps before the tank has gone round, so
 *  the in-tank damping above barely reaches its output. Measured with only
 *  the tank sweeping, Room moved 4.2 dB, Plate 10.0 and Hall 6.5 - and
 *  AMBIENCE 0.6, which is no audible change at all.
 *
 *  So the input bandwidth follows TONE too. It is the natural place for it -
 *  it is what a real room does to the sound going into it, everything
 *  downstream sees it, and it is a filter that was already there at a FIXED
 *  0.9995. Shallower than the tank's, because the two compound: the tank's
 *  one-pole is applied every time round and the input's only once.  */
#define REV_TONE_IN_LO GBK(0.1572)     /* ~1.2 kHz at 44.1 kHz */
#define REV_TONE_IN_HI GBK(0.9995)
static gbreal RV_TONE_D = GBK(0.0);       /* 1 - a, worked out by rev_tone_calc */
static gbreal RV_TONE_IN = GBK(0.9995);   /* the input one-pole's own a */

static void rev_tone_calc(void)
{
	gbreal t = K_TONE, t3, a;
	t3 = t * t * t;
	a = REV_TONE_A_LO + (REV_TONE_A_HI - REV_TONE_A_LO) * t3;
	RV_TONE_D = GBK(1.0) - a;
	RV_TONE_IN = REV_TONE_IN_LO + (REV_TONE_IN_HI - REV_TONE_IN_LO) * t3;
}

static gbreal rvbw, rvdl, rvdr, rvrun;
static gbreal rvwl, rvwr;             /* the last tank output, held         */
static gbreal rvwl0, rvwr0;           /* and the one before, to walk from   */
static int    rvphase;                /* 0: clock the tank this sample      */
static int    rvpdw, rvpdn;           /* the predelay's write head, length  */

/*  THE SWITCH FADE. A program change reinterprets every line over the same
    buffer, so a read lands on a sample written for a different line - you
    hear a burst of unrelated audio, not a crossfade. Clearing instead stops
    the tail dead, which is a click. So: fade the wet out over 15 ms, clear
    and rebuild while it is silent, fade back in. The gain multiply is MIX's,
    already there, so this costs a control-rate state machine and nothing per
    sample. The player hears a short duck, which is predictable and honest.  */
#define RV_FADE_MS GBK(15.0)
static gbreal rvfade = GBK(1.0);      /* 0 silent, 1 open                   */
static gbreal rvfstep;
static int    rvpend = -1;            /* the program waiting for the fade   */

/*  NONLIN's gate: the tank is held near unity so the tail does not decay,
    then cut. DECAY is how long it holds.  */

/*  REVERSE: which window is recording, where in it, and its length  */
/*  TONE's one-poles on the RETURN - see the output taps below  */
static gbreal rvrl, rvrr;

/* ---- the programs ------------------------------------------------------
 *
 *  room      the scale Dattorro's lengths are multiplied by
 *  dec       the tank feedback at DECAY 0.5, and how far the knob moves it
 *  early     1: read the output taps early, which is what makes Ambience a
 *            program of its own rather than a preset of Room
 */
typedef struct {
	gbreal room, dec, decspan;
	int    early;
} RevProg;

/*  THE CONSTANTS ARE THE COSTING STUDY'S, with the middle taken wherever it
    gave a range. Ambience and Room are both the plate, smaller, and differ
    only by degree, so Ambience is given the early tap set - that is what
    makes it a program of its own rather than a preset of Room.  */
static const RevProg RVP[REV_NPROG] = {
	/*  room      dec        span      early */
	{ GBK(1.0),  GBK(0.00), GBK(0.00), 0 },  /* Off      */
	{ GBK(0.35), GBK(0.10), GBK(0.25), 1 },  /* Ambience */
	{ GBK(0.50), GBK(0.38), GBK(0.35), 0 },  /* Room     */
	{ GBK(1.00), GBK(0.50), GBK(0.45), 0 },  /* Plate    */
	{ GBK(1.40), GBK(0.62), GBK(0.36), 0 },  /* Hall     */
	/*  ECHO. `room` and `early` mean nothing here - there
	    is no tank to scale and no tap to read early - but `dec` and
	    `decspan` are exactly what they are everywhere else, the feedback at
	    DECAY 0.5 and how far the knob moves it. So Echo's repeats come out
	    of the same two numbers the tails do, read by the same line, and
	    DECAY 0 is one repeat while DECAY 100 is 0.85 and a long train.  */
	{ GBK(1.00), GBK(0.425), GBK(0.425), 0 } /* Echo     */
};

/*  WHAT EACH PROGRAM COSTS THE OVERTONE BUDGET, in plain overtones, and
    ROUNDED UP so the cap is never optimistic. Measured on the unit, in
    silence, where PART and COST are both 0 and no partial can
    confound it: the four tank programs take 189 us where the costing study
    said 174. They are the same tank at a different room scale, so they all
    cost the same and share one row's worth of figure.  */
/*  ---- AND ECHO'S, WHICH IS 3 AND NOT 1.
 *
 *  Echo's figure is measured against the tank on the Mac, in silence, where
 *  PART and COST are both 0 and no partial can confound it. What carries
 *  across to the device is the RATIO, because the thing being compared is
 *  two machines on one chip rather than one machine on two.
 *
 *  COUNTING THE ARITHMETIC GIVES 1, AND IT IS WRONG. One read, one one-pole,
 *  one multiply-add, one store and a wrap, every OTHER output sample,
 *  against the tank's 223 issue slots - a twentieth, rounded up, 1.
 *  tools/echo_renders.py measures it at 37 % of the tank over ten minutes
 *  of silence, five runs, taking the fastest: Hall costs 0.307 s over Off
 *  and Echo 0.114 s. Seven times that is 2.60, which rounds UP to 3.
 *
 *  WHERE THE COUNT GOES WRONG is the SHARED half. Off is skipped whole -
 *  rev_run() returns before anything - so what either program costs against
 *  Off includes the fade state machine, the tail countdown, the half-rate
 *  phase branch and the walk between clocked samples. The tank pays that
 *  once among 223 slots and Echo pays it once among ten, so counting only
 *  the machine's own arithmetic undercounts Echo by a long way. THAT IS
 *  NOT AN ARTEFACT OF THE MAC: the same work happens on the device.
 *
 *  AND THE ECHO TIME DOES NOT CHANGE IT, which is how the figure is known to
 *  be arithmetic and not the Mac's cache: measured at 10 ms, 20 ms, 110 ms,
 *  310 ms and a full second, the line walks a buffer from a few hundred
 *  bytes to 88 KB and the cost holds between 0.114 and 0.121 s throughout.
 *  A cache effect would have climbed with the buffer and would not have
 *  transferred to the chip, whose pool is plain SRAM.
 *
 *  ROUNDED UP, as every other row is, so the cap is never optimistic. The
 *  difference can be reclaimed by measuring it the way the other rows were
 *  measured: on the unit, in silence, with the Load page's own reading.  */
static const int RV_COST[REV_NPROG] = { 0, 7, 7, 7, 7, 3 };

int rev_cost(void) { return RV_COST[PROG]; }
int rev_prog(void) { return PROG; }
int rev_prog_showing(void) { return (rvpend >= 0) ? rvpend : PROG; }
gbreal rev_mix(void) { return K_MIX; }

/*  PREDELAY in ms, which is what the screen shows. There is no second
    function for a window length: every program reads this knob as a time,
    and only its range changes.  */
/*  AND IT ANSWERS FOR THE PENDING PROGRAM, the way rev_decay_s() does and
    for the same reason - rev_set_prog() parks a change and the render takes
    it a few milliseconds later, so reading PROG here would put the OTHER
    program's milliseconds on the screen for as long as the page sat there,
    which is a fault that has happened on DECAY.  */
static gbreal rev_pd_ms_at(int p)
{
	if (p == REV_ECHO) {
		return RV_ECHO_MIN_MS
		       + K_PRE * (RV_ECHO_MAX_MS - RV_ECHO_MIN_MS);
	}
	return K_PRE * RV_PDMAX_MS;
}

gbreal rev_predelay_ms(void)
{
	return rev_pd_ms_at((rvpend >= 0) ? rvpend : PROG);
}

/*  THE LINE, not the knob: rvpdn is in samples at the tank's own clock.  */
gbreal rev_line_ms(void)
{
	if (RHZ < GBK(1.0)) { return GBK(0.0); }
	return (gbreal)rvpdn * GBK(1000.0) / RHZ;
}

/*  HOW MANY REPEATS, which is what DECAY means on Echo.
 *
 *  The same arithmetic rev_decay_s() does, stopped one step earlier: a
 *  repeat is a gain of `dec`, so the number of them before the train is
 *  60 dB down is ln(1000) / -ln(dec). At DECAY 0 the feedback is 0 and there
 *  is exactly ONE repeat - the delayed copy itself - which is the answer the
 *  logarithm cannot give and is written out instead.  */
int rev_decay_reps(void)
{
	gbreal dec;
	int p = (rvpend >= 0) ? rvpend : PROG;
	if (p != REV_ECHO) { return 0; }
	dec = RVP[p].dec + RVP[p].decspan * (K_DEC - GBK(0.5)) * GBK(2.0);
	if (dec < GBK(0.001)) { return 1; }
	if (dec > GBK(0.9995)) { dec = GBK(0.9995); }
	return 1 + (int)(GBK(6.907755278982137) / -log(dec));
}

/*  THE DECAY KNOB IN SECONDS, so the reverb page can read it the way the
    Main page's DECAY reads.
 
    HOW IT IS WORKED OUT. The tank is a figure of eight: the signal goes
    round through the left half - an allpass, a delay, the damping, then
    another allpass and delay - and then through the right half the same way,
    and `dec` multiplies it ONCE IN EACH HALF. So one full circulation is a
    gain of dec SQUARED over a path of all eight line lengths.
 
    RT60 is the time to fall 60 dB, which is a factor of 1000:
        dec^(2N) = 1/1000   ->   N = ln(1000) / (-2 ln dec)
    circulations, each of (sum of the eight) samples at the tank's own
    half-rate clock.
 
    IT IS AN ESTIMATE AND THE PAGE SHOULD BE READ AS ONE. The damping takes
    the top off faster than the bottom, so a real tail measures shorter than
    this at high frequencies and about right at low ones; and Ambience reads
    its taps early and has no tail to speak of at all. What it is good for is
    the thing a player wants from a number on a page - which way the knob
    goes and roughly how far.  */
/*  IT ANSWERS FOR THE PENDING PROGRAM, and that is not a nicety.
 *
 *  rev_set_prog() does not switch the program: it parks it in rvpend and the
 *  render takes it a few milliseconds later, after a fade, so that a change
 *  cannot click. Reading PROG here answers for the program being LEFT - and
 *  when that is Off, it answers 0.0 s.
 *
 *  AND IT WOULD STAY ON THE SCREEN, which is the worse half. The panel draws
 *  the page ONCE when the key is pressed and nothing asks for another redraw
 *  when the fade completes, so picking Hall from Off would leave "DECAY 0.0s"
 *  showing until the player happened to touch something else.
 *
 *  THE GEOMETRY HAS TO FOLLOW TOO. rvm1..rvo4 are the lines of the program
 *  that is RUNNING, so taking the pending program's decay coefficient with
 *  the running program's loop length would be a different wrong answer. The
 *  lengths are worked out here the way rev_geom() works them out, from that
 *  program's own room scale.
 *
 *  rev_set_predelay() above uses the same (rvpend >= 0) idiom for the same
 *  reason: anything the page READS about the program has to read the pending
 *  one.  */
gbreal rev_decay_s(void)
{
	gbreal dec, loop, sc;
	int p = (rvpend >= 0) ? rvpend : PROG;
	int i, n;
	/*  AND ECHO HAS NO TANK, so there is no loop of eight
	    lines to work an RT60 out of. The page reads rev_decay_reps() there
	    instead - a count of repeats - and this answers 0 so that a caller
	    which forgot would show 0.0 s rather than a number made out of the
	    wrong geometry.  */
	if (p == REV_OFF || p == REV_ECHO) { return GBK(0.0); }
	dec = RVP[p].dec + RVP[p].decspan * (K_DEC - GBK(0.5)) * GBK(2.0);
	if (dec < GBK(0.0001)) { return GBK(0.0); }
	if (dec > GBK(0.9995)) { dec = GBK(0.9995); }
	/*  the eight loop lines - RV_LEN[4..11] - at THIS program's scale, the
	    same sum rev_geom() makes out of n[4..11]  */
	sc = rvsc * RVP[p].room;
	loop = GBK(0.0);
	for (i = 4; i < 12; i++) {
		n = (int)(RV_LEN[i] * sc);
		if (n < 1) { n = 1; }
		loop += (gbreal)n;
	}
	if (loop < GBK(1.0) || RHZ < GBK(1.0)) { return GBK(0.0); }
	/*  P_LN1000 is ln(1000); gb_pool.c has one of its own and this file has
	    no includes, so the number is written here.  */
	return (GBK(6.907755278982137) / (GBK(-2.0) * log(dec)))
	       * loop / RHZ;
}

/* ---- the geometry, rebuilt only when the program moves ----------------- */
static void rev_geom(void)
{
	gbreal sc = rvsc * RVP[PROG].room;
	int n[12], t[14], i;
	for (i = 0; i < 12; i++) {
		n[i] = (int)(RV_LEN[i] * sc);
		if (n[i] < 1) { n[i] = 1; }
	}
	for (i = 0; i < 14; i++) {
		t[i] = (int)(RV_TAP[i] * sc);
		if (t[i] < 1) { t[i] = 1; }
		/*  AMBIENCE READS ITS TAPS EARLY - the study's own recommendation for
		    making it a program rather than a preset of Room. A third of the
		    way along each line is dense early reflection and no tail.  */
		if (RVP[PROG].early) { t[i] = t[i] / 3 + 1; }
	}
	rvn1 = n[0];  rvn2 = n[1];  rvn3 = n[2];  rvn4 = n[3];
	rvm1 = n[4];  rvm2 = n[5];  rvm3 = n[6];  rvm4 = n[7];
	rvo1 = n[8];  rvo2 = n[9];  rvo3 = n[10]; rvo4 = n[11];
	rvtl1 = t[0]; rvtl2 = t[1]; rvtl3 = t[2]; rvtl4 = t[3];
	rvtl5 = t[4]; rvtl6 = t[5]; rvtl7 = t[6];
	rvtr1 = t[7]; rvtr2 = t[8]; rvtr3 = t[9]; rvtr4 = t[10];
	rvtr5 = t[11]; rvtr6 = t[12]; rvtr7 = t[13];
	/*  every tap and every length is clamped to the buffer it reads, so a
	    program can never read outside its own block however the scale is
	    tuned by ear later  */
#define CLAMP(v, n) do { if ((v) >= (n)) { (v) = (n) - 1; } } while (0)
	CLAMP(rvn1, RVD1); CLAMP(rvn2, RVD2); CLAMP(rvn3, RVD3); CLAMP(rvn4, RVD4);
	CLAMP(rvm1, RVL1); CLAMP(rvm2, RVL2); CLAMP(rvm3, RVL3); CLAMP(rvm4, RVL4);
	CLAMP(rvo1, RVR1); CLAMP(rvo2, RVR2); CLAMP(rvo3, RVR3); CLAMP(rvo4, RVR4);
	CLAMP(rvtl1, RVR2); CLAMP(rvtl2, RVR2); CLAMP(rvtl3, RVR3);
	CLAMP(rvtl4, RVR4); CLAMP(rvtl5, RVL2); CLAMP(rvtl6, RVL3);
	CLAMP(rvtl7, RVL4);
	CLAMP(rvtr1, RVL2); CLAMP(rvtr2, RVL2); CLAMP(rvtr3, RVL3);
	CLAMP(rvtr4, RVL4); CLAMP(rvtr5, RVR2); CLAMP(rvtr6, RVR3);
	CLAMP(rvtr7, RVR4);
#undef CLAMP
}

/*  CLEARED BY HAND and not with memset, so this file needs no header at all -
    see the note at the top. It runs once a program change, never per sample.  */
static void rvzero(float *b, int n) { int i; for (i = 0; i < n; i++) { b[i] = 0.0f; } }

static void rev_clear(void)
{
	rvzero(rvd1, RVD1); rvzero(rvd2, RVD2);
	rvzero(rvd3, RVD3); rvzero(rvd4, RVD4);
	rvzero(rvl1, RVL1); rvzero(rvl2, RVL2);
	rvzero(rvl3, RVL3); rvzero(rvl4, RVL4);
	rvzero(rvr1, RVR1); rvzero(rvr2, RVR2);
	rvzero(rvr3, RVR3); rvzero(rvr4, RVR4);
	rvzero(rvpd, RV_PDN);
	rvp1 = rvp2 = rvp3 = rvp4 = 0;
	rvq1 = rvq2 = rvq3 = rvq4 = 0;
	rvs1 = rvs2 = rvs3 = rvs4 = 0;
	rvbw = rvdl = rvdr = GBK(0.0);
	rvwl = rvwr = rvwl0 = rvwr0 = GBK(0.0);
	rvpdw = 0;
	rvrl = rvrr = GBK(0.0);
	rvrun = GBK(0.0);
}

void rev_init(gbreal sr)
{
	RSR = sr > GBK(8000.0) ? sr : GBK(44100.0);
	RHZ = RSR * GBK(0.5);
	rvsc = RHZ / GBK(29761.0);
	PROG = REV_OFF;
	K_MIX = GBK(0.0); K_MIXD = GBK(1.0); K_DEC = GBK(0.5);
	K_PRE = GBK(0.0); K_TONE = GBK(0.83); rev_tone_calc();
	rvfade = GBK(1.0);
	rvfstep = GBK(1.0) / (RV_FADE_MS * GBK(0.001) * RSR);
	rvpend = -1;
	rvphase = 0;
	rvpdn = 0;
	rev_clear();
	rev_geom();
}

/*  A PROGRAM CHANGE DOES NOT HAPPEN HERE. It is parked, the wet fades out
    over 15 ms, and rev_run() does the swap while the output is silent. The
    switch is instant to the player because the duck is shorter than a note's
    attack.  */
void rev_set_prog(int p)
{
	if (p < 0 || p >= REV_NPROG) { return; }
	if (p == PROG && rvpend < 0) { return; }
	rvpend = p;
}

void rev_set_mix(gbreal x)
{
	gbreal m = x < 0 ? 0 : (x > 1 ? 1 : x), th;
	/*  THE ENDS ARE WRITTEN OUT rather than left to the library. cos and sin
	    of a quarter turn are 1 and 0 in arithmetic and need not be in
	    floating point, and a dry gain of 1e-8 instead of 0 would leave a
	    whisper of dry at MIX 100 - which is the whole fault being fixed.  */
	if (m <= GBK(0.0)) { K_MIX = GBK(0.0); K_MIXD = GBK(1.0); return; }
	if (m >= GBK(1.0)) { K_MIX = GBK(1.0); K_MIXD = GBK(0.0); return; }
	th = m * (gbreal)(M_PI * 0.5);
	K_MIX = (gbreal)sin(th);
	K_MIXD = (gbreal)cos(th);
}
void rev_set_decay(gbreal x) { K_DEC = x < 0 ? 0 : (x > 1 ? 1 : x); }
void rev_set_tone(gbreal x)
{
	K_TONE = x < 0 ? 0 : (x > 1 ? 1 : x);
	rev_tone_calc();
}

/*  PREDELAY moves the read head of a line that is already written, so on the
    tank programs it needs no rebuild and no fade. ON REVERSE IT IS THE WINDOW
    LENGTH, which is geometry - so there, and only there, it takes the fade.  */
void rev_set_predelay(gbreal x)
{
	/*  WHICH PROGRAM THIS IS ABOUT is the PENDING one if there is one, and
	    the current one otherwise. Reading PROG alone threw away a program
	    change that had been parked a moment earlier and not yet taken by the
	    fade - which is exactly what a render script does when it sets the
	    program and the knobs in one line.  */
	gbreal v = x < 0 ? 0 : (x > 1 ? 1 : x);
	int p = (rvpend >= 0) ? rvpend : PROG;
	if (v == K_PRE) { return; }
	K_PRE = v;
	/*  THE LENGTH IS WORKED OUT FOR THE PROGRAM THIS IS ABOUT, which is why
	    `p` is read: Echo's knob is an echo time running to a second, and
	    every other program's is a predelay running to 200 ms, so the same
	    dial position is a different number of samples per program.  */
	rvpdn = (int)(rev_pd_ms_at(p) * GBK(0.001) * RHZ);
	if (rvpdn >= RV_PDN) { rvpdn = RV_PDN - 1; }
}

int rev_running(void)
{
	return (PROG != REV_OFF || rvpend > 0 || rvrun > 0) ? 1 : 0;
}

/*  THE DRY GAIN, AND IT FOLLOWS THE PROGRAM FADE. This is a trap the
    crossfade walks straight into if the gain is the knob's alone.
    THE CASE: MIX at 100, so the dry gain is 0, and the player turns the FX
    program Off. The wet walks to silence over the switch fade while the dry
    is still multiplied by 0 - the instrument goes quiet - and then
    rev_running() turns false and the dry SNAPS back to full. Fifteen
    milliseconds of nothing and then a jump.
    So the dry is interpolated by the very factor the wet is scaled by:
    rvfade while the reverb is sounding, and 0 in exactly the case rev_run()
    returns silence without reading it. Then the dry fades IN as the wet
    fades out, and at the moment rev_running() goes false the gain is already
    1 - the two paths meet rather than jump.
    Read AFTER rev_run(), which is where rvfade is stepped.  */
gbreal rev_dry_gain(void)
{
	gbreal pres = (PROG == REV_OFF && rvrun <= GBK(0.0))
	              ? GBK(0.0) : rvfade;
	return GBK(1.0) + pres * (K_MIXD - GBK(1.0));
}

/* ---- one clocked sample of the tank ------------------------------------ */
static void tank(gbreal in)
{
	gbreal dec, damp, x, y, v, z, lout, rout, wla, wra;
	int ri;

	/*  TONE INVERTS, because higher must be brighter. `damp` is a SMOOTHING
	    amount: the one-poles below run (z - rvdl) * (1 - damp), so a bigger
	    damp is a slower filter and a darker tail. The knob therefore goes in
	    as (1 - TONE); passed straight through, turning TONE up makes the
	    reverb duller.  */
	damp = RV_TONE_D;   /* worked out when the knob moved, not per sample */
	dec = RVP[PROG].dec + RVP[PROG].decspan * (K_DEC - GBK(0.5)) * GBK(2.0);
	if (dec < GBK(0.0)) { dec = GBK(0.0); }
	if (dec > GBK(0.9995)) { dec = GBK(0.9995); }

	rvbw = rvbw + (in - rvbw) * RV_BW;
	x = rvbw;

	/*  the two input diffusers, then two more  */
#define DIFF(buf, head, len, n, k) do {                                     \
		ri = (head) - (n); if (ri < 0) { ri += (len); }                       \
		z = (gbreal)(buf)[ri];                                                \
		v = x + (k) * z;                                                      \
		x = z - (k) * v;                                                      \
		(buf)[(head)] = (float)v;                                             \
		(head) += 1; if ((head) >= (len)) { (head) = 0; }                     \
	} while (0)
	DIFF(rvd1, rvp1, RVD1, rvn1, RV_ID1);
	DIFF(rvd2, rvp2, RVD2, rvn2, RV_ID1);
	DIFF(rvd3, rvp3, RVD3, rvn3, RV_ID2);
	DIFF(rvd4, rvp4, RVD4, rvn4, RV_ID2);
#undef DIFF

	/*  the cross-feeds, read before anything is written this sample: the two
	    long delays at the end of each half are what break the loop  */
	ri = rvs4 - rvo4; if (ri < 0) { ri += RVR4; }
	rout = (gbreal)rvr4[ri];
	ri = rvq4 - rvm4; if (ri < 0) { ri += RVL4; }
	lout = (gbreal)rvl4[ri];

	/*  the left half  */
	y = x + dec * rout;
	ri = rvq1 - rvm1; if (ri < 0) { ri += RVL1; }
	z = (gbreal)rvl1[ri];
	v = y + RV_DD1 * z;
	y = z - RV_DD1 * v;
	rvl1[rvq1] = (float)v;
	rvq1 += 1; if (rvq1 >= RVL1) { rvq1 = 0; }
	ri = rvq2 - rvm2; if (ri < 0) { ri += RVL2; }
	z = (gbreal)rvl2[ri];
	rvl2[rvq2] = (float)y;
	rvq2 += 1; if (rvq2 >= RVL2) { rvq2 = 0; }
	rvdl = rvdl + (z - rvdl) * (GBK(1.0) - damp);
	y = rvdl * dec;
	ri = rvq3 - rvm3; if (ri < 0) { ri += RVL3; }
	z = (gbreal)rvl3[ri];
	v = y + RV_DD2 * z;
	y = z - RV_DD2 * v;
	rvl3[rvq3] = (float)v;
	rvq3 += 1; if (rvq3 >= RVL3) { rvq3 = 0; }
	rvl4[rvq4] = (float)y;
	rvq4 += 1; if (rvq4 >= RVL4) { rvq4 = 0; }

	/*  the right half  */
	y = x + dec * lout;
	ri = rvs1 - rvo1; if (ri < 0) { ri += RVR1; }
	z = (gbreal)rvr1[ri];
	v = y + RV_DD1 * z;
	y = z - RV_DD1 * v;
	rvr1[rvs1] = (float)v;
	rvs1 += 1; if (rvs1 >= RVR1) { rvs1 = 0; }
	ri = rvs2 - rvo2; if (ri < 0) { ri += RVR2; }
	z = (gbreal)rvr2[ri];
	rvr2[rvs2] = (float)y;
	rvs2 += 1; if (rvs2 >= RVR2) { rvs2 = 0; }
	rvdr = rvdr + (z - rvdr) * (GBK(1.0) - damp);
	y = rvdr * dec;
	ri = rvs3 - rvo3; if (ri < 0) { ri += RVR3; }
	z = (gbreal)rvr3[ri];
	v = y + RV_DD2 * z;
	y = z - RV_DD2 * v;
	rvr3[rvs3] = (float)v;
	rvs3 += 1; if (rvs3 >= RVR3) { rvs3 = 0; }
	rvr4[rvs4] = (float)y;
	rvs4 += 1; if (rvs4 >= RVR4) { rvs4 = 0; }

	/*  the fourteen output taps. Each channel reads four places in the OTHER
	    half and three in its own, with Dattorro's signs, which is what makes
	    one mono tank come out as two decorrelated channels.  */
	/*  ONE TAP A STATEMENT, and not a macro inside an expression. Written as
	    a comma-operator macro the fourteen taps all assign to the same `ri`
	    inside one expression, which is undefined behaviour - the compiler
	    said so and it was right.  */
#define TAP(dst, buf, head, len, off) do {                                  \
		ri = (head) - (off); if (ri < 0) { ri += (len); }                     \
		(dst) = (gbreal)(buf)[ri];                                            \
	} while (0)
	wla = wra = GBK(0.0);
	TAP(z, rvr2, rvs2, RVR2, rvtl1); wla += z;
	TAP(z, rvr2, rvs2, RVR2, rvtl2); wla += z;
	TAP(z, rvr3, rvs3, RVR3, rvtl3); wla -= z;
	TAP(z, rvr4, rvs4, RVR4, rvtl4); wla += z;
	TAP(z, rvl2, rvq2, RVL2, rvtl5); wla -= z;
	TAP(z, rvl3, rvq3, RVL3, rvtl6); wla -= z;
	TAP(z, rvl4, rvq4, RVL4, rvtl7); wla -= z;
	TAP(z, rvl2, rvq2, RVL2, rvtr1); wra += z;
	TAP(z, rvl2, rvq2, RVL2, rvtr2); wra += z;
	TAP(z, rvl3, rvq3, RVL3, rvtr3); wra -= z;
	TAP(z, rvl4, rvq4, RVL4, rvtr4); wra += z;
	TAP(z, rvr2, rvs2, RVR2, rvtr5); wra -= z;
	TAP(z, rvr3, rvs3, RVR3, rvtr6); wra -= z;
	TAP(z, rvr4, rvs4, RVR4, rvtr7); wra -= z;
#undef TAP
	/*  AND TONE, ON THE RETURN. rvrl and rvrr are the one-poles' state.

	    IT IS HERE AND NOT AT THE INPUT, and Ambience is the reason. It is
	    the one program with `early` set: it reads the output taps before the
	    tank has gone round, so the in-tank damping barely reaches it.
	    Measured with the tank alone sweeping, Room moved 4.8 dB, Plate 11.4
	    and Hall 9.9 - and AMBIENCE 0.6, which is nothing. An input filter
	    takes it to 1.5 and no further, because the early taps are early. On
	    the RETURN every program is treated alike, so the knob is obvious on
	    all of them.

	    Shallower than the tank's sweep, because the two compound: the tank's
	    one-pole runs every time round and this one runs once.  */
	rvrl = rvrl + (wla * RV_OUT - rvrl) * RV_TONE_IN;
	rvrr = rvrr + (wra * RV_OUT - rvrr) * RV_TONE_IN;
	rvwl = rvrl;
	rvwr = rvrr;

}


/*  ---- ECHO, OUT OF THE PREDELAY LINE -----------------------------------
 *
 *  It is built from the predelay line and what the reverb already has, rather
 *  than a second delay implementation.
 *
 *  So this is that line, read and then written back with the read mixed in,
 *  and the one thing that is added is a single one-pole on the FEEDBACK
 *  PATH. There is no new buffer, no new delay, and no new filter: the
 *  coefficient is the tank's own damping coefficient, worked out by
 *  rev_tone_calc() when the knob moves.
 *
 *  THE FILTER IS IN THE LOOP AND NOT ON THE OUTPUT, which is what makes each
 *  repeat duller than the last. On the output ALONE it
 *  would make every repeat equally dull - a tone control. In the loop it
 *  compounds: the first repeat passes through it once, the second twice, the
 *  tenth ten times, so the train darkens as it dies the way a real one does.
 *
 *  AND THE OUTPUT TAP IS TAKEN AFTER THE FILTER, not before it. Before it,
 *  the first repeat is as bright as what went in - which sounds like a
 *  feature and measures as TONE moving the first repeat by 0.0 dB at every
 *  decay setting. See echo_tick(): the first repeat has one pole, the second
 *  two, and the compounding above is intact.
 *
 *  AND THE REPEATS ARE CENTRED. The reverb is a mono send into a stereo
 *  return and the tank's fourteen taps are what make it stereo; an echo has
 *  no tank, so both channels get the same tap. A ping-pong wants either a
 *  second line or a read at half the echo time - the first is the delay
 *  implementation this program exists to avoid, and the second puts a repeat
 *  at half the time the screen says - so Echo is centred, and a stereo echo
 *  needs a control of its own rather than cleverness here.
 */
static void echo_tick(gbreal in)
{
	gbreal dec, tap;
	int r;
	dec = RVP[PROG].dec + RVP[PROG].decspan * (K_DEC - GBK(0.5)) * GBK(2.0);
	if (dec < GBK(0.0)) { dec = GBK(0.0); }
	if (dec > GBK(0.9995)) { dec = GBK(0.9995); }
	r = rvpdw - rvpdn;
	if (r < 0) { r += RV_PDN; }
	tap = (gbreal)rvpd[r];
	/*  rvbw is the input bandwidth one-pole's state and the tank is not
	    running, so it is free: Echo borrows it rather than costing the pool
	    a variable of its own. (GBK(1.0) - RV_TONE_D) is
	    the one-pole's own coefficient `a`, which rev_tone_calc() has
	    already worked out from the dial.  */
	rvbw = rvbw + (tap - rvbw) * (GBK(1.0) - RV_TONE_D);
	rvpd[rvpdw] = (float)(in + dec * rvbw);
	rvpdw += 1; if (rvpdw >= RV_PDN) { rvpdw = 0; }
	/*  ---- THE OUTPUT IS THE FILTERED TAP.
	 *
	 *  Taking the output tap BEFORE the one-pole, so that the first repeat
	 *  is as bright as what went in, makes TONE do nothing audible on Echo.
	 *  MEASURED, one strike, fully wet, one window per repeat:
	 *
	 *      repeat 1   0.0 dB at DECAY 0.10 AND at DECAY 0.90
	 *      repeat 2   13.2 dB and 4.7
	 *      repeat 3    8.9 dB and 14.6
	 *
	 *  Zero on the first repeat at every decay. On a short echo - two or
	 *  three repeats, which is most of what the knob is used for - almost
	 *  nothing the knob does is audible, and the 11.9 dB a tail-window
	 *  measurement reports is a dozen repeats of compounding that the
	 *  player never hears. That is how a measurement can agree with a knob
	 *  nobody can hear.
	 *
	 *  SO THE OUTPUT IS rvbw AND NOT tap. The first repeat passes the filter
	 *  once, the second twice, the tenth ten times - the compounding that
	 *  made the train darken as it dies is untouched, it just starts one
	 *  repeat earlier. Higher TONE is still brighter: the coefficient is `a`,
	 *  rising with the dial, and at 1.0 it is 0.9995 and nearly transparent.
	 *
	 *  WHAT IT COSTS: at the default TONE of 0.83 the first repeat is a
	 *  one-pole at about 3 kHz rather than untouched, so Echo is very
	 *  slightly darker out of the box than an unfiltered first repeat would
	 *  be. That is the price of the knob doing anything at all.  */
	rvwl = rvbw;
	rvwr = rvbw;
}

void rev_run(gbreal in, gbreal *wl, gbreal *wr)
{
	gbreal pin;

	/*  THE SWITCH FADE. While a change is pending the wet walks to zero; at
	    zero the block is cleared, the geometry rebuilt and the walk reversed.
	    Nothing per sample but one add and one compare.  */
	if (rvpend >= 0) {
		rvfade -= rvfstep;
		if (rvfade <= GBK(0.0)) {
			rvfade = GBK(0.0);
			PROG = rvpend;
			rvpend = -1;
			rev_clear();
			rev_geom();
			/*  through the same function, because the
			    SAME dial means 200 ms on a tank program and a second on
			    Echo - so a switch between the two has to recompute the
			    line's length or the first program's milliseconds would
			    go on sounding under the second one's name.  */
			rvpdn = (int)(rev_pd_ms_at(PROG) * GBK(0.001) * RHZ);
			if (rvpdn >= RV_PDN) { rvpdn = RV_PDN - 1; }
		}
	} else if (rvfade < GBK(1.0)) {
		rvfade += rvfstep;
		if (rvfade > GBK(1.0)) { rvfade = GBK(1.0); }
	}

	if (PROG == REV_OFF && rvrun <= 0) {
		/*  OFF IS SKIPPED WHOLE - not a multiply by zero. This is what lets
		    the overtone cap stay at 80 with the reverb off.  */
		*wl = *wr = GBK(0.0);
		return;
	}

	if (in != GBK(0.0)) { rvrun = RV_TAILS * RSR; }
	if (rvrun > 0) { rvrun -= GBK(1.0); }

	/*  ECHO IS THE LINE ITSELF and not a predelay in front
	    of a tank, so it takes the whole of the clocked half and the tank is
	    not run at all. It is the first program that is not the tank, which
	    is why this is a branch here rather than a flag in RVP.  */
	if (PROG == REV_ECHO) {
		if (rvphase == 0) {
			rvwl0 = rvwl;
			rvwr0 = rvwr;
			echo_tick(in);
			*wl = rvwl0 * rvfade;
			*wr = rvwr0 * rvfade;
			rvphase = 1;
		} else {
			*wl = (rvwl0 + rvwl) * GBK(0.5) * rvfade;
			*wr = (rvwr0 + rvwr) * GBK(0.5) * rvfade;
			rvphase = 0;
		}
		return;
	}

	/*  PREDELAY, at the tank's own clock. One write, one read and a wrap.  */
	pin = in;
	if (rvpdn > 0) {
		int r = rvpdw - rvpdn;
		if (r < 0) { r += RV_PDN; }
		pin = (gbreal)rvpd[r];
	}

	/*  HALF RATE: the machine is clocked every other output sample and the
	    return is WALKED TO in between rather than held, because a held value
	    is a staircase at 22 kHz and a walk is not.  */
	if (rvphase == 0) {
		rvwl0 = rvwl;
		rvwr0 = rvwr;
		if (rvpdn > 0) {
			rvpd[rvpdw] = (float)in;
			rvpdw += 1; if (rvpdw >= RV_PDN) { rvpdw = 0; }
		}
		/*  ONE MACHINE. There is no second renderer here and no gate inside
		    the tank: every tank program the instrument has is this tank at a
		    different room scale.  */
		tank(pin);
		*wl = rvwl0 * rvfade;
		*wr = rvwr0 * rvfade;
		rvphase = 1;
	} else {
		/*  halfway between the last two clocked samples  */
		*wl = (rvwl0 + rvwl) * GBK(0.5) * rvfade;
		*wr = (rvwr0 + rvwr) * GBK(0.5) * rvfade;
		rvphase = 0;
	}
}
