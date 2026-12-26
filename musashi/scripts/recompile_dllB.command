#!/bin/bash
# Recompiles the boot ELF + MenuDLL as loaded at 0x9f7cd0 (Continue path) into console/outputB (recompiler only).
C="$HOME/Musashi Port/console"
BUILD="$HOME/PS2Recomp/out/release"
exec > >(tee "$C/recompile_dllB_run.txt") 2>&1
date
mkdir -p "$C/outputB"
"$BUILD/ps2xRecomp/ps2_recomp" "$C/SLUS-20983.dllB.toml" > "$C/recompileB.log" 2>&1
echo "ps2_recomp exit code: $?"
date
