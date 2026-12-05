#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
#  Has Dropbox finished uploading these files?  Asks macOS's own File Provider, which is
#  what Dropbox syncs through on this Mac, so the answer is Dropbox's and not a guess.
#
#      sh tools/dropbox_synced.sh rescue/fm1-dump-*.bin
#
#  Two of the Finder menu items Dropbox offers carry the answer inside their conditions,
#  and `fileproviderctl evaluate` prints every condition with the YES or NO it came to:
#
#      make_online_only  needs isUploaded == 1    - YES means the bytes are on Dropbox
#      sync_next         needs isUploading == 1   - NO   means nothing is still going up
#
#  (make_online_only also needs isDownloaded, which is true of any file you just wrote,
#  and is YES for any folder whatever its state - so this is for files, not folders.)
#  Exit 0 only if every file named is up; 1 if any is not; 2 if it could not tell.
rc=0
for f in "$@"; do
    if [ ! -f "$f" ]; then
        echo "no such file: $f"; rc=2; continue
    fi
    out=$(fileproviderctl evaluate "$f" 2>/dev/null)
    up=$(printf '%s\n' "$out" | awk '/action\.make_online_only:/ {print $NF}')
    pend=$(printf '%s\n' "$out" | awk '/action\.sync_next:/ {print $NF}')
    case "$up:$pend" in
        YES:NO) echo "on Dropbox        $f" ;;
        *:YES)  echo "STILL SYNCING     $f"; rc=1 ;;
        NO:*)   echo "NOT UPLOADED YET  $f"; rc=1 ;;
        *)      echo "cannot tell (is it inside the Dropbox folder?)  $f"; rc=2 ;;
    esac
done
exit $rc
