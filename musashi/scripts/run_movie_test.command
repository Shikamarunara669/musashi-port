#!/bin/bash
# Double-click launcher. If console/.do_dll_recompile exists, runs the overlay recompile (recompile_dll.command,
# which also plays the test at the end) once and removes the flag; otherwise rebuilds and runs movie_test.sh.
C="$HOME/Musashi Port/console"
# Only one run at a time (a double click can start two).
if ! mkdir "$C/.run_lock" 2>/dev/null; then echo "Another run is active; this window can be closed."; exit 0; fi
trap 'rmdir "$C/.run_lock"' EXIT
if [ -f "$C/.do_script" ]; then
  # One-shot setup job: runs the script named in .do_script (relative to console/) instead of the test.
  job="$(cat "$C/.do_script")"; mv "$C/.do_script" "$C/.do_script.done"
  bash "$C/$job"
elif [ -f "$C/.do_dll_recompile" ]; then
  mv "$C/.do_dll_recompile" "$C/.do_dll_recompile.done"
  bash "$C/recompile_dll.command"
else
  bash "$C/movie_test.sh"
fi
echo
echo "Finished. You can close this window."
