#!/bin/bash
# Gameplay walk from the save: Continue -> file 1, then walks around with the d-pad for ~3.5 min.
C="$(cd "$(dirname "$0")" && pwd)"
S="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
S="$S,55:lup:12,68:lright:4,73:lup:15,89:square:0.3,90:square:0.3,92:lleft:6,99:lup:20,120:ldown:8,129:lup:25,155:lright:10,166:lup:20,187:lleft:12,200:lup:25,226:ldown:15"
export PS2X_PAD_SCRIPT="$S"
export SAMPLE_LATE=180
export PS2X_PGS_RECORD="$C/pgs_walk.bin" PS2X_PGS_RECORD_FROM=10350
rm -f "$C/pgs_walk.bin"
( sleep 5; until grep -q "2/2" "$C/movie_test_run.txt" 2>/dev/null; do sleep 2; done; sleep 200; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh" skip
