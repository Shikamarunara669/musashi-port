#!/bin/bash
# Fetches paraLLEl-GS (LGPLv3+) at the tested commit and applies this project's changes to it.
set -e
here="$(cd "$(dirname "$0")" && pwd)"; dst="$here/../../third_party/parallel-gs"
[ -e "$dst" ] && { echo "$dst already exists"; exit 1; }
git clone https://github.com/Arntzen-Software/parallel-gs "$dst"
cd "$dst"; git checkout e687f14
git submodule update --init Granite
(cd Granite && git submodule update --init third_party/volk third_party/khronos/vulkan-headers && git apply --whitespace=nowarn "$here/granite.patch")
git apply --whitespace=nowarn "$here/parallel-gs.patch"
cp -R "$here/new/." .
echo "paraLLEl-GS is ready"
