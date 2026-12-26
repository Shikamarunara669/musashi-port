#!/bin/bash
# Records the post-Continue warp-in effect (vsync ~2420+) for offline replay, then samples the process.
C="$(cd "$(dirname "$0")" && pwd)"
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
export PS2X_PGS_RECORD="$C/pgs_warp.bin" PS2X_PGS_RECORD_FROM=2420
export SAMPLE_LATE=900
rm -f "$C/pgs_warp.bin"
( sleep 5; until grep -q "2/2" "$C/movie_test_run.txt" 2>/dev/null; do sleep 2; done; sleep 75; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh" skip
