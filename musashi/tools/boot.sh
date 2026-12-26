#!/bin/bash
# waits for a bot run to boot and loads into the game
C="$HOME/mnt/YOU/Musashi Port/console"; B="$C/bot"; sleep ${W:-10}; for i in $(seq 35); do m=$(cat "$B/snap/state" 2>/dev/null); case "$m" in *mode=0xf*|*mode=0x13*) break;; esac; sleep 2; done; sleep 2; printf "start 0.2\ncross 0.2 2.5\ncross 0.2 5\ncross 0.2 16\ncross 0.2 18\n" >> "$B/pad.txt"; sleep ${1:-40}; cat "$B/snap/state"
