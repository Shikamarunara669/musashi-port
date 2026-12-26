#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
exec > "$C/clut_test.txt" 2>&1
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
sed "1a\\
#extension GL_GOOGLE_include_directive : require
" "$C/shader_work/clut_write_par.comp" > "$P/gs/shaders/_clut_tmp.comp"
"$G" -V --target-env vulkan1.1 -I"$P/gs/shaders" -o "$C/clut_par.spv" "$P/gs/shaders/_clut_tmp.comp" 2>&1 | grep -i error | head
ls -la "$C/clut_par.spv"
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for V in base par base par; do echo "== $V"
X=; [ $V = par ] && X="$C/clut_par.spv"
env ${X:+PGS_CLUT_SPV="$X"} perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/pgs_game.bin" "$C/rp_game" 50 0 > "$C/ct_$V.log" 2>&1; grep "^vsync\|override\|rror" "$C/ct_$V.log"; done
