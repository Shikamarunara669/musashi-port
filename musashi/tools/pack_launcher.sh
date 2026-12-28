#!/bin/bash
# Puts the downloadable launcher together. Nothing of the game is in it: the last step looks for that and stops if it finds any.
#   pack_launcher.sh <linux|windows|macos> <program> <ps2_recomp> <python .tar.gz> <ziglang .whl> <out folder> [extra files or folders ...]
# Program: ps2EntryRunner built with -DPS2X_GAME_LIBRARY=ON. Python: astral-sh/python-build-standalone, install_only_stripped.
# Zig: the ziglang package from PyPI. Extra: libraries the program needs beside it (Windows: FFmpeg's and AMD's DLLs; macOS: libMoltenVK.dylib).
set -e
OS=$1; PROG=$2; RECOMP=$3; PY=$4; ZIG=$5; OUT=$6; shift 6
R="$(cd "$(dirname "$0")/../.." && pwd)"; rm -rf "$OUT"; mkdir -p "$OUT"
case $OS in
  linux)   T="$OUT/tools"; ART="$OUT/textures/menu"; DOC="$OUT"; install -Dm755 "$PROG" "$OUT/Musashi"; E="";;
  windows) T="$OUT/tools"; ART="$OUT/textures/menu"; DOC="$OUT"; install -Dm755 "$PROG" "$OUT/Musashi.exe"; E=".exe";;
  macos)   A="$OUT/Musashi.app/Contents"; T="$A/Resources/tools"; ART="$A/Resources/files/textures/menu"; DOC="$OUT"; install -Dm755 "$PROG" "$A/MacOS/Musashi"; mkdir -p "$A/Frameworks"; E="";;
