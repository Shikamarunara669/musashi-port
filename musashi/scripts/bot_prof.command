#!/bin/bash
# bot.command plus a profiler on request: a file bot/snap/sampreq holding a label -> bot/prof_<label>.txt (macOS sample, 4 s)
C="$HOME/Musashi Port/console"; B="$C/bot"; rm -f "$B/snap/sampreq"
( sleep 8; while true; do
    PID=$(pgrep -x ps2EntryRunner | head -1); [ -n "$PID" ] || { sleep 5; pgrep -x ps2EntryRunner >/dev/null || break; continue; }
    if [ -s "$B/snap/sampreq" ]; then L=$(head -1 "$B/snap/sampreq" | tr -cd 'A-Za-z0-9_'); rm -f "$B/snap/sampreq"; sample "$PID" 4 -file "$B/prof_$L.txt" >/dev/null 2>&1; fi
    sleep 1; done ) &
exec bash "$C/${BOT_SCRIPT:-bot.command}"
