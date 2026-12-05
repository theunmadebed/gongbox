#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
# Build Gongbox's firmware, or its host simulator, on fm1-base.
#
#   ./build.sh --host        app/build/host/GONGBOX_host   (cc; no toolchain, no Docker)
#   ./build.sh               app/build/GONGBOX.fwsc        (needs the JieLi toolchain and the AC79 SDK)
#
# THERE ARE TWO APPS IN THIS TREE, and the first argument picks one:
#
#   ./build.sh [app] ...     app/  - the full Max 1.15 voice: 46 voice slots, eight
#                            knobs, the gate filter, the voice models, the cost cap.
#                            This is what the purple unit runs today
#                            (README.md, fw-0.1-s10b-tone-8gongs) and it is the image
#                            to write back if a session goes wrong. The default, so
#                            that every command written down before the pool app
#                            existed still means what it said.
#   ./build.sh pool ...      pool/ - the small machine: the keys and four knobs on the
#                            pool engine (../ref/gb_pool.c), with a load reading.
#                            This is the instrument that ships.
#
# THE BUILD STAMP. Without one an image on a unit cannot say which build it is,
# so a pool image is NAMED at build time and the name is baked into it:
#
#   GB_NAME=0.10-p10-both-heard ./build.sh pool
#
# writes pool/build/gongbox-pool-0.10-p10-both-heard.fwsc as well as the plain
# gongbox-pool.fwsc, and the image itself carries that name and the git commit
# it was built from on its Load page and on its names line over USB. The hand
# copy that used to make the named file is gone, so the file name and the stamp
# cannot disagree. A tree with uncommitted changes gets a "+" after the commit.
# A RELEASE IS NAMED DIFFERENTLY:
#
#   GB_RELEASE=1.0 ./build.sh pool
#
# writes pool/build/gongbox-1.0.fwsc - no "pool-" in it, because the file is
# the thing somebody else flashes onto their own FM-1 and "gongbox-pool" reads
# like a part of the project rather than a version of the instrument - and
# stamps the image "Gongbox 1.0", which is what the Load page and the names
# line then say. Two strings from one number, so they cannot disagree.
# GB_NAME is still there and unchanged for the twenty-odd images a round goes
# through before one of them is worth a number.
#
# The name is limited to 20 characters because the names line over USB has that
# much room spare - pool/tests/pages.txt measures it.
#
# Each app has its own switches, its own staged copy of its engine and its own
# build/ directory, so one cannot overwrite the other.
#
# tools/pil_shim stands in for Pillow through CoreText (tools/ct_raster), so the device's
# faces build on this Mac with nothing installed. With the real Pillow on PYTHONPATH it is
# used instead; remove the export below for that.
set -e
cd "$(dirname "$0")"
APP=app
case "$1" in
app|pool) APP="$1"; shift ;;
esac
[ -x tools/ct_raster ] || cc -O2 -o tools/ct_raster tools/ct_raster.c \
    -framework CoreText -framework CoreGraphics -framework CoreFoundation
python3 -c 'import PIL' 2>/dev/null || PYTHONPATH="$PWD/tools/pil_shim${PYTHONPATH:+:$PYTHONPATH}"
export PYTHONPATH
mkdir -p "$APP/gen/ref"
#  The engine, staged where the toolchain can see it. ../ref/gb_ref.c is the one copy of
#  the voice and it sits a level above this tree, but the firmware build runs the JieLi
#  compiler in a container given firmware/ and nothing else, so app/gb_engine.c cannot
#  include it from there. These four are staged on every build - git-ignored with the
#  rest of app/gen, and read-only so an edit lands where it belongs, in ../ref.
#
#  ../ref IN THIS TREE, ./ref IN THE PUBLISHED ONE.
#
#  tools/make_public_repo.py assembles the public repository with firmware/'s contents at
#  its root, so a level above it is outside the repository altogether - and ref/ went in
#  beside pool/ instead. It did not go in at all once: the public repository
#  shipped pool/gen/ref/, which is these staged COPIES, and `./build.sh pool` in a fresh
#  clone stopped on `cp: ../ref/gb_pool.c: No such file or directory`. Both halves of
#  that were wrong - the generated copies were published and the source was not - and
#  the rule for the launch is that the public copy holds build inputs only.
REF=../ref
[ -d "$REF" ] || REF=ref
[ -d "$REF" ] || { echo "no engine source: looked in ../ref and ./ref" >&2; exit 2; }
if [ "$APP" = pool ]; then
    #  the pool engine, and the sequencer that sits above it
    STAGE="gb_pool.c gb_pool.h gb_voices.h gb_rev.c gb_rev.h gb_real.h gb_scatter.h gb_seq.c gb_seq.h gb_hock.c gb_hock.h gb_divisions.h"
