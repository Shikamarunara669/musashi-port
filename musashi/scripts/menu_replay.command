#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/menu_replay.txt" 2>&1
mkdir -p "$C/pgs_replay_menu"; rm -f "$C/pgs_replay_menu"/*
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay > /dev/null 2>&1
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
for S in pgs_menu; do mkdir -p "$C/rp_$S"; rm -f "$C/rp_$S"/*.ppm; PGS_DUMP_FROM=2290 "$BIN" "$C/$S.bin" "$C/rp_$S" 1 0 2>&1 | grep -v "Stalled\|INFO\|WARN\|fb70words" | tail -4; done
