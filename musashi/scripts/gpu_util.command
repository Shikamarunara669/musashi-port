#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/gpu_util.txt" 2>&1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
u(){ ioreg -r -d 1 -c IOAccelerator | grep -o '"Device Utilization %"=[0-9]*\|"Renderer Utilization %"=[0-9]*\|"Tiler Utilization %"=[0-9]*' | tr '\n' ' '; echo; }
echo idle; u; u
for L in 1 3; do
echo "== loops $L"
( for i in $(seq $L); do perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/pgs_game.bin" "$C/rp_game" 50 0 > "$C/gu_$i.log" 2>&1 & done; wait ) &
W=$!
for k in 1 2 3 4 5 6 7 8; do sleep 0.5; u; done
wait $W
grep -h "done:" "$C"/gu_*.log
done
