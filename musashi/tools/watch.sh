#!/bin/bash
# watch.sh seconds : report new perf lines below 57 with the screenshot number and mode at that moment
C="$HOME/mnt/YOU/Musashi Port/console"; L="$C/bot/run.log"; end=$((SECONDS+$1)); p=$HOME/tl/watch.pos
[ -f $p ] || wc -c < "$L" > $p; n=0; s=0
while [ $SECONDS -lt $end ]; do
 pos=$(cat $p); sz=$(wc -c < "$L"); [ "$sz" -lt "$pos" ] && pos=0
 tail -c +$((pos+1)) "$L" | head -c $((sz-pos)) > $HOME/tl/chunk; echo $sz > $p
 while read -r l; do g=$(echo "$l"|grep -oE "guest_vps=[0-9.]+"|cut -d= -f2); h=$(echo "$l"|grep -oE "host_fps=[0-9.]+"|cut -d= -f2); u=$(echo "$l"|grep -oE "underruns=\+[0-9]+"); n=$((n+1))
  if awk "BEGIN{exit !($g<57||$h<50)}"; then s=$((s+1)); echo "SLOW game=$g display=$h $u | $(cat "$C/bot/snap/state") snap=$(cut -d' ' -f1 "$C/bot/snap/latest")"; fi
 done < <(grep -a "\[perf\]" $HOME/tl/chunk)
 grep -aE "missing-target|NO RECOMP|ERROR|watchdog|exhaust|\[dll\].*copied" $HOME/tl/chunk | cut -c1-170 | sort -u | head -5
 sleep 2
done
echo "readings=$n slow=$s $(cat "$C/bot/snap/state")"
