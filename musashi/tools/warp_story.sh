#!/bin/bash
# go17.sh <counter hex> <area> <scene> <prevscene hex word>: flags of the Earth sword record, story counter, warp
C="$HOME/mnt/YOU/Musashi Port/console"; B="$C/bot"
{ cat <<P
patch=1,EE,006C6B6C,word,000000$1
patch=1,EE,006C76E0,word,483D0C00
patch=1,EE,006C76E4,word,00000006
patch=1,EE,006C76EC,word,00000410
patch=1,EE,006C7708,word,00020000
patch=1,EE,006C7720,word,00006000
patch=1,EE,003D0C78,word,$4
patch=1,EE,006C7820,word,$4
P
} > "$B/cheats.pnach"; sleep 2; echo "$2 $3" > "$B/snap/warpreq"; sleep 1; grep -q 7a "$B/snap/state" && printf "start 0.2\n" >> "$B/pad.txt"
for i in $(seq 15); do [ -f "$B/snap/warpreq" ] || break; sleep 1; done; [ -f "$B/snap/warpreq" ] && echo "still pending"; sleep 5; echo "// none" > "$B/cheats.pnach"
