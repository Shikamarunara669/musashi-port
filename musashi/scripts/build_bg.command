#!/bin/bash
# Build only, at low priority, while the game is being played. Does not touch the running game.
C="$HOME/Musashi Port/console"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
s=$(date +%s)
nice -n 15 taskpolicy -c utility cmake --build $HOME/PS2Recomp/out/release --target ps2EntryRunner > "$C/build.log" 2>&1
echo "build exit $? in $(( $(date +%s) - s ))s" >> "$C/build.log"
