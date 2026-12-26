#!/bin/bash
# Title-menu probe with the imported saves in disc/mc0: one Start, then framebuffer dumps every 0.5 s.
C="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$C/disp_load"; rm -f "$C/disp_load"/*.ppm
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
export PS2X_DISP_WINDOW="10,90,30" PS2X_DISP_DIR="$C/disp_load"
exec bash "$C/movie_test.sh"
