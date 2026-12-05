#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
# Every host test, both builds, and the tree left on the normal one.
#
#   sh tools/run_host_tests.sh
#
# basic / sound / screens / compare run against the normal image; measure needs
# GB_MEASURE=1, which is a different binary, so it is built, run and undone.
set -e
cd "$(dirname "$0")/.."
H=app/build/host/gongbox_host
S=app/build/shots
mkdir -p "$S"
fail=0

run() {
    printf '%-10s ' "$1"
    if out=$("$H" "app/tests/$1.txt" "$S" 2>&1); then
        case "$out" in
        *FAILED*) echo "FAIL"; echo "$out" | grep -i fail; fail=1 ;;
        *) echo "ok   $(echo "$out" | tail -1 | sed 's/^host: //')" ;;
        esac
    else
        echo "FAIL (did not run)"; echo "$out" | tail -5; fail=1
    fi
}

# IT READS THE DIRECTORY, for the same reason the pool runner
# now does - app/tests/saving.txt was on disk and in no list, so it had
# never run in a full sweep of the checks. It passes, and it runs from here.
#
# The three that are left out are left out BY NAME and with a reason, which
# is the only way a list like this is allowed to exist: measure needs a
# different binary (GB_MEASURE=1) and is run below; shots.txt and
# shots-measure.txt write frame-buffer dumps for tools/page_sheet.py and
# assert almost nothing.
echo "--- the normal image"
./build.sh --host >/dev/null
for t in basic $(ls app/tests/*.txt | sed 's|.*/||; s|\.txt$||' \
                 | grep -vE '^(basic|measure|shots|shots-measure)$' \
                 | sort); do
    run "$t"
done

echo "--- the measuring image (GB_MEASURE=1)"
GB_MEASURE=1 ./build.sh --host >/dev/null
run measure

echo "--- back to the normal image"
./build.sh --host >/dev/null
[ "$fail" = 0 ] && echo "all host tests passed" || { echo "HOST TESTS FAILED"; exit 1; }
