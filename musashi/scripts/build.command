#!/bin/bash
# Build only. Log: console/build.log ("build exit N" at the end).
C="$HOME/Musashi Port/console"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
s=$(date +%s)
cmake --build $HOME/PS2Recomp/out/release --target ps2EntryRunner > "$C/build.log" 2>&1
echo "build exit $? in $(( $(date +%s) - s ))s" >> "$C/build.log"
