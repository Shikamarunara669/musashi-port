#!/bin/bash
# Regenerates the embedded SPIR-V from shader_work, rebuilds pgs-replay and A/B tests env AB_OFF (OLD) vs default (NEW).
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
exec > "$C/ab_test.txt" 2>&1
AB_OFF=$(cat "$C/.ab_off" 2>/dev/null)
echo "AB_OFF=$AB_OFF"
sed "1a\\
#extension GL_GOOGLE_include_directive : require
" "$C/shader_work/ubershader.comp" > "$P/gs/shaders/_uber_tmp.comp"
cp "$C/shader_work/uber_loop.h" "$P/gs/shaders/uber_loop.h"
"$G" -V --target-env vulkan1.1 -DFEEDBACK_COLOR=0 -DFEEDBACK_DEPTH=0 -I"$P/gs/shaders" -I"$P/Granite/assets/shaders/inc" -o "$C/uber_new.spv" "$P/gs/shaders/_uber_tmp.comp" 2>&1 | grep -i error
/usr/bin/python3 "$C/tools/spv2hpp.py" "$P/gs/shaders/pgs_extra_spirv.hpp" pgs_spv_ubershader="$C/uber_new.spv" pgs_spv_clut_write_par="$C/clut_par.spv" pgs_spv_buffer_ops="$C/buffer_ops.spv" pgs_spv_multi_fill="$C/multi_fill.spv" || echo GENFAIL
cp "$C/shader_work/ubershader.comp" "$P/gs/shaders/ubershader_pgs.comp"
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for S in pgs_warp pgs_game pgs_walk; do PGS_DEDUP_LOG=1 perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/$S.bin" "$C/rp_game" 50 0 2>&1 | grep "dedup\|per vsync\|sites" | tail -4; done
for S in pgs_warp pgs_walk pgs_game; do for V in NEW OLD NEW OLD; do echo "== $S $V"
env "$( [ $V = OLD ] && echo $AB_OFF || echo DUMMY=1 )" perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/$S.bin" "$C/rp_game" 50 0 > "$C/ab_$V.log" 2>&1; grep "^vsync 1[05]0\|^vsync 200\|rror" "$C/ab_$V.log"; done; done
