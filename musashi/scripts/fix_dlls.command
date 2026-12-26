#!/bin/bash
# Recompile the runs given in .dll_runs, build, start the game with bot.command. Log: fix_dlls.txt
C="$HOME/Musashi Port/console"; PS2="$HOME/PS2Recomp"; BUILD="$PS2/out/release"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
caffeinate -dims -w $$ &
exec > "$C/fix_dlls.txt" 2>&1
date; bash "$HOME/Musashi Port/console/stop.command"
for k in $(cat "$C/.dll_runs"); do
  "$BUILD/ps2xRecomp/ps2_recomp" "$C/SLUS-20983.run$k.toml" > "$C/recompileF.log" 2>&1; rc=$?
  echo "run $k: ps2_recomp exit $rc $(date +%T)"; [ $rc -eq 0 ] || { tail -3 "$C/recompileF.log"; echo STOP; exit 1; }
  python3 "$C/tools/dll_build.py" gather "$C" $k "$PS2/ps2xRuntime/src/dlls" || { echo STOP gather; exit 1; }
done
python3 "$C/tools/dll_build.py" select "$C" "$PS2/ps2xRuntime/src/runner/menudll_b.cpp" || { echo STOP select; exit 1; }
s=$(date +%s)
cmake --build "$BUILD" --target ps2EntryRunner > "$C/build.log" 2>&1; rc=$?
echo "build exit $rc in $(( $(date +%s) - s ))s" | tee -a "$C/build.log"
[ $rc -eq 0 ] || exit 1
exec bash "$C/bot_prof.command"
