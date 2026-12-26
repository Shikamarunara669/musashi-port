#!/bin/bash
# Gameplay perf run from the save: Continue -> file 1, then samples the process at 75 s; stops itself at ~110 s.
C="$(cd "$(dirname "$0")" && pwd)"
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
export SAMPLE_LATE=75
( sleep 5; until grep -q "2/2" "$C/movie_test_run.txt" 2>/dev/null; do sleep 2; done; sleep 130; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh"
