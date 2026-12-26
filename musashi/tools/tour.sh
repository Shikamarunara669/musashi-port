#!/bin/bash
# tour.sh "area scene" ... : warps to each place; prints load state, slowest/average ms per frame, errors
C="$HOME/mnt/YOU/Musashi Port/console"; B="$C/bot"; L="$B/run.log"
for w in "$@"; do
  l0=$(wc -l < "$L"); echo "$w" > "$B/snap/warpreq"; ok=0
  for i in 1 2 3 4 5 6 7 8; do sleep 1; [ -f "$B/snap/warpreq" ] || { ok=1; break; }; done
  [ $ok = 0 ] && { printf "start 0.2\n" >> "$B/pad.txt"; for i in 1 2 3 4 5; do sleep 1; [ -f "$B/snap/warpreq" ] || { ok=1; break; }; done; }
  sleep 7; N=$(tail -n +$((l0+1)) "$L")
  st=$(echo "$N" | grep -a pgsstat | tail -4 | grep -oE "prims=[0-9]+|copies=[0-9]+|[0-9.]+ ms" | paste -sd' ' | awk '{for(i=1;i<=NF;i++){if($i~/^prims/){split($i,a,"=");p=a[2]} if($(i+1)=="ms"){s+=$i;n++;if($i>m)m=$i}}} END{printf "prims %d avg %.1f max %.1f ms",p,n?s/n:0,m}')
  er=$(echo "$N" | grep -aE "missing-target|NO RECOMP|watchdog|exhaust|unimpl" | cut -c1-110 | sort -u | head -2)
  dl=$(echo "$N" | grep -aoE "[A-Za-z0-9]+\.elf copied" | cut -d. -f1 | sort -u | paste -sd,)
  case "$(cut -d= -f3 "$B/snap/state")" in 0x????*) echo CRASHED-AT "$w" >> $HOME/tl/crashed; : ;; esac
  echo "$w | warped=$ok | $st | $(cut -d' ' -f2 "$B/snap/state") | $dl | $er"
done
