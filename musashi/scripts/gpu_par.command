#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/gpu_par.txt" 2>&1
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for S in pgs_warp pgs_walk pgs_game; do echo "== $S"; PGS_DUP_STATS=1 perl -e 'alarm 90; exec @ARGV' "$BIN" "$C/$S.bin" "$C/rp_game" 50 0 2>&1 | grep "dupstat" | tail -2; done
