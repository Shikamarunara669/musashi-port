#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/build_slangmosh.txt" 2>&1
export PATH=/opt/homebrew/bin:$PATH
date
cmake -S "$P" -B "$P/build_tools" -G Ninja -DCMAKE_BUILD_TYPE=Release -DGRANITE_VULKAN_SHADER_MANAGER_RUNTIME_COMPILER=ON -DGRANITE_VULKAN_SPIRV_CROSS=ON -DGRANITE_TOOLS=ON -DGRANITE_SHADER_COMPILER_OPTIMIZE=ON 2>&1 | tail -5
ninja -C "$P/build_tools" slangmosh 2>&1 | grep -E "error|FAILED|Linking" | tail -20
ls -la "$P/build_tools/Granite/slangmosh/slangmosh" "$P/build_tools/slangmosh" 2>&1; find "$P/build_tools" -name slangmosh -type f -perm +111
date; echo DONE
