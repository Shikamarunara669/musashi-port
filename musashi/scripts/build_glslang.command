#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
T=$HOME/PS2Recomp/tools_ext
exec > "$C/build_glslang.txt" 2>&1
export PATH=/opt/homebrew/bin:$PATH
mkdir -p "$T"; cd "$T"
date
[ -d glslang ] || git clone --depth 1 https://github.com/KhronosGroup/glslang.git 2>&1 | tail -2
cmake -S glslang -B glslang/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DENABLE_GLSLANG_BINARIES=ON 2>&1 | tail -3
ninja -C glslang/build glslang-standalone 2>&1 | grep -E "error|FAILED" | head
find glslang/build -name glslang -type f -perm +111
date; echo DONE
