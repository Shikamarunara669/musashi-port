#!/bin/bash
C="$HOME/Musashi Port/console"; B="$HOME/PS2Recomp/out/release/_deps"
cd "$C/joytest"
{ clang -O1 joytest.c -I"$B/raylib-src/src" "$B/raylib-build/raylib/libraylib.a" -framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio -framework AudioToolbox -o joytest && ./joytest; echo "exit=$?"; } > "$C/joytest.txt" 2>&1
