#!/bin/bash
# Incremental rebuild of ps2EntryRunner, then interactive play (play.command).
C="$HOME/Musashi Port/console"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
cmake --build $HOME/PS2Recomp/out/release --target ps2EntryRunner > "$C/build.log" 2>&1
echo "build exit $?" >> "$C/build.log"
exec bash "$C/play.command"
