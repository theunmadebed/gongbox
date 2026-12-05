#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
# The three packages, built the same way every time.
#
#   sh tools/build_packages.sh
#
#   app/build/gongbox-0.1.fwsc           release 0.1, normal      identity FM-1_19000100
#   app/build/gongbox-0.1-measure.fwsc   release 0.1, measuring   the same identity
#   app/build/gongbox.fwsc               the dev build            identity FM-1_1900
#
# The measuring one is a copy because --release names the file from the version alone:
# both builds would be written to gongbox-0.1.fwsc, so the normal one is built last.
set -e
cd "$(dirname "$0")/.."
: "${JIELI_TOOLCHAIN:=$HOME/.jieli/jieli-linux-toolchains-20250324.1}"
: "${AC79_SDK:=$PWD/sdk}"
export JIELI_TOOLCHAIN AC79_SDK
export PATH="$HOME/.docker/bin:$PATH"       # Docker Desktop does not put it there itself

GB_MEASURE=1 ./build.sh --release 0.1 >/dev/null
cp app/build/gongbox-0.1.fwsc app/build/gongbox-0.1-measure.fwsc
./build.sh --release 0.1 | tail -3
./build.sh | tail -1
ls -l app/build/gongbox-0.1.fwsc app/build/gongbox-0.1-measure.fwsc app/build/gongbox.fwsc
shasum -a 256 app/build/gongbox-0.1.fwsc app/build/gongbox-0.1-measure.fwsc
