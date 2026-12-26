#!/bin/bash
# Compiles console/shader_work/ubershader.comp and A/B times it against the built-in SPIR-V on the replay.
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
export UBER_COMPILE="${UBER_COMPILE:-new PGS_NO_EAGER_RESOLVE}" UBER_VARIANTS="${UBER_VARIANTS:-new PGS_NO_EAGER_RESOLVE new PGS_NO_EAGER_RESOLVE}"
exec > "$C/uber_test.txt" 2>&1
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head
sed "1a\\
#extension GL_GOOGLE_include_directive : require
" "$C/shader_work/ubershader.comp" > "$P/gs/shaders/_uber_tmp.comp"
cp "$C/shader_work/uber_loop.h" "$P/gs/shaders/uber_loop.h"
for D in ${UBER_COMPILE:-new PGS_NO_EAGER_RESOLVE}; do
  DEF=; [ "$D" != new ] && DEF="-D$D"
  "$G" -V --target-env vulkan1.1 -DFEEDBACK_COLOR=0 -DFEEDBACK_DEPTH=0 $DEF -I"$P/gs/shaders" -I"$P/Granite/assets/shaders/inc" -o "$C/uber_$D.spv" "$P/gs/shaders/_uber_tmp.comp" 2>&1 | grep -i "error" | head -10
done
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
mkdir -p "$C/rp_game"
for UBER_STREAM in pgs_warp pgs_walk pgs_game; do for V in ${UBER_VARIANTS:-new PGS_NO_EAGER_RESOLVE new PGS_NO_EAGER_RESOLVE}; do echo "== $UBER_STREAM $V"; X=
[ $V != builtin ] && X="$C/uber_$V.spv"
env ${X:+PGS_UBER_SPV="$X"} perl -e 'alarm 90; exec @ARGV' "$BIN" "$C/${UBER_STREAM:-pgs_warp}.bin" "$C/rp_game" 50 0 2>&1 > "$C/uber_$V.log" 2>&1; grep "^vsync 1[05]0\|^vsync 200\|rror" "$C/uber_$V.log"; tail -2 "$C/uber_$V.log" | head -1; done; done