else
    STAGE="gb_ref.c gb_real.h gb_divisions.h gb_scatter.h"
fi
for f in $STAGE; do
    rm -f "$APP/gen/ref/$f"
    cp "$REF/$f" "$APP/gen/ref/$f"
    chmod a-w "$APP/gen/ref/$f"
done
#  The build-time switches, as a generated header (app/gen is on the include path).
#  Four of them, each with the shipping default here so a plain ./build.sh needs none:
#
#    GB_MEASURE=1   the measuring image: a mode that is
#                   switched on at build time and hidden in normal use, so at 0 none of
#                   it is compiled and the shipping image carries no trace of it.
#    GB_MAXRING=n   how many gongs may ring at once (0 would be no cap).
#    GB_WLEN=n      points in a cycle of wavetable. The engine takes it as WLEN
#                   (app/gb_engine.c); the ladder measured 1024, 256, 64 and 32.
#    GB_PARTIALS=n  how many partials a gong starts with, 4 or 8.
#    GB_INTPHASE=n  1 (the default) runs the partial loop on a 32-bit phase instead of
#                   a float one: the wrap is the register overflowing, the table index is
#                   a shift and the fraction a mask. It is within
#                   1 LSB of the float engine and NOT bit-identical with it, and a gen~
#                   codebox has no bitwise operators, so the Max layer cannot follow -
#                   which is why the engine defaults it off and only the firmware asks.
#    GB_CEILING=n   the cost cap's ceiling, as a percentage of ONE audio block (85 by
#                   default; 0 is no cost cap). the cap spends a
#                   budget rather than counting gongs, because six Sine gongs at four
#                   partials is 57 % of a block and six Two-sine at eight is 130 %. The
#                   black key on the GLOBAL page turns it on and off at this value, so
#                   it can be A/B'd on the unit; the backstop under it is not switchable.
#
#  So the measuring image is
#    GB_MEASURE=1 GB_MAXRING=6 GB_WLEN=64 GB_PARTIALS=4 ./build.sh
if [ "$APP" = pool ]; then
    #  The pool's three switches, and they are three because everything else
    #  about the small machine is decided:
    #
    #    GB_COST=n    THE BUDGET, in plain-partial units, and a two-tone
    #                 overtone (Two-sine, One rate) spent TWO of them -
    #                 though the two-tone waves are gone
    #                 and every partial costs one now.
    #
    #                 SEVENTY-SIX. The old 80 came off a
    #                 reading of 28.2 us a unit. Measured properly - on
    #                 windows with NO STRIKE in them, which is what the
    #                 repair to --costunit made possible - a ringing
    #                 partial is 36.979 us and the floor is 72.1, so eighty of
    #                 them are 3030 us of a 2902 us block, or 3219 with Hall:
    #                 110.9 %, which is the 111 % heard on the unit. 76 fits.
    #
    #                 SEVENTY-FOUR, and it is the approved figure.
    #                 The 76 above came off windows with NO STRIKE in them,
    #                 and the busy case has strikes, the sequencer, both
    #                 hockets and the panel frame in it as well: measured on
    #                 0.25, Celesta with the REVERB OFF was 2,891 us of 2,902
    #                 - 99.6 % - with two blocks missed, and it was not even
    #                 at the cap (COST 71 of 76). Two units is 70 us, which
    #                 puts it at 97.2 %.
    #
    #                 THE DEFAULT IS WRITTEN TWICE - here and in
    #                 ref/gb_pool.h's #ifndef, which is what the Mac-side
    #                 checks compile against because they never see the
    #                 generated header. I changed gb_pool.h first and the
    #                 simulator went on reporting COST 0/76, because THIS is
    #                 the one the firmware gets. tools/pool_budget.py reads
    #                 both numbers and fails if they differ, so the next
    #                 round cannot repeat it.
    #    GB_POOL_N=n  the SLOTS in the array. It wants to be at least GB_COST,
    #                 because the cheapest partial costs one unit and so
    #                 GB_COST units can fill GB_COST slots; more than that is
    #                 only wasted RAM.
    #    GB_WLOG2=n   points in a cycle of wavetable, as a power of two: 10 is
    #                 1024, which is cache-sized on this chip. The Mac's
    #                 reference uses 12.
    #    GB_NAME      the image's own name, baked in - see the note at the top.
    #    GB_RELEASE   a RELEASE, which is named differently on purpose - see
    #                 the note under THE BUILD STAMP at the top of this file.
    if [ -n "${GB_RELEASE:-}" ]; then
        if [ -n "${GB_NAME:-}" ]; then
            echo "GB_RELEASE and GB_NAME are two names for one image; pass one" >&2
            exit 2
        fi
        case "$GB_RELEASE" in
        *[!A-Za-z0-9.]*) echo "GB_RELEASE: letters, digits and . only" >&2; exit 2 ;;
        esac
        #  A RELEASE NOW GETS A RELEASE PACKAGE IDENTITY TOO, and that
        #  is the whole reason the web installer can take it.
        #
        #  Two different things are called a release in this tree and for a
        #  while only one was wired. GB_RELEASE named the file and baked
        #  the stamp "Gongbox 1.1" into the image. The PACKAGE IDENTITY - the
        #  twenty marker bytes the FM-1 reports and the installer checks what it
        #  wrote against - is base/tools/build.py's, set by --release: id_prefix
        #  plus two digits each of major, minor and patch, so 1.1 is FM-1_19010100,
        #  and APP_VERSION becomes "1.1" instead of "DEV". Without it the identity
        #  stays the dev FM-1_1900 and base/tools/make_site.py refuses the package
        #  outright ("make a release build"). So every release before this one was
        #  stamped like a release and identified like a dev build, which nothing on
        #  this Mac noticed because nothing on this Mac reads the identity.
        #
        #  The form is build.py's and is narrower than GB_RELEASE's own: up to two
        #  digits each, no letters. A release that goes on the public page has a
        #  plain number, so this is the right place to insist on it.
        if ! printf '%s' "$GB_RELEASE" \
             | grep -Eq '^[0-9]{1,2}\.[0-9]{1,2}(\.[0-9]{1,2})?$'; then
            echo "GB_RELEASE=$GB_RELEASE: a release is X.Y or X.Y.Z, up to two digits each" >&2
            exit 2
        fi
        GB_NAME="Gongbox $GB_RELEASE"
        GB_FILE="pool/build/gongbox-$GB_RELEASE.fwsc"
    else
        GB_NAME="${GB_NAME:-unnamed}"
        GB_FILE="pool/build/gongbox-pool-$GB_NAME.fwsc"
        case "$GB_NAME" in
        *[!A-Za-z0-9._-]*) echo "GB_NAME: letters, digits, . _ - only" >&2; exit 2 ;;
        esac
    fi
    if [ "${#GB_NAME}" -gt 20 ]; then
        echo "the build name is ${#GB_NAME} characters; 20 is the room the names line has" >&2
        exit 2
    fi
    export GB_FILE
    GB_COMMIT="$(git rev-parse --short=7 HEAD 2>/dev/null || echo nogit)"
    git diff --quiet HEAD 2>/dev/null || GB_COMMIT="$GB_COMMIT+"
    printf '/* generated by build.sh - see the printf there for the switches and defaults */\n#pragma once\n#define GB_POOL_N %d\n#define GB_COST %d\n#define GB_WLOG2 %d\n#define GB_BUILD_NAME "%s"\n#define GB_BUILD_COMMIT "%s"\n' \
        "$(( ${GB_POOL_N:-80} ))" "$(( ${GB_COST:-74} ))" "$(( ${GB_WLOG2:-10} ))" \
        "$GB_NAME" "$GB_COMMIT" \
        > pool/gen/gb_build.h
