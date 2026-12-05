/*  gb_real.h - one engine, two precisions.

    gb_ref.c is written in `gbreal`, not in `double`. On the Mac it builds as
    before, with gbreal = double and libm, and must stay bit-identical to the
    frozen reference in ref/gate-reference.sha256; the FM-1 builds the same
    file with GB_SINGLE, where gbreal = float. Both are the same engine:
    there is no second copy of the voice for the device.

    Three builds:
      (nothing)                gbreal = double, libm          the reference
      -DGB_SINGLE              gbreal = float,  libm's float  precision alone
      -DGB_SINGLE -DGB_FASTMATH gbreal = float, fm1-base's    the device

    Why the literals are wrapped. Every floating constant in gb_ref.c is
    written GBK(...). Without that, `x * 1.0` promotes a float x to double for
    the multiply, and on the AC791N a double is software-emulated: fm1-base's
    build refuses an image that links one (tools/build.py, "soft-double
    routines linked"). GBK casts the constant instead, which the compiler
    folds, so nothing is promoted and nothing is emitted.

    M_PI comes from math.h as a double, so GB_SINGLE replaces it.
*/
#pragma once

#ifndef GB_SINGLE

typedef double gbreal;
#define GBK(x) (x)

#else   /* ---------------------------------------------- single precision */

typedef float gbreal;
#define GBK(x) ((float)(x))

#undef M_PI
#define M_PI 3.14159265358979323846f

#ifdef GB_FASTMATH
/* fm1-base's single-precision maths, with no libm at all (include/fastmath.h).
   Each is used inside its stated range: tan() only on filter coefficients,
   where the argument stays under pi/2, and pow() only on positive bases. */
#include "fastmath.h"
#define sin(x)     fm_sinf(x)
#define cos(x)     fm_cosf(x)
#define tan(x)     fm_tanf(x)
#define tanh(x)    fm_tanhf(x)
#define exp(x)     fm_expf(x)
#define log(x)     fm_logf(x)
#define log10(x)   (fm_log2f(x) * 0.301029995663981f)
#define pow(x, y)  fm_powf((x), (y))
#define sqrt(x)    fm_sqrtf(x)
#define fabs(x)    fm_fabsf(x)
#define floor(x)   fm_floorf(x)
#define fmin(a, b) fm_minf((a), (b))
#else
/* the host's own float maths: isolates precision from the maths library */
#define sin(x)     sinf(x)
#define cos(x)     cosf(x)
#define tan(x)     tanf(x)
#define tanh(x)    tanhf(x)
#define exp(x)     expf(x)
#define log(x)     logf(x)
#define log10(x)   log10f(x)
#define pow(x, y)  powf((x), (y))
#define sqrt(x)    sqrtf(x)
#define fabs(x)    fabsf(x)
#define floor(x)   floorf(x)
#define fmin(a, b) fminf((a), (b))
#endif

#endif

/*  The sample rate. The Mac reference keeps 44100, which is what the Max
    patch and every rendered A/B so far have used. The FM-1's codec runs at
    24 MHz / 544 = 44117.647 Hz, so the firmware defines GB_SR to that: a
    whole instrument 0.69 cents sharp of the reference otherwise.  */
#ifndef GB_SR
#define GB_SR GBK(44100.0)
#endif
