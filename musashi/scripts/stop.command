#!/bin/bash
# Stops only the test game started by bot.command (the process writing bot/run.log), never the user's own game.
B="$HOME/Musashi Port/console/bot"
mine() { for p in $(/usr/sbin/lsof -t "$B/run.log" 2>/dev/null); do case "$(ps -o comm= -p $p)" in *ps2EntryRunner) echo $p;; esac; done; }
p=$(mine); [ -z "$p" ] && { echo "no test game running"; exit 0; }
kill $p; sleep 1.5; p=$(mine); [ -n "$p" ] && kill -9 $p; true