else
printf '/* generated by build.sh - see the printf there for the switches and defaults */\n#pragma once\n#define GB_MEASURE %d\n#define GB_MAXRING %d\n#define GB_WLEN %d\n#define GB_PARTIALS0 %d\n#define GB_CEILING %d\n#define GB_INT_PHASE %d\n' \
    "$([ "${GB_MEASURE:-0}" = 1 ] && echo 1 || echo 0)" \
    "$(( ${GB_MAXRING:-8} ))" "$(( ${GB_WLEN:-1024} ))" "$(( ${GB_PARTIALS:-8} ))" \
    "$(( ${GB_CEILING:-85} ))" "$(( ${GB_INTPHASE:-1} ))" \
    > app/gen/gb_build.h
fi

#  The device's faces are Gongbox's own set, not one of fm1-base's two. The build always
#  regenerates its own felucca_font.h into app/build/gen, so ours goes in app/, which the
#  build puts ahead of it on the include path - the platform is not touched for it.
python3 tools/gen_font_set.py archivo70 "$APP/felucca_font.h"
python3 tools/gen_bigdigits.py "$APP/gen/gb_bigfont.h" 60 "Archivo.ttf@wght=700,wdth=70"
#  Was this a real image build or the host simulator? The named copy below is
#  only ever made from an image this run produced - a --host run leaves the
#  last image on disk untouched, and copying THAT under a new name is exactly
#  the mislabelling the stamp exists to prevent. (It has happened once, within
#  a minute of this being written.)
GB_IMAGE=1
for arg in "$@"; do
    case "$arg" in --host|--web) GB_IMAGE=0 ;; esac
