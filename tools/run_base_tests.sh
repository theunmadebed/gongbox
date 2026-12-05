#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
# fm1-base's OWN test suite, from the gongbox tree, with Pillow stood in for.
#
# WHY IT IS WRAPPED. It was never in tools/run_all_checks.py, and work here
# changes platform code - base/bsp/chip/usb.c, base/device/main_fm1.c,
# base/include/plat.h - so "run every check" has to be able to reach it. Run
# bare it FAILS on this Mac
# for one reason that has nothing to do with the firmware: base/tools/gen_font.py
# imports Pillow, which is not installed. firmware/tools/pil_shim stands in for the
# few pieces of it that gen_font.py uses, over CoreText, exactly as build.sh does -
# so this wrapper is build.sh's own two lines and nothing else.
#
# What it still SKIPS on this Mac, and they are skips and not passes: the installer
# and mirror viewers and rfm1 (no node, no emcc), and the update path (no built
# template image). They print as "skip" and the suite exits 0.
set -eu
cd "$(dirname "$0")/.."
python3 -c 'import PIL' 2>/dev/null || PYTHONPATH="$PWD/tools/pil_shim${PYTHONPATH:+:$PYTHONPATH}"
export PYTHONPATH
cd base
exec sh tests/run_tests.sh
