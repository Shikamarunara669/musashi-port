#!/bin/bash
# Recompile MenuDLL at the fixed address, put it in the runner (menudll_b.cpp), build, then a menu-only test to in-game.
C="$HOME/Musashi Port/console"; PS2="$HOME/PS2Recomp"; BUILD="$PS2/out/release"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
exec > >(tee "$C/recompile_dllF_run.txt") 2>&1
date
R=$(python3 "$C/tools/prep_dllF.py" "$C" | tee /dev/stderr | grep '^RANGE') || { echo STOP prep; exit 1; }
set -- $R
mkdir -p "$C/outputF"
"$BUILD/ps2xRecomp/ps2_recomp" "$C/SLUS-20983.dllF.toml" > "$C/recompileF.log" 2>&1; echo "ps2_recomp exit $?"
python3 "$C/tools/make_menudll_f.py" "$C/outputF" "$C/menudll_f.new.cpp" $2 $3 $4 _ovF || { echo STOP make; exit 1; }
cp "$PS2/ps2xRuntime/src/runner/menudll_b.cpp" "$C/backups/menudll_b.cpp.pre_fixed" 2>/dev/null
cp "$C/menudll_f.new.cpp" "$PS2/ps2xRuntime/src/runner/menudll_b.cpp"
caffeinate -i cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1; rc=$?
echo "build exit $rc errors $(grep -c ' error: ' "$C/build.log")"
[ $rc -eq 0 ] || { grep -m8 ' error: ' "$C/build.log" | cut -c1-240; exit 1; }
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_SKIP_FMV=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
cd "$HOME/Musashi Port"
unset PS2X_RAMDUMP
export PS2X_PAD_SCRIPT="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3,70:start:0.3,78:start:0.3"
python3 console/tools/run.py boot --runner "$BUILD/ps2xRuntime/ps2EntryRunner" --elf "$C/disc/SLUS_209.83" --seconds 95 --tail-chars 300 --expect "guest_vps"
grep -E "\[dll\]|missing-target|patched-jal" console/runs/latest.log | cut -c1-200 | head
grep "mscene\] globals" console/runs/latest.log | sed -E 's/.*de48=([0-9a-f]+).*/\1/' | uniq -c | tr '\n' ' '; echo
grep -oE "guest_vps=[0-9.]+" console/runs/latest.log | tail -6 | tr '\n' ' '; echo
date