done

#  --release goes down to build.py for the identity (see the long
#  note in the GB_RELEASE block above). set -- keeps it quoted; it is added only
#  for the pool app, which is the only one that is ever released.
#
#  AND IT IS OPT-IN, DEFAULTING TO THE DEV IDENTITY.
#
#  Naming a file, stamping an image and choosing a PACKAGE IDENTITY are three
#  things, and the third was once wired to the first. The identity is twenty
#  marker bytes the FM-1 reports; with --release it becomes id_prefix plus six
#  digits (1.2 -> FM-1_19010200) where every Gongbox image before it, and every
#  unit that has ever run one, has been FM-1_1900.
#
#  WHY IT DEFAULTS TO dev. Nothing on this Mac refuses the longer identity -
#  fm1_install.py and fm1ota.js both parse [^_]+_\d+ with no length limit, both
#  compare only the part before the underscore before writing, and both compare
#  the whole string afterwards against the PACKAGE's own, which the newly
#  written firmware reports. But the FM-1 ALSO checks the package itself,
#  inside the running firmware, before it starts its loader - and that code is
#  the vendor's and is not in this tree. The identity has changed on a unit
#  exactly once, from M-VAVE's to ours, and that write went through arm(),
#  which this one would not. So it is unproven on hardware, and an unproven
#  change to the bytes the updater matches on is not one to carry into a write
#  somebody makes in person.
#
#  WHO NEEDS release: base/tools/make_site.py, which refuses a package with a
#  dev identity because the web installer would tell its visitor the install
#  failed. It says so in as many words, so a site build that needs this finds
#  out at once rather than shipping something broken:
#
#      GB_IDENTITY=release GB_RELEASE=1.2 ./build.sh pool
#
#  Put the default back to release once a unit has been written with one and
#  come back.
if [ -n "${GB_RELEASE:-}" ] && [ "$APP" = pool ] && [ "$GB_IDENTITY" = release ]; then
    set -- --release "$GB_RELEASE" "$@"
