#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
# Every host test of the POOL app - the small machine.
#
#   sh tools/run_pool_tests.sh
#
# The full app's own tests are tools/run_host_tests.sh and are untouched: the
# two apps have separate sources, separate switches and separate build
# directories, and neither can break the other.
set -e
cd "$(dirname "$0")/.."
H=pool/build/host/gongbox-pool_host
S=pool/build/shots
mkdir -p "$S"
fail=0

run() {
    printf '%-10s ' "$1"
    if out=$("$H" "pool/tests/$1.txt" "$S" 2>&1); then
        case "$out" in
        *FAILED*) echo "FAIL"; echo "$out" | grep -i fail; fail=1 ;;
        *) echo "ok   $(echo "$out" | tail -1 | sed 's/^host: //')" ;;
        esac
    else
        echo "FAIL (did not run)"; echo "$out" | tail -5; fail=1
    fi
}

./build.sh pool --host >/dev/null

# IT READS THE DIRECTORY. This was a hand-written list of names
# and it had gone stale: pool/tests/record.txt was added and nobody
# added `record` here, so the file sat in the tree counted and never run
# at all. tools/run_all_checks.py prints "N script files" from a
# listing of the directory and reported 15 while this ran 14 - two different
# answers to the same question, which is the exact fault its own comment
# warns about three lines above the counter.
#
# So there is one answer now and it is the directory. basic goes first
# because it is the one that says whether the simulator runs at all, and the
# rest follow in name order.
#
# shots.txt IS IN THE SUITE NOW. It was left out as "not
# a test" that "asserts almost nothing", and that was wrong twice over. It
# asserts `pageview` and `listpage` before every single dump - which is the
# only thing in the tree that can say a page sheet shows the page its name
# claims - and leaving it out is what let a four-page ARP
# cycle rot it unnoticed: two taps stopped reaching Hocket 2, the assertion
# went red where nobody ran it, and 15-hocket-2.raw became a picture of
# Hocket 1's answer page under Hocket 2's name. A check nobody runs is not a
# check, which is this project's own rule applied to itself.
for t in basic $(ls pool/tests/*.txt | sed 's|.*/||; s|\.txt$||' \
                 | grep -v '^basic$' | sort); do
    run "$t"
done
[ "$fail" = 0 ] && echo "all pool host tests passed" || { echo "POOL TESTS FAILED"; exit 1; }
