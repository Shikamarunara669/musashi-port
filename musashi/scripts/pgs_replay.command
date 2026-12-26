#!/bin/bash
# Builds the headless paraLLEl-GS replayer and replays console/pgs_stream.bin. Log: pgs_replay.txt, frames: pgs_replay/
C="$(cd "$(dirname "$0")" && pwd)"
P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
exec > "$C/pgs_replay.txt" 2>&1
date
/opt/homebrew/bin/cmake -S "$P" -B "$P/build" >/dev/null 2>&1
/opt/homebrew/bin/ninja -C "$P/build" pgs-replay 2>&1 | grep -E "error|FAILED" | head -30
BIN=$(find "$P/build" -name pgs-replay -type f -perm +111 | head -1)
echo "binary: $BIN"
mkdir -p "$C/pgs_replay"
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_LOG_LEVEL=2 ${PGS_ENV}
for V in "PGS_EVERY=25"; do echo "== $V"; env $V perl -e 'alarm 240; exec @ARGV' "$BIN" "$C/pgs_stream.bin" "$C/pgs_replay" 25 0 2>&1 | grep -v "Stalled\|INFO\|WARN" | head -60; done
echo "exit=$?"
date
