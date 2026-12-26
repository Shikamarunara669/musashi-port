#!/bin/bash
# Records ~25 s of gameplay (from vsync 4800 = ~80 s, after Continue -> file 1) for offline GPU replays.
C="$(cd "$(dirname "$0")" && pwd)"
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
export PS2X_PGS_RECORD="$C/pgs_game.bin" PS2X_PGS_RECORD_FROM=4800
rm -f "$C/pgs_game.bin"
( sleep 430; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh"
