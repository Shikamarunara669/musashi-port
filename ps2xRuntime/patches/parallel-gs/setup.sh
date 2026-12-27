#!/bin/bash
# Fetches paraLLEl-GS (LGPLv3+) at the tested commit and applies this project's changes to it.
set -e
here="$(cd "$(dirname "$0")" && pwd)"; dst="$here/../../third_party/parallel-gs"
[ -e "$dst/.ready" ] && { echo "paraLLEl-GS is already there"; exit 0; }
[ -e "$dst" ] && { echo "$dst exists but is not complete: delete it and start again"; exit 1; }
# Git for Windows may turn line ends into CR LF on checkout: the patches need them as they are.
plain() { git config core.autocrlf false; git config core.eol lf; git rm -rq --cached . ; git reset -q --hard "$1"; }
git clone -q -c core.autocrlf=false -c core.eol=lf https://github.com/Arntzen-Software/parallel-gs "$dst"
cd "$dst"; git checkout -q e687f14
git submodule update --init Granite
(cd Granite && plain HEAD && git submodule update --init third_party/volk third_party/khronos/vulkan-headers && git apply --whitespace=nowarn "$here/granite.patch")
git apply --whitespace=nowarn "$here/parallel-gs.patch"
cp -R "$here/new/." .
touch .ready
echo "paraLLEl-GS is ready"
