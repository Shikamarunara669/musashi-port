#!/bin/bash
# Interactive play: no pad script, no frame dumps, no auto-stop. Log: console/play.log
C="$HOME/Musashi Port/console"
RUNNER="$HOME/PS2Recomp/out/release/ps2xRuntime/ps2EntryRunner"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:$PATH"
export PS2X_CD_IMAGE="$HOME/Downloads/Musashi - Samurai Legend (USA).iso"
export PS2X_PERF_LOG=1 PS2X_VU_COMPILED=1 PS2X_MTVU=1 PS2X_GS_PGS=1 PS2X_SIF_HWALIGN=1
export PS2X_GS_STRIPS=1 PS2X_GS_ROWLOCAL=1 PS2X_GS_TIGHT_SPANS=1 PS2X_GS_GPU=1
export GRANITE_VULKAN_LIBRARY=/opt/homebrew/lib/libMoltenVK.dylib
export MVK_CONFIG_FAST_MATH_ENABLED=0 MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1
export PS2X_RAMDUMP="$C/ramdump_missing.bin"
# Light monitoring: a screenshot every 5 s (written in the background) in bot/snap.
mkdir -p "$C/bot/snap"; export PS2X_LIVE_SNAP="$C/bot/snap" PS2X_LIVE_SNAP_EVERY=5
# Recovery: Claude can restore story state (cheats.pnach) or press a button (pad.txt) in the running game.
echo "// none" > "$C/bot/cheats.pnach"; : > "$C/bot/pad.txt"; rm -f "$C/bot/snap/warpreq" "$C/bot/snap/levelreq" "$C/bot/snap/ramreq"
export PS2X_CHEATS="$C/bot/cheats.pnach" PS2X_PAD_LIVE="$C/bot/pad.txt"
unset PS2X_GIF_TRAP PS2X_PAD_SCRIPT PS2X_INPUT_SCRIPT PS2X_SKIP_FMV
pkill -x ps2EntryRunner 2>/dev/null && sleep 2
(cd "$C/disc" && zip -qr "$C/saves/backups/mc0-$(date +%Y%m%d-%H%M%S).zip" mc0)
cd "$HOME/Musashi Port"
[ -f "$C/play.log" ] && mv "$C/play.log" "$C/play_prev.log"
echo "play started $(date)" > "$C/play.log"
caffeinate -d "$RUNNER" "$C/disc/SLUS_209.83" >> "$C/play.log" 2>&1
echo "play ended $(date) exit=$?" >> "$C/play.log"
