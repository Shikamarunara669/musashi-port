#!/bin/bash
# paraLLEl-GS stream recording up to the memory-card slot menu (Continue at ~20 s), stopped at ~40 s.
C="$(cd "$(dirname "$0")" && pwd)"
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3"

rm -f "$C/pgs_menu.bin"
mkdir -p "$C/disp_rec"; rm -f "$C/disp_rec"/*.ppm
export PS2X_DISP_WINDOW="30,41,15" PS2X_DISP_DIR="$C/disp_rec"
export PS2X_PGS_RECORD="${REC-}"
( sleep 400; touch "$C/.stop_run" ) &
exec bash "$C/movie_test.sh"
