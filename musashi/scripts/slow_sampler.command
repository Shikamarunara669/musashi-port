#!/bin/bash
# Profiles the running game (macOS `sample`, 4 s) each time its frame rate drops under 50: bot/slow_1..6.txt, plus
# one sample at full speed for comparison (bot/fast.txt). Ends with the game, after 6 samples or 20 minutes.
C="$HOME/Musashi Port/console"; B="$C/bot"; n=0
PID=$(pgrep -x ps2EntryRunner | head -1); [ -n "$PID" ] || exit 0
sample "$PID" 4 -file "$B/fast.txt" >/dev/null 2>&1
for i in $(seq 600); do
  kill -0 "$PID" 2>/dev/null || break
  v=$(tail -n 400 "$B/run.log" | grep "\[perf\]" | tail -1 | sed -E 's/.*guest_vps=([0-9]+).*/\1/')
  if [ -n "$v" ] && [ "$v" -gt 2 ] && [ "$v" -lt 50 ] && [ "$n" -lt 6 ]; then
    n=$((n+1)); echo "vps=$v $(cat "$B/snap/latest")" > "$B/slow_$n.info"
    sample "$PID" 4 -file "$B/slow_$n.txt" >/dev/null 2>&1; sleep 6
  fi
  [ "$n" -ge 6 ] && break
  sleep 2
done
