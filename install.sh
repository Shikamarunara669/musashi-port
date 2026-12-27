#!/bin/bash
# Builds Musashi: Samurai Legend from your own disc image, on Linux and on Apple Silicon Macs. See INSTALL.md.
#   ./install.sh "/path/to/Musashi.iso"
cd "$(dirname "$0")" || exit 1
REPO="$PWD"; OUT="$REPO/out"; LOG="$OUT/install.log"; GAME="$OUT/Musashi"; OS="$(uname -s)"
stop() { echo; echo "STOPPED: $1"; [ -f "$LOG" ] && echo "Details: $LOG"; exit 1; }
[ $# -eq 1 ] || { echo "Usage: ./install.sh \"/path/to/Musashi.iso\""; exit 1; }
[ -f "$1" ] || { echo "There is no such file: $1"; exit 1; }
ISO="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
case "$REPO" in *" "*) stop "The path of this folder has a space in it ($REPO). Move the folder, for example to $HOME/musashi-port.";; esac
[ "$OS" = Darwin ] && export PATH="/opt/homebrew/bin:$PATH"

need=""
for t in git cmake ninja python3 pkg-config; do command -v $t > /dev/null || need="$need $t"; done
if [ "$OS" = Darwin ]; then
  [ "$(uname -m)" = arm64 ] || stop "Only Macs with Apple Silicon (M1 or newer) are supported."
  xcode-select -p > /dev/null 2>&1 || need="$need (Apple's command line tools: xcode-select --install)"
  command -v brew > /dev/null || stop "Homebrew is missing: https://brew.sh"
  VK="$(brew --prefix)/lib/libMoltenVK.dylib"; [ -f "$VK" ] || need="$need molten-vk"
  CC=clang; CXX=clang++
else
  CC=""; for v in "" -21 -20 -19 -18 -17; do command -v clang++$v > /dev/null && [ "$(clang++$v -dumpversion | cut -d. -f1)" -ge 17 ] && { CC=clang$v; CXX=clang++$v; break; }; done
  [ -n "$CC" ] || need="$need clang(17 or newer)"
  for l in x11 xrandr xinerama xcursor xi gl; do pkg-config --exists $l 2> /dev/null || need="$need $l"; done
fi
for l in libavcodec libavformat libavutil libswresample libswscale; do pkg-config --exists $l 2> /dev/null || need="$need $l"; done
[ -z "$need" ] || stop "Something is missing:$need. Step 1 in INSTALL.md has the command that installs it."
mkdir -p "$OUT"; free=$(df -Pk "$OUT" | awk 'NR==2 {print int($4/1048576)}'); [ "$free" -ge 8 ] || stop "Only $free GB are free here, 8 are needed."
echo "started $(date), $CXX" > "$LOG"

echo "1/5 Recompiler"
FLAGS="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=$CC -DCMAKE_CXX_COMPILER=$CXX -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_SCCACHE=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF"
{ cmake -S . -B "$OUT/recomp" $FLAGS -DPS2X_BUILD_RUNTIME=OFF && ninja -C "$OUT/recomp" ps2_recomp; } >> "$LOG" 2>&1 || stop "The recompiler did not build."
echo "2/5 Your disc is turned into code (about 5 minutes)"
if [ ! -f "$OUT/.disc_done" ]; then
  python3 musashi/tools/from_disc.py "$ISO" --recomp "$OUT/recomp/ps2xRecomp/ps2_recomp" 2>&1 | tee -a "$LOG" | sed 's/^/      /'; [ "${PIPESTATUS[0]}" = 0 ] || stop "The disc could not be converted."
  touch "$OUT/.disc_done"
fi
echo "3/5 Renderer (paraLLEl-GS)"
bash ps2xRuntime/patches/parallel-gs/setup.sh >> "$LOG" 2>&1 || stop "paraLLEl-GS could not be fetched."
echo "4/5 The game itself: the long part, 10 minutes to over an hour"
cmake -S . -B "$OUT/game" $FLAGS -DPS2X_BUILD_RECOMP=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF >> "$LOG" 2>&1 || stop "Configuring failed."
ninja -C "$OUT/game" ps2EntryRunner 2>&1 | tee -a "$LOG" | grep --line-buffered -oE '^\[[0-9]+/[0-9]+\]' | awk '{printf "\r      %s   ", $0; fflush()}'
[ "${PIPESTATUS[0]}" = 0 ] || stop "The build ended with an error."
echo; echo "5/5 Putting it together"
mkdir -p "$GAME"
if [ "$OS" = Darwin ]; then
  A="$GAME/Musashi.app"; rm -rf "$A"; mkdir -p "$A/Contents/MacOS" "$A/Contents/Frameworks" "$A/Contents/Resources"
  cp "$OUT/game/ps2xRuntime/ps2EntryRunner" "$A/Contents/MacOS/Musashi"; cp "$VK" "$A/Contents/Frameworks/libMoltenVK.dylib"
  sed -n '/^<?xml/,/^<\/dict>/p' "musashi/mac/Build Musashi.command" > "$A/Contents/Info.plist"
  codesign --force --deep -s - "$A" >> "$LOG" 2>&1 || stop "The app could not be signed."
  echo "Done: $A"
else
  cp "$OUT/game/ps2xRuntime/ps2EntryRunner" "$GAME/Musashi.new" && mv -f "$GAME/Musashi.new" "$GAME/Musashi" || stop "The program could not be copied."
  echo "Done: $GAME/Musashi"
fi
echo "Start it and give it your disc image once more. $OUT/game and $OUT/recomp can be deleted."
echo "Keep the program to yourself: it contains code made from the game."
