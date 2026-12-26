#!/bin/bash
# Native stacks of every thread of the running (frozen) runner, for diagnosis. Does not stop it.
C="$HOME/Musashi Port/console"
PID=$(pgrep -f "out/release/ps2xRuntime/ps2EntryRunner" | head -1)
[ -n "$PID" ] && sample "$PID" 3 -file "$C/sample.txt" > /dev/null 2>&1
echo "sampled $PID" >> "$C/sample.txt"
