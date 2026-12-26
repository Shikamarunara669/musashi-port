#!/bin/bash
# Recompile the boot ELF merged with the DLL overlays (disc/SLUS_209.83.dll, made by tools/add_overlay.py),
# copy into the runner, rebuild, then run movie_test.sh without rebuilding.
WS="$HOME/Musashi Port"
C="$WS/console"
PS2="$HOME/PS2Recomp"
BUILD="$PS2/out/release"
exec > >(tee "$C/recompile_dll_run.txt") 2>&1
echo "recompile_dll started $(date)"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
echo "== 0/3 build the recompiler"
cmake --build "$BUILD" --target ps2_recomp > "$C/build_recomp.log" 2>&1 || { tail -20 "$C/build_recomp.log" | cut -c1-240; echo "STOP: recompiler build failed"; exit 1; }
echo "== 1/3 recompile"
"$BUILD/ps2xRecomp/ps2_recomp" "$C/SLUS-20983.dll.toml" > "$C/recompile.log" 2>&1
rc=$?
awk '/PS2Recomp report/{p=1} p' "$C/recompile.log" | sed -n '1,12p' | cut -c1-160
echo "ps2_recomp exit code: $rc"
[ $rc -eq 0 ] || { echo "STOP: recompile failed"; exit 1; }
echo "== 2/3 copy + build (about 10-15 min)"
rsync -rc --include='*.cpp' --exclude='*' "$C/output/" "$PS2/ps2xRuntime/src/runner/" || exit 1
# rsync -c: an unchanged header keeps its mtime (a cp would rebuild every runner file).
rsync -c "$C/output/ps2_recompiled_functions.h" "$C/output/ps2_recompiled_stubs.h" "$PS2/ps2xRuntime/include/" || exit 1
caffeinate -i cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1
rc=$?
echo "build exit code: $rc, errors: $(grep -c ' error: \|fatal error' "$C/build.log")"
[ $rc -eq 0 ] || { grep -m5 ' error: ' "$C/build.log" | cut -c1-240; echo "STOP: build failed"; exit 1; }
echo "== 3/3 run"
bash "$C/movie_test.sh" skip
echo "== recompile_dll finished"