esac
mkdir -p "$T" "$ART" "$DOC/licences"
cp "$R"/ps2xRuntime/launcher/menu/* "$ART/"
for x in "$@"; do [ "$OS" = macos ] && cp -r "$x" "$A/Frameworks/" || cp -r "$x" "$OUT/"; done
install -m755 "$RECOMP" "$T/ps2_recomp$E"
tar xzf "$PY" -C "$T"; (cd "$T/python" && rm -rf include share lib/python3*/{test,idlelib,tkinter,turtledemo,ensurepip,site-packages,lib2to3} lib/{tcl*,tk*,itcl*,thread*,pkgconfig,Tix*} Lib/{test,idlelib,tkinter,turtledemo,ensurepip,site-packages,lib2to3} tcl DLLs/{tcl*,tk*,_tkinter*} bin/{pip*,idle*,pydoc*,2to3*} Scripts)
W=$(mktemp -d); unzip -q "$ZIG" -d "$W"; mkdir -p "$T/zig"; mv "$W"/ziglang/lib "$W"/ziglang/LICENSE "$W/ziglang/zig$E" "$T/zig/"; rm -rf "$W"; chmod 755 "$T/zig/zig$E"
PHONE="! -name generic-musl ! -name aarch64-linux-musl ! -name aarch64-linux-any ! -name any-linux-any"   # for the Android app (make_game.py --target android)
(cd "$T/zig/lib/libc" && rm -rf wasi && case $OS in linux) rm -rf mingw darwin; rm -rf include/any-windows* include/*darwin* include/*macos*;; windows) rm -rf darwin glibc; find include -mindepth 1 -maxdepth 1 ! -name 'any-windows*' ! -name 'x86_64-windows*' $PHONE -exec rm -rf {} +;; macos) rm -rf mingw glibc; find include -mindepth 1 -maxdepth 1 ! -name '*darwin*' ! -name '*macos*' $PHONE -exec rm -rf {} +;; esac)
mkdir -p "$T"/musashi/{tools,config} "$T"/ps2xRuntime/{include/runtime,src/lib/vu}
for f in make_apk make_game from_disc extract_dlls dll_build link_dll add_overlay vu1gen; do cp "$R/musashi/tools/$f.py" "$T/musashi/tools/"; done
cp "$R"/musashi/config/{SLUS-20983.toml,SLUS-20983.dllB.toml,functions.csv.gz} "$T/musashi/config/"
cp -r "$R/ps2xRuntime/gamelib" "$T/ps2xRuntime/"
cp "$R"/ps2xRuntime/include/{ps2_runtime.h,ps2_runtime_macros.h} "$T/ps2xRuntime/include/"
cp "$R"/ps2xRuntime/include/runtime/{ps2_address.h,ps2_memory.h,ps2_vu1.h} "$T/ps2xRuntime/include/runtime/"
cp "$R"/ps2xRuntime/src/lib/vu/{vu1_compiled_common.h,vu1_compiled_v2.h} "$T/ps2xRuntime/src/lib/vu/"
cp "${SSE2NEON:?path of sse2neon.h}" "$T/sse2neon.h"   # Macs with Apple Silicon, and the Android app
mkdir -p "$T/android"; cp "${ANDROID_APP:?the empty app: UNSIGNED=1 android/build-apk.sh}" "$T/android/app.apk"
cp "$R/LICENSE" "$DOC/licences/Musashi port and PS2Recomp (GPL).txt"; cp "$R/ps2xRuntime/third_party/fidelityfx/LICENSE.txt" "$DOC/licences/AMD FidelityFX SDK (MIT).txt"
cp "$R/ps2xRuntime/launcher/licences/"* "$DOC/licences/" 2>/dev/null || true; cp "$T/zig/LICENSE" "$DOC/licences/Zig (MIT).txt"
cp "$R/ps2xRuntime/launcher/Read me - $OS.txt" "$DOC/Read me.txt"
if [ "$OS" = macos ]; then   # the app around it; sign it afterwards (codesign --force --deep -s - Musashi.app, or rcodesign sign)
  python3 - "$R" "$A" <<'P'
import sys, re, plistlib
from PIL import Image
r, a = sys.argv[1:]; t = open(r + '/musashi/mac/Build Musashi.command').read(); d = plistlib.loads(re.search(r'<\?xml.*?</plist>', t, re.S)[0].encode()); w = 'To find your own disc image (.iso) or texture pack.'
d.update(NSDownloadsFolderUsageDescription=w, NSDesktopFolderUsageDescription=w, NSDocumentsFolderUsageDescription=w, NSRemovableVolumesUsageDescription=w, CFBundleInfoDictionaryVersion='6.0', NSPrincipalClass='NSApplication', LSRequiresNativeExecution=True, CFBundleSupportedPlatforms=['MacOSX'], GCSupportsControllerUserInteraction=True, CFBundleIdentifier='local.musashi.launcher')
plistlib.dump(d, open(a + '/Info.plist', 'wb')); Image.open(r + '/ps2xRuntime/launcher/menu/icon.png').convert('RGBA').resize((1024, 1024), Image.LANCZOS).save(a + '/Resources/Musashi.icns')
P
  printf 'APPL????' > "$A/PkgInfo"
fi
# ---- nothing from the game
bad=$(find "$OUT" -iname "*.iso" -o -iname "SLUS_*" -o -iname "*.irx" -o -iname "*.pak" -o -name "vu?c_*" -o -name "*_0x[0-9a-f]*.cpp" -o -name "musashi_game*" -o -name "mc0"); [ -z "$bad" ] || { echo "GAME FILES: $bad"; exit 1; }
P="$OUT/Musashi$E"; [ "$OS" = macos ] && P="$A/MacOS/Musashi"
W=$(mktemp -d); unzip -q "$T/android/app.apk" -d "$W"; cp "$P" "$W/program"
if grep -raqE "FUN_00[0-9a-f]{6}_0x|entry_00[0-9a-f]{6}_0x|ps2xDllRegister_Boss" "$W" || [ -n "$(find "$W" -name "*.pak" -o -name "*musashi_game*")" ]; then echo "GAME CODE in the program or the Android app"; exit 1; fi; rm -rf "$W"
echo "$OS: $(du -sh "$OUT" | cut -f1), no game files"
