#!/bin/bash
# Compiles shader_work/ubershader.comp variants (REGS_VARIANTS), dumps the MSL via MoltenVK and prints maxTotalThreadsPerThreadgroup.
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
exec > "$C/regs_test.txt" 2>&1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
sed "1a\\
#extension GL_GOOGLE_include_directive : require
" "$C/shader_work/ubershader.comp" > "$P/gs/shaders/_uber_tmp.comp"
cp "$C/shader_work/uber_loop.h" "$P/gs/shaders/uber_loop.h"
for V in $(cat "$C/.regs_variants"); do
  DEF=; [ "$V" != new ] && DEF="-D$V"
  "$G" -V --target-env vulkan1.1 -DFEEDBACK_COLOR=0 -DFEEDBACK_DEPTH=0 $DEF -I"$P/gs/shaders" -I"$P/Granite/assets/shaders/inc" -o "$C/uber_$V.spv" "$P/gs/shaders/_uber_tmp.comp" 2>&1 | grep -i "error"
  D="$C/mvk_dump_$V"; rm -rf "$D"; mkdir -p "$D"
  PGS_UBER_SPV="$C/uber_$V.spv" MVK_CONFIG_SHADER_DUMP_DIR="$D" perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/pgs_warp.bin" "$C/rp_game" 50 4 > /dev/null 2>&1
  F=$(grep -l "VARIANT_FLAGS_tmp \[\[function_constant(5)\]\]" "$D"/*.metal 2>/dev/null | head -1)
  echo "$V: $("$C/tools/mslinfo" "$F" main0 0=0 1=0 2=0 3=10 4=4194303 5=136 6=0 7=0 2>&1 | tail -1)"
done
