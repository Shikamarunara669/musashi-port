#!/bin/bash
# Same load probe with the built-in GS renderer (PS2X_GS_PGS=0), frames in disp_load0/: is the slot menu UI missing there too?
C="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$C/disp_load0"; rm -f "$C/disp_load0"/*.ppm
export PS2X_GS_PGS=0
export PS2X_PAD_SCRIPT="20:start:0.3,30:cross:0.3"
export PS2X_DISP_WINDOW="30,60,30" PS2X_DISP_DIR="$C/disp_load0"
( sleep 95; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh" skip
