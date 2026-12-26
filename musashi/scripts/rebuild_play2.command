#!/bin/bash
# Compile-check the overlay standalone (seconds), then incremental runner build, then interactive play.
C="$HOME/Musashi Port/console"; B="$HOME/PS2Recomp/out/release/_deps"; L="$HOME/PS2Recomp/ps2xRuntime/src/lib"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
cd "$C/ovtest"
clang++ -std=c++17 -O1 ovtest.cpp -I"$L" -I"$B/raylib-src/src" "$B/raylib-build/raylib/libraylib.a" -framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio -framework AudioToolbox -o ovtest > "$C/build.log" 2>&1 || { echo "ovtest compile failed" >> "$C/build.log"; exit 1; }
cmake --build $HOME/PS2Recomp/out/release --target ps2EntryRunner >> "$C/build.log" 2>&1
echo "build exit $?" >> "$C/build.log"
exec bash "$C/play.command"
