# Android runner

Players do not need any of this: the launcher's page "Android" makes the app from the player's disc (`musashi/tools/make_apk.py`).
The app it starts from has no game code: built with `-DPS2X_GAME_LIBRARY=ON`, packed with `UNSIGNED=1 ./build-apk.sh ...` and the
pictures of `ps2xRuntime/launcher/menu`. The game library goes in beside it as `lib/arm64-v8a/libmusashi_game.so`.

## Requirements

- Android Studio (recommended) or a local Gradle 8.7+ / JDK 17 install
- Android SDK 34 + NDK (installed automatically by Android Studio on first sync)
- CMake 3.22.1 from the SDK (Android Studio installs it on demand)

## Building

Option A — Android Studio: open the `android/` folder and run the `app` configuration.
Option B — command line (no wrapper is committed; generate it once):

```sh
cd android
gradle wrapper --gradle-version 8.9
./gradlew assembleRelease
```

APK output: `android/app/build/outputs/apk/release/app-release.apk`.

Option C - without Gradle: `./build-apk.sh <libps2EntryRunner.so> <android.jar> <out.apk>`.

FFmpeg has to be built beforehand for arm64 (`./build-ffmpeg.sh <ffmpeg source> <ndk> <output>`); pass its folder with
`-DPS2X_ENABLE_FFMPEG=ON -DPS2X_ANDROID_FFMPEG=<output>`. Without it the game's films are left out.

## Running

The app works like the computer versions: at the first start the setup asks for the player's own disc image (.iso).
- Copy the image into `Download` on the device, or into the app's folder `Android/data/com.ps2x.runner/files`.
- "Allow access" opens Android's question whether the app may look into `Download`; "Find it for me" then finds it.

Controls: buttons on the screen (left half: stick, right half: camera), or any controller, which hides them.
The phone's "back" opens the settings menu. `musashi.log` in the app's folder says what happened.

The changes to raylib 5.5 (OpenGL ES 3, touch, full paths) are in `ps2xRuntime/patches/raylib-android`.
