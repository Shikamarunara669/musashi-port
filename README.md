# Musashi: Samurai Legend, native port (work in progress)

A native PC port of the PS2 game *Musashi: Samurai Legend* (USA, SLUS-20983), built with
[PS2Recomp](https://github.com/ran-j/PS2Recomp). It targets 60 fps and runs on Windows, Linux and macOS;
Android is experimental.

**You need your own copy of the game.** This repository contains no disc image, game program, code generated from
it, textures, music or saves. Not affiliated with Sony or Square Enix.

## What is added on top of PS2Recomp
- setup on the first start: takes your disc image (USA) and puts everything in place, with nothing to type
- launcher: play, video, controls, cheats, mods, languages
- paraLLEl-GS (Vulkan) renderer with sharper output and automatic quality
- true 16:9 and 16:10, HUD size, display settings in the game (Select button)
- languages: English, and French, German, Spanish and Italian read from your own European disc
- mods by GAME-BOZZA and cheats, switched while playing
- FSR 1, 2 and 3 on every system, FSR 4 on Windows with a card that supports it; frame generation (built-in or AMD FSR 3): 60 to 120 or 30 to 60
- replacement texture packs (tools only, packs are not included)
- buttons on the screen for Android
- many runtime fixes: video, sound, memory card, timing, controllers

## Platforms
| System | State | Notes |
| --- | --- | --- |
| Windows 10/11, x64 | played and measured at 60 fps (RX 7900 XT) | clang-cl from the Visual Studio Build Tools |
| Linux, x64 | builds; setup, launcher, loading a save and a boss fight checked, but without a real graphics card | clang 18, FFmpeg |
| macOS, Apple Silicon | earlier versions played on an M1; the current code compiles for it | MoltenVK |
| Android 10+, arm64 | experimental, not yet run on a device | NDK r28c, OpenGL ES 3 + Vulkan |

Ready-made programs are not offered here: they contain code made from the game. Everyone builds from their own disc.

## Layout
| Folder | Content |
| --- | --- |
| `ps2xRuntime/`, `ps2xRecomp/`, `ps2xIOP/` | PS2Recomp with this project's changes |
| `ps2xRuntime/patches/parallel-gs/` | changes to paraLLEl-GS and a script that fetches and patches it |
| `musashi/config/` | recompiler settings for the game and its code modules |
| `musashi/tools/`, `musashi/scripts/` | texture, test and build helpers (written for one Mac: change the paths) |
| `musashi/NOTES.md` | full development log |

## Building (outline)
1. Extract your own disc. Set the paths in `musashi/config/SLUS-20983.toml`, then run `ps2_recomp` with it.
2. Generate the code modules with `musashi/tools/make_dlls.py` (see `musashi/NOTES.md`).
3. Run `ps2xRuntime/patches/parallel-gs/setup.sh`.
4. Build `ps2EntryRunner`: `cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2X_ENABLE_LTO=OFF` (on Windows with
   `-DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl`), then `ninja -C out ps2EntryRunner`.
   See [PS2RECOMP_README.md](PS2RECOMP_README.md) for more, [android/README.md](android/README.md) for Android.
5. Start the program without arguments: the setup asks for your disc image.

The compiled VU programs (`vu0c_*`, `vu1c_*`) are left out because they come from the game. The build works
without them by using the slower interpreter; `musashi/tools/vu1gen.py` makes them from your own copy.

## Licences
PS2Recomp and the changes here: GPL, see `LICENSE`. paraLLEl-GS: LGPLv3+. raylib (with changes in `ps2xRuntime/patches/raylib-android`): zlib. Menu fonts: SIL OFL 1.1.
