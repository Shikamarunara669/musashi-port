#!/bin/bash
# Packs the app without Gradle: build-apk.sh <libps2EntryRunner.so> <android.jar> <out.apk> [folder with extra files for the player]
# The extra files (textures/menu, languages.pak) are unpacked to the app's folder at the first start. They come from the
# player's own disc: an app with them, or with the game code in it, is for the player alone.
# Needs aapt2, zipalign, apksigner, llvm-strip and keytool. The key is kept in $KEYSTORE (made at the first call).
set -e
LIB=$1 JAR=$2 OUT=$3 EXTRA=$4 ICON=$5
HERE="$(cd "$(dirname "$0")" && pwd)"; W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
KEYSTORE="${KEYSTORE:-$HERE/player.keystore}"
[ "$UNSIGNED" = 1 ] || [ -f "$KEYSTORE" ] || keytool -genkeypair -keystore "$KEYSTORE" -storepass musashi -keypass musashi -alias player -keyalg RSA -keysize 2048 -validity 20000 -dname "CN=player" 2>/dev/null
mkdir -p "$W/lib/arm64-v8a" "$W/assets" "$W/res"
cp -r "$HERE/app/src/main/res/." "$W/res/"; [ -z "$ICON" ] || cp "$ICON" "$W/res/mipmap-xxhdpi/icon.png"
aapt2 compile --dir "$W/res" -o "$W/res.zip"
aapt2 link -o "$W/app.apk" -I "$JAR" --manifest "$HERE/app/src/main/AndroidManifest.xml" --min-sdk-version 29 --target-sdk-version 34 --version-code "${VERSION:-1}" --version-name "1.${VERSION:-1}" "$W/res.zip"
"${STRIP:-llvm-strip}" --strip-unneeded -o "$W/lib/arm64-v8a/libps2EntryRunner.so" "$LIB"
if [ -n "$EXTRA" ]; then
  cp -r "$EXTRA/." "$W/assets/"
  (cd "$W/assets" && find . -type f ! -name files.txt -printf '%s %P\n' > files.txt)
fi
(cd "$W" && zip -q -r -D app.apk lib assets)
zipalign -f -P 16 4 "$W/app.apk" "$W/aligned.apk" 2>/dev/null || zipalign -f -p 4 "$W/app.apk" "$W/aligned.apk"
if [ "$UNSIGNED" = 1 ]; then cp "$W/aligned.apk" "$OUT"; ls -la "$OUT"; exit; fi   # the empty app for the launcher: musashi/tools/make_apk.py signs it
apksigner sign --ks "$KEYSTORE" --ks-pass pass:musashi --out "$OUT" "$W/aligned.apk"
rm -f "$OUT.idsig"; ls -la "$OUT"
