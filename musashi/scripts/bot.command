#!/bin/bash
# Bot run: the game with live input (console/bot/pad.txt), a window screenshot every second (console/bot/snap),
# and every detector on. Stopped by stop.command. Log: console/bot/run.log. Backs up the memory card first.
C="$HOME/Musashi Port/console"; B="$C/bot"
RUNNER="$HOME/PS2Recomp/out/release/ps2xRuntime/ps2EntryRunner"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
bash "$C/stop.command"
if pgrep -x ps2EntryRunner >/dev/null; then echo "The user's own game is running: test not started."; echo busy > "$B/busy"; exit 1; fi
mkdir -p "$B/snap" "$C/saves/backups" "$C/gstrap"
(cd "$C/disc" && zip -qr "$C/saves/backups/mc0-$(date +%Y%m%d-%H%M%S).zip" mc0)
rm -f "$B/snap/"*.png "$B/snap/latest"; : > "$B/pad.txt"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_SKIP_FMV=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
export PS2X_RAMDUMP="$C/ramdump_missing.bin" PS2X_CHAIN_LOG=1
export PGS_CONTENT_LOG=1
[ -f "$C/.tex_dump" ] && export PGS_TEX_DUMP="$C/texdump"
export PS2X_CHEATS="$B/cheats.pnach"
export PS2X_PAD_LIVE="$B/pad.txt" PS2X_LIVE_SNAP="$B/snap" PS2X_LIVE_SNAP_EVERY=2
unset PS2X_PAD_SCRIPT PS2X_INPUT_SCRIPT
[ -f "$C/.fg_force" ] && export PS2X_FG_FORCE=1
cd "$HOME/Musashi Port"
[ -f "$B/run.log" ] && mv "$B/run.log" "$B/run_prev.log"
echo "bot started $(date)" > "$B/run.log"
"$RUNNER" "$C/disc/SLUS_209.83" >> "$B/run.log" 2>&1
echo "bot ended $(date) exit=$?" >> "$B/run.log"
