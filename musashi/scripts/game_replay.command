#!/bin/bash
# Offline GPU benchmark: replays console/pgs_game.bin through paraLLEl-GS as fast as possible. Log: game_replay.txt
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/game_replay.txt" 2>&1
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for V in ${VARIANTS:-"PGS_SYNC_PROFILE=1"}; do
  echo "== $V"
  env $V perl -e 'alarm 120; exec @ARGV' "$BIN" "$C/pgs_game.bin" "$C/rp_game" ${EVERY:-10} 0 2>&1 | grep -v "Stalled\|INFO\|WARN\|vram nonzero" | grep "vsync 100\|done\|per vsync\|syncprof" | tail -6; echo "exit=${PIPESTATUS[0]}"
done
