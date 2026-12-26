#!/bin/bash
# Regression runs (/console-tester run.py). Every run is time-boxed and killed by run.py.
# R1 boot -> title, R2 in game (Continue -> warp-in -> 2 min walk) with fps check, R3 soak 3x menu.
WS="$HOME/Musashi Port"; C="$WS/console"
RUNNER="$HOME/PS2Recomp/out/release/ps2xRuntime/ps2EntryRunner"
ELF="$C/disc/SLUS_209.83"
cd "$WS" || exit 1
exec > >(tee "$C/regress_out.txt") 2>&1
echo "regress started $(date)"
( while kill -0 $$ 2>/dev/null; do caffeinate -u -t 25; done ) > /dev/null 2>&1 &
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_SKIP_FMV=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
RUN="python3 console/tools/run.py"
MENU="20:start:0.3,27:cross:0.3,31:cross:0.3,35:cross:0.3,39:cross:0.3,43:cross:0.3"
WALK="$MENU,55:lup:12,68:lright:4,73:lup:15,89:square:0.3,90:square:0.3,92:lleft:6,99:lup:20,120:ldown:8,129:lup:25"

echo; echo "== R1 boot -> title"
PS2X_PAD_SCRIPT="$MENU" $RUN boot --runner "$RUNNER" --elf "$ELF" --seconds 45 --tail-chars 800 \
  --expect "ELF file loaded" --expect "opening movie over" --until-expect
cp console/runs/latest.log console/runs/R1.log

echo; echo "== R2 in game, 150 s"
PS2X_PAD_SCRIPT="$WALK" $RUN boot --runner "$RUNNER" --elf "$ELF" --seconds 150 --tail-chars 800 \
  --expect "t=43.* press mask=0x4000" --expect "guest_vps"
cp console/runs/latest.log console/runs/R2.log
echo "R2 guest_vps samples:"; grep -oE "guest_vps=[0-9.]+" console/runs/R2.log | cut -d= -f2 | tr '\n' ' '; echo
grep -oE "guest_vps=[0-9.]+" console/runs/R2.log | cut -d= -f2 | tail -n +4 | sort -n | head -1 | sed 's/^/R2 min after load: /'
python3 console/tools/triage.py scan console/runs/R2.log --map console/functions.csv 2>&1 | head -30

echo; echo "== R3 soak 3 x 50 s (menu -> load)"
PS2X_PAD_SCRIPT="$MENU" $RUN soak --runner "$RUNNER" --elf "$ELF" --runs 3 --seconds 50 2>&1 | tail -25

echo; echo "== Finished. $(date)"
