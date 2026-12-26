#!/bin/bash
C="$HOME/Musashi Port/console"; B="$HOME/PS2Recomp/out/release/_deps"; L="$HOME/PS2Recomp/ps2xRuntime/src/lib"
cd "$C/ovtest"; mkdir -p shots; rm -f shots/*.png
{ clang++ -std=c++17 -O1 ovtest.cpp -I"$L" -I"$B/raylib-src/src" "$B/raylib-build/raylib/libraylib.a" -framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio -framework AudioToolbox -o ovtest && PS2X_OVERLAY_TEST="$C/ovtest/shots" ./ovtest "$C/ovtest"; echo "exit=$?"; } > "$C/ovtest.txt" 2>&1
