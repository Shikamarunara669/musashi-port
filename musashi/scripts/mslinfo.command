#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/mslinfo.txt" 2>&1
clang -fobjc-arc -framework Foundation -framework Metal -o "$C/tools/mslinfo" "$C/tools/mslinfo.m" 2>&1 | grep error
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
for V in ${MSL_VARIANTS:-new ABL_STRIPALL ABL_NOATE ABL_NOTEX PGS_NO_OPT_TRILOOP ABL_NOTRI}; do
  D="$C/mvk_dump_$V"; rm -rf "$D"; mkdir -p "$D"
  X=; [ $V != builtin ] && X="$C/uber_$V.spv"
  [ $V = builtin ] && export PGS_UBER_BUILTIN=1 || unset PGS_UBER_BUILTIN
  env ${X:+PGS_UBER_SPV="$X"} MVK_CONFIG_SHADER_DUMP_DIR="$D" perl -e 'alarm 60; exec @ARGV' "$BIN" "$C/pgs_warp.bin" "$C/rp_game" 50 8 > /dev/null 2>&1
  F=$(grep -l "VARIANT_FLAGS_tmp \[\[function_constant(5)\]\]" "$D"/*.metal 2>/dev/null | head -1)
  [ -z "$F" ] && F=$(grep -l "function_constant(5)" $(ls -S "$D"/*.metal) 2>/dev/null | head -1)
  echo "== $V $(basename "$F") $(wc -c < "$F")"
  for fl in 0 136; do echo -n "flags $fl: "; "$C/tools/mslinfo" "$F" main0 0=0 1=0 2=0 3=10 4=4194303 5=$fl 6=0 7=0 2>&1 | tail -1; done
done