fi

python3 base/tools/build.py "$APP" "$@"

#  THE NAMED COPY, made by the build and not by hand. gongbox-pool.fwsc is
#  overwritten by every build and is not a release; the named file is. It is
#  only ever created, never replaced: a name that has already been built is an
#  error, because the images on this Mac are the only copies there are and a
#  rebuild under an old name would quietly change what that name means.
#  and a release build does not write pool/build/gongbox-pool.fwsc
#  AT ALL - build.py names its output after the release instead - so the copy's
#  source has to follow. Without this the test below just failed and the file
#  with the public name was never made, silently.
#  (An if, not `[ -n ... ] && BUILT=...`: under set -e a bare && whose left side
#  is false is a failed statement and the script would exit.)
GB_IDENTITY="${GB_IDENTITY:-dev}"
case "$GB_IDENTITY" in
release|dev) ;;
*) echo "GB_IDENTITY=$GB_IDENTITY: release or dev" >&2; exit 2 ;;
esac
#  BUILT FOLLOWS GB_IDENTITY, NOT GB_RELEASE, and getting
#  that wrong is how a stale package was nearly flashed.
#
#  build.py names its output gongbox-pool-X.Y.fwsc only when it is given
#  --release; without it the name is plain gongbox-pool.fwsc. This line was
#  keyed on GB_RELEASE alone, so the moment the identity became opt-in the two
#  disagreed: the build wrote gongbox-pool.fwsc and the copy below took
#  gongbox-pool-1.2.fwsc, which was still sitting there from the PREVIOUS
#  build, and named it gongbox-1.2.fwsc. The named image was a build old
#  enough to carry the identity that had just been taken out, and it was
#  caught only because its sha256 did not move.
BUILT=pool/build/gongbox-pool.fwsc
if [ -n "${GB_RELEASE:-}" ] && [ "$GB_IDENTITY" = release ]; then
    BUILT="pool/build/gongbox-pool-$GB_RELEASE.fwsc"
fi
if [ "$APP" = pool ] && [ "$GB_IMAGE" = 1 ] \
   && [ -f "$BUILT" ] \
   && [ "$GB_NAME" != unnamed ]; then
    NAMED="${GB_FILE:-pool/build/gongbox-pool-$GB_NAME.fwsc}"
    if [ -e "$NAMED" ]; then
        echo "$NAMED exists already - it is not overwritten. Pick a new name." >&2
        exit 2
    fi
    cp "$BUILT" "$NAMED"
    #  AND IT SAYS WHAT IT IS. The package identity is read back out of the
    #  file that was just named and checked against what was asked for, so a
    #  wrong or stale source cannot be named quietly again. It is read with
    #  the installer's own product_of(), which is the code that will match on
    #  it when somebody writes this image to a unit.
    GB_IDENT_GOT="$(python3 -c "
import sys
sys.path.insert(0, 'base/tools')
import fm1_install as i
print(i.product_of(open(sys.argv[1], 'rb').read()))" "$NAMED")"
    case "$GB_IDENTITY" in
    dev)     GB_IDENT_WANT="$(printf '%s00' "$(grep -o 'id_prefix *= *\"[^\"]*\"' "$APP/fm1.toml" | sed 's/.*\"\(.*\)\"/\1/')")" ;;
    release) GB_IDENT_WANT="" ;;
    esac
    if [ -n "$GB_IDENT_WANT" ] && [ "$GB_IDENT_GOT" != "$GB_IDENT_WANT" ]; then
        echo "$NAMED reports identity $GB_IDENT_GOT, not $GB_IDENT_WANT - a stale package was named" >&2
        rm -f "$NAMED"
        exit 2
    fi
    echo "named    $PWD/$NAMED  identity $GB_IDENT_GOT"
    shasum -a 256 "$NAMED"
fi
