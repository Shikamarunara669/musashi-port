#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
exec > "$C/ops_test.txt" 2>&1
"$G" -V --target-env vulkan1.1 -o "$C/buffer_ops.spv" "$C/shader_work/buffer_ops.comp" | grep -i error
"$G" -V --target-env vulkan1.1 -o "$C/multi_fill.spv" "$C/shader_work/multi_fill.comp" | grep -i error
/usr/bin/python3 "$C/tools/spv2hpp.py" "$P/gs/shaders/pgs_extra_spirv.hpp" pgs_spv_ubershader="$C/uber_new.spv" pgs_spv_clut_write_par="$C/clut_par.spv" pgs_spv_buffer_ops="$C/buffer_ops.spv" pgs_spv_multi_fill="$C/multi_fill.spv" || echo GENFAIL
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for S in pgs_warp pgs_game pgs_walk; do for V in NEW OLD NEW OLD; do echo "== $S $V"
env "$( [ $V = OLD ] && echo PGS_FULL_COPY_PREP=1 || echo DUMMY=1 )" perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/$S.bin" "$C/rp_game" 50 0 > "$C/ops_$V.log" 2>&1; grep "^vsync 1[05]0\|^vsync 200\|rror" "$C/ops_$V.log"; done; done
