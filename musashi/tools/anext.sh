#!/bin/bash
end=$((SECONDS+${T:-140})); while [ $SECONDS -lt $end ] && [ -s $HOME/tl/aplaces ]; do p=$(head -1 $HOME/tl/aplaces); sed -i 1d $HOME/tl/aplaces; r=$($HOME/tl/atour.sh "$p"); echo "$r" | tee -a $HOME/tl/atour.txt; case "$(cat "$HOME/mnt/YOU/Musashi Port/console/bot/snap/state")" in *mode=0x????*) echo GAME-CORRUPT; break;; esac; done; echo "left $(wc -l < $HOME/tl/aplaces)"
