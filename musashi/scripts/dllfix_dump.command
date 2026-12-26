#!/bin/bash
# Build, then sit on the title screen with PS2X_OVERLAY_TEST: the overlay opens itself and screenshots go to console/overlay_shots.
C="$HOME/Musashi Port/console"; BUILD="$HOME/PS2Recomp/out/release"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_SKIP_FMV=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
exec > >(tee "$C/dllfix_run.txt") 2>&1
date
caffeinate -i cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1; rc=$?
echo "build exit $rc errors $(grep -c ' error: ' "$C/build.log")"
[ $rc -eq 0 ] || { grep -m10 ' error: ' "$C/build.log" | cut -c1-260; exit 1; }
cd "$HOME/Musashi Port"
export PS2X_RAMDUMP="$C/ramdump_fixed.bin"
rm -f "$C/ramdump_fixed.bin"
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
python3 console/tools/run.py boot --runner "$BUILD/ps2xRuntime/ps2EntryRunner" --elf "$C/disc/SLUS_209.83" --seconds 60 --tail-chars 300 --expect "missing-target" --until-expect
grep -E "\[dll\]|missing-target|ramdump\]" console/runs/latest.log | cut -c1-200 | head
date
