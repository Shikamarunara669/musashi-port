#!/bin/bash
# Builds "Musashi.app" on an Apple Silicon Mac. Double-click it once; it takes 10 to 30 minutes.
# Needs: Apple's command line tools and Homebrew with cmake, ninja, pkg-config and molten-vk.
cd "$(dirname "$0")" || exit 1
ROOT="$PWD"; F="$ROOT/build files"; LOG="$ROOT/build.log"; W="$HOME/Library/Caches/MusashiBuild"
export PATH="/opt/homebrew/bin:/opt/homebrew/sbin:/usr/local/bin:$PATH"
stop() { echo; echo "$1"; echo "$1" >> "$LOG"; echo "You can close this window."; exit 1; }
echo "started $(date)" > "$LOG"
echo "Building Musashi for this Mac. Keep this window open."
xcode-select -p >/dev/null 2>&1 || { xcode-select --install; stop "Install Apple's command line tools in the window that just opened, then double-click this file again."; }
command -v brew >/dev/null || stop "Homebrew is missing. Install it from https://brew.sh, then double-click this file again."
need=""
for t in cmake ninja; do command -v $t >/dev/null || need="$need $t"; done
command -v pkg-config >/dev/null || need="$need pkgconf"
VK="$(brew --prefix)/lib/libMoltenVK.dylib"
[ -f "$VK" ] || need="$need molten-vk"
if [ -n "$need" ]; then
  echo "Missing:$need"
  read -r -p "Install these with Homebrew now? (y/n) " a
  case "$a" in [yY]*) brew install $need || stop "Homebrew could not install them.";; *) stop "Nothing was changed.";; esac
fi
# The compiler works in a folder without spaces in its name.
mkdir -p "$W"
echo "1/4 Preparing the files"
if [ "$F/code.tar.xz" -nt "$W/.unpacked" ]; then
  tar -xf "$F/code.tar.xz" -C "$W" || stop "Unpacking failed (is the disk full? 6 GB are needed)."
  touch "$W/.unpacked"
fi
J=$(sysctl -n hw.ncpu)
if [ ! -f "$W/ff/lib/libavcodec.a" ]; then
  echo "2/4 Building the video decoder"
  mkdir -p "$W/ffb" && cd "$W/ffb" || exit 1
  { sh ../deps/ffmpeg/configure --prefix="$W/ff" --enable-static --disable-shared --enable-pic --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network --disable-avdevice --disable-avfilter --disable-postproc --enable-decoder=mpeg2video,mpeg1video --enable-parser=mpegvideo --enable-swscale --enable-swresample && make -j$J install; } >> "$LOG" 2>&1 || stop "The video decoder did not build. See build.log."
fi
echo "3/4 Building the game (this is the long part)"
cd "$W" || exit 1
PKG_CONFIG_LIBDIR="$W/ff/lib/pkgconfig" PKG_CONFIG_PATH="$W/ff/lib/pkgconfig" cmake -S port -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_SCCACHE=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_BUILD_RECOMP=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF \
  -DFETCHCONTENT_SOURCE_DIR_RAYLIB="$W/deps/raylib" -DFETCHCONTENT_SOURCE_DIR_IMGUI="$W/deps/imgui" -DFETCHCONTENT_SOURCE_DIR_RLIMGUI="$W/deps/rlimgui" -DFETCHCONTENT_SOURCE_DIR_SSE2NEON="$W/deps/sse2neon" >> "$LOG" 2>&1 || stop "Configuring failed. See build.log."
ninja -C out ps2EntryRunner 2>&1 | tee -a "$LOG" | grep --line-buffered -oE '^\[[0-9]+/[0-9]+\]' | awk '{printf "\r      %s   ", $0; fflush()}'
[ "${PIPESTATUS[0]}" = 0 ] || stop "The build stopped with an error. See build.log."
echo; echo "4/4 Putting the app together"
A="$W/Musashi.app"; rm -rf "$A"; mkdir -p "$A/Contents/MacOS" "$A/Contents/Frameworks" "$A/Contents/Resources"
cp out/ps2xRuntime/ps2EntryRunner "$A/Contents/MacOS/Musashi"
cp "$VK" "$A/Contents/Frameworks/libMoltenVK.dylib"
if I="$ROOT/textures/menu/icon.png"; [ -f "$I" ]; then
  S="$W/icon.iconset"; rm -rf "$S"; mkdir "$S"
  for s in 16 32 128 256 512; do sips -z $s $s "$I" --out "$S/icon_${s}x${s}.png"; sips -z $((s*2)) $((s*2)) "$I" --out "$S/icon_${s}x${s}@2x.png"; done >> "$LOG" 2>&1
  iconutil -c icns "$S" -o "$A/Contents/Resources/Musashi.icns" >> "$LOG" 2>&1
fi
cat > "$A/Contents/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Musashi</string>
<key>CFBundleDisplayName</key><string>Musashi: Samurai Legend</string>
<key>CFBundleIdentifier</key><string>local.musashi.port</string>
<key>CFBundleExecutable</key><string>Musashi</string>
<key>CFBundleIconFile</key><string>Musashi</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>LSApplicationCategoryType</key><string>public.app-category.games</string>
<key>NSHighResolutionCapable</key><true/>
<key>LSMinimumSystemVersion</key><string>13.0</string>
</dict></plist>
P
codesign --force --deep -s - "$A" >> "$LOG" 2>&1 || stop "Signing failed. See build.log."
rm -rf "$ROOT/Musashi.app"; cp -R "$A" "$ROOT/Musashi.app" || stop "The app could not be copied here."
# Saves of the earlier version, if there are none here yet. The old ones stay where they are.
OLD="$HOME/Musashi Port/console/disc/mc0"
[ -d "$OLD" ] && [ ! -d "$ROOT/disc/mc0" ] && mkdir -p "$ROOT/disc" && cp -R "$OLD" "$ROOT/disc/mc0" && echo "Your saves were copied over."
echo "build exit 0 $(date)" >> "$LOG"
echo "Done: Musashi.app is ready in this folder."
echo "To free 5 GB you can delete $W afterwards."
open -R "$ROOT/Musashi.app"
