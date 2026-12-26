#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/msl_dump.txt" 2>&1
clang -fobjc-arc -framework Foundation -framework Metal -o "$C/tools/mslinfo" "$C/tools/mslinfo.m" && echo built
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
rm -rf "$C/mvk_dump"; mkdir -p "$C/mvk_dump"
MVK_CONFIG_SHADER_DUMP_DIR="$C/mvk_dump" perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/pgs_warp.bin" "$C/rp_game" 50 30 > /dev/null 2>&1
ls -la "$C/mvk_dump" | head -30
for f in "$C"/mvk_dump/*; do echo "== $f $(wc -c < "$f")"; done | sort -k3 -n | tail -5
