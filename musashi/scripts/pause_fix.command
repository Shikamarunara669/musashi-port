#!/bin/bash
# Recompile boot ELF + MenuDLL (Continue base) incl. the pre-image code at 0x9e7780, regenerate menudll_b.cpp, build, play.
C="$HOME/Musashi Port/console"; PS2="$HOME/PS2Recomp"; BUILD="$PS2/out/release"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
exec > >(tee "$C/pause_fix_run.txt") 2>&1
date
rm -rf "$C/outputB.new" 2>/dev/null; mkdir -p "$C/outputB"
"$BUILD/ps2xRecomp/ps2_recomp" "$C/SLUS-20983.dllB.toml" > "$C/recompileB.log" 2>&1; echo "ps2_recomp exit $?"
awk '/PS2Recomp report/{p=1} p' "$C/recompileB.log" | sed -n '1,10p' | cut -c1-160
python3 "$C/tools/make_menudll_b.py" "$C/outputB" "$C/menudll_b.new.cpp" || { echo STOP make; exit 1; }
cp "$C/menudll_b.new.cpp" "$PS2/ps2xRuntime/src/runner/menudll_b.cpp"
caffeinate -i cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1; rc=$?
echo "build exit $rc errors $(grep -c ' error: ' "$C/build.log")"
[ $rc -eq 0 ] || { grep -m8 ' error: ' "$C/build.log" | cut -c1-240; exit 1; }
date
exec bash "$C/play.command"
