#!/bin/bash
# atour.sh "area scene" ... : warps, then moves / jumps / attacks for ~16 s; prints slowest and mean second, errors
C="$HOME/mnt/YOU/Musashi Port/console"; B="$C/bot"; L="$B/run.log"
for w in "$@"; do
  l0=$(wc -l < "$L"); echo "$w" > "$B/snap/warpreq"; ok=0
  for i in 1 2 3 4 5 6 7; do sleep 1; [ -f "$B/snap/warpreq" ] || { ok=1; break; }; done
  [ $ok = 0 ] && { printf "start 0.2\ncircle 0.2 1\n" >> "$B/pad.txt"; for i in 1 2 3 4 5; do sleep 1; [ -f "$B/snap/warpreq" ] || { ok=1; break; }; done; }
  sleep 5; l1=$(wc -l < "$L")
  { t=0; for k in 1 2 3 4; do echo "lup 2.2 $t"; for a in 0.3 0.7 1.1 1.5 1.9; do echo "square 0.1 $(echo "$t+$a"|bc)"; done; echo "cross 0.12 $(echo "$t+2.3"|bc)"; echo "triangle 0.15 $(echo "$t+2.7"|bc)"; echo "rleft 0.7 $(echo "$t+3"|bc)"; echo "lright 1 $(echo "$t+3.1"|bc)"; t=$(echo "$t+4.1"|bc); done; } >> "$B/pad.txt"
  sleep 17; N=$(tail -n +$((l1+1)) "$L")
  st=$(echo "$N" | grep -a pgsstat | grep -oE "[0-9.]+ ms" | awk '{s+=$1;n++;if($1>m)m=$1; if($1>17.5)b++} END{printf "avg %.1f max %.1f slow %d/%d",n?s/n:0,m,b,n}')
  er=$(tail -n +$((l0+1)) "$L" | grep -aE "missing-target|NO RECOMP|watchdog|exhaust|unimpl|Error" | cut -c1-120 | sort -u | head -2)
  echo "$w | warped=$ok | $st | $(cut -d' ' -f2 "$B/snap/state") | $er"
done
