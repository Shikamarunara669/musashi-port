#!/bin/bash
# Runs the paraLLEl-GS sandbox test through MoltenVK (log: pgs_run.txt).
C="$(cd "$(dirname "$0")" && pwd)"
exec > "$C/pgs_run.txt" 2>&1
cd $HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs/build/sandbox || exit 1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_LOG_LEVEL=3
export MVK_CONFIG_FAST_MATH_ENABLED=0
perl -e 'alarm 60; exec @ARGV' ./parallel-gs-sandbox; echo "exit=$?"
ls -la /tmp/test.gs
