#!/bin/bash
# Build, then sit on the title screen with PS2X_OVERLAY_TEST: the overlay opens itself and screenshots go to console/overlay_shots.
C="$HOME/Musashi Port/console"; BUILD="$HOME/PS2Recomp/out/release"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_SKIP_FMV=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
exec > >(tee "$C/overlay_test_run.txt") 2>&1
date
caffeinate -i cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1; rc=$?
echo "build exit $rc errors $(grep -c ' error: ' "$C/build.log")"
[ $rc -eq 0 ] || { grep -m10 ' error: ' "$C/build.log" | cut -c1-260; exit 1; }
mkdir -p "$C/overlay_shots"; rm -f "$C/overlay_shots/"*.png 2>/dev/null
export PS2X_OVERLAY_TEST="$C/overlay_shots"
unset PS2X_PAD_SCRIPT
cd "$HOME/Musashi Port"
python3 console/tools/run.py boot --runner "$BUILD/ps2xRuntime/ps2EntryRunner" --elf "$C/disc/SLUS_209.83" --seconds 40 --tail-chars 600 \
  --expect "overlay-test\] step 10"  --until-expect
grep -E "overlay-test|\[settings\]|\[pgs\] SSAA" console/runs/latest.log | head -20
date
# 2) 2x internal resolution (4x SSAA) in game: Continue -> walk, fps + frame dumps.
printf 'display_mode = windowed\nresolution = 960x720\ninternal_resolution = 2\nssaa = 4\naspect = 4:3\nfilter = smooth\nvsync = 1\nfps_counter = 1\n' > "$C/disc/ps2x_settings.ini"
unset PS2X_OVERLAY_TEST
mkdir -p "$C/frames_ss"; rm -f "$C/frames_ss/"*.ppm 2>/dev/null
export PS2X_MOVIE_DUMP="$C/frames_ss" PS2X_MOVIE_DUMP_EVERY=600
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3,55:lup:12,68:lright:4,73:lup:15,89:square:0.3,90:square:0.3,92:lleft:6,99:lup:20"
python3 console/tools/run.py boot --runner "$BUILD/ps2xRuntime/ps2EntryRunner" --elf "$C/disc/SLUS_209.83" --seconds 120 --tail-chars 300 --expect "guest_vps"
cp console/runs/latest.log console/runs/SS4.log
grep -E "\[pgs\] SSAA|\[settings\]|image=" console/runs/SS4.log | head -5 | cut -c1-200
echo "SS4 guest_vps:"; grep -oE "guest_vps=[0-9.]+" console/runs/SS4.log | cut -d= -f2 | tr '\n' ' '; echo
printf 'display_mode = windowed\nresolution = 960x720\ninternal_resolution = 1\nssaa = 1\naspect = 4:3\nfilter = smooth\nvsync = 1\nfps_counter = 0\n' > "$C/disc/ps2x_settings.ini"
date
