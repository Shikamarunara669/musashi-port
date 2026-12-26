#!/bin/bash
# Clones paraLLEl-GS (Vulkan compute PS2 GS, LGPLv3+), builds its library + sandbox test, and runs the sandbox
# on this Mac through MoltenVK to see whether it initializes. Log: pgs_probe.txt
C="$(cd "$(dirname "$0")" && pwd)"
T="$HOME/PS2Recomp/ps2xRuntime/third_party"
exec > "$C/pgs_probe.txt" 2>&1
date
cd "$T" || exit 1
if [ ! -d parallel-gs/.git ]; then
  git clone --depth 1 https://github.com/Arntzen-Software/parallel-gs parallel-gs || exit 1
fi
cd parallel-gs || exit 1
git submodule update --init --depth 1 Granite || exit 1
(cd Granite && git submodule update --init --depth 1 third_party/volk third_party/khronos/vulkan-headers) || exit 1
echo "== cmake"
/opt/homebrew/bin/cmake -S . -B build -G Ninja -DPARALLEL_GS_STANDALONE=ON -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_MAKE_PROGRAM=/opt/homebrew/bin/ninja 2>&1 | tail -15
echo "== build"
/opt/homebrew/bin/ninja -C build parallel-gs-sandbox 2>&1 | grep -E "error|warning: unused|FAILED|Linking" | head -40
echo "== run"
cd build/sandbox 2>/dev/null || cd build
ls -la
export DYLD_LIBRARY_PATH=/opt/homebrew/lib
export MVK_CONFIG_LOG_LEVEL=2
BIN=$(find .. -name parallel-gs-sandbox -type f -perm +111 | head -1)
echo "binary: $BIN"
perl -e 'alarm 60; exec @ARGV' "$BIN"; echo "exit=$?"
date
