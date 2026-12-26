#!/bin/bash
# Replays recordings with different settings. .abl_jobs: lines "recording ENV=VAL ENV=VAL" . Log: abl.txt
C="$HOME/Musashi Port/console"; P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/abl.txt" 2>&1
date; [ -f "$C/.abl_keep_game" ] || bash "$HOME/Musashi Port/console/stop.command"; export PATH="/opt/homebrew/bin:$PATH"
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED|ndefined" | head -30
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_LOG_LEVEL=2 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
[ -f "$C/.abl_dump" ] && export PGS_TEX_DUMP="$C/texdump"
i=0
while read -r S E; do [ -n "$S" ] || continue; i=$((i+1)); O="$C/rp_abl_$i"; mkdir -p "$O"; rm -f "$O"/*; echo "== $i $S $E"
  env $E perl -e 'alarm 150; exec @ARGV' "$BIN" "$C/$S.bin" "$O" $(cat "$C/.abl_every" 2>/dev/null || echo 10) 0 2>&1 | grep -v "Stalled\|INFO\|WARN\|vram nonzero\|mvk-\|SLOW\|time domain" | tail -${TAIL:-400}
done < "$C/.abl_jobs"
echo ALLDONE; date
