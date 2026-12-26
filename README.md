# Musashi: Samurai Legend, native port (work in progress)

A native PC port of the PS2 game *Musashi: Samurai Legend* (USA, SLUS-20983), built with
[PS2Recomp](https://github.com/ran-j/PS2Recomp). It targets 60 fps and is currently developed on an M1 MacBook Air.

**You need your own copy of the game.** This repository contains no disc image, game program, code generated from
it, textures, music or saves. Not affiliated with Sony or Square Enix.

## What is added on top of PS2Recomp
- paraLLEl-GS (Vulkan) renderer with sharper 2x/4x output and automatic quality
- true 16:9 and 16:10, HUD size, in-game display settings, cheats menu
- picture scaling, FSR 1 upscaling, frame generation for screens of 90 Hz or more
- replacement texture packs (tools only, packs are not included)
- many runtime fixes: video, sound, memory card, timing, controllers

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
4. Build `ps2EntryRunner` as described in [PS2RECOMP_README.md](PS2RECOMP_README.md).

The compiled VU programs (`vu0c_*`, `vu1c_*`) are left out because they come from the game. The build works
without them by using the slower interpreter; `musashi/tools/vu1gen.py` makes them from your own copy.

## Licences
PS2Recomp and the changes here: GPL, see `LICENSE`. paraLLEl-GS: LGPLv3+. Menu fonts: SIL OFL 1.1.
