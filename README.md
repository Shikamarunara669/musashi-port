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
- buttons on the screen for Android; the launcher makes the app from your disc
- many runtime fixes: video, sound, memory card, timing, controllers

## Platforms
| System | State | Notes |
| --- | --- | --- |
| Windows 10/11, x64 | played and measured at 60 fps (RX 7900 XT); NVIDIA cards: reported slow, being worked on | clang-cl from the Visual Studio Build Tools |
| Linux, x64 | builds, the launcher too; checked without a real graphics card | clang 18, FFmpeg |
| macOS, Apple Silicon | earlier versions played on an M1; the current code compiles for it | MoltenVK |
| Android 10+, arm64 | experimental, not yet run on a device, expect a release soon, i'm working on it. | NDK r28c, OpenGL ES 3 + Vulkan |

**How to install: [INSTALL.md](INSTALL.md).** The launcher in the [releases](https://github.com/Shikamarunara669/musashi-port/releases) contains nothing from the game. It builds the game on
your computer from your own disc. Finished games are not offered: they contain code made from the game.

## Layout
| Folder | Content |
| --- | --- |
| `ps2xRuntime/`, `ps2xRecomp/`, `ps2xIOP/` | PS2Recomp with this project's changes |
| `ps2xRuntime/patches/parallel-gs/` | changes to paraLLEl-GS and a script that fetches and patches it |
| `musashi/config/` | recompiler settings for the game and its code modules |
| `musashi/tools/`, `musashi/scripts/` | texture, test and build helpers (written for one Mac: change the paths) |
| `ps2xRuntime/launcher/`, `ps2xRuntime/gamelib/` | the downloadable launcher: its pictures (all our own), the link to the game library |
| `musashi/NOTES.md` | full development log |

## Building
`install.sh` (Linux, macOS) and `install.bat` (Windows) do everything from your disc image, see [INSTALL.md](INSTALL.md#from-the-source). What happens:
1. `musashi/tools/from_disc.py` runs the recompiler over the game's program and its 24 code modules and translates the vector unit programs.
   Nothing of the result may be shared or committed (`.gitignore` leaves it out).
2. `ps2xRuntime/patches/parallel-gs/setup.sh` fetches and patches the renderer.
3. CMake and Ninja build `ps2EntryRunner`.

The launcher without game code: `-DPS2X_GAME_LIBRARY=ON`, packed by `musashi/tools/pack_launcher.sh`. On the player's computer `musashi/tools/make_game.py`
builds the game as a library with [Zig](https://ziglang.org)'s C++ compiler (`ps2xRuntime/gamelib/`).
[PS2RECOMP_README.md](PS2RECOMP_README.md) has more on the recompiler, [android/README.md](android/README.md) on Android.

## Licences
PS2Recomp and the changes here: GPL, see `LICENSE`. paraLLEl-GS: LGPLv3+. AMD FidelityFX SDK: MIT. raylib (with changes in `ps2xRuntime/patches/raylib-android`): zlib. Menu fonts: SIL OFL 1.1.
