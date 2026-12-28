# Console project state: Musashi: Samurai Legend

> Read this file first, every session, before any other step. It is the memory between sessions.
> Rules that never bend (full list in /console-reverse):
> 1. Never clean the build. No `--clean-first`, no `--target clean`, no deleting the build folder.
> 2. Never edit generated code (`ps2xRuntime/src/runner/*.cpp`) and never list or search `runner/`.
> 3. Never edit a header without the user's OK: most headers rebuild every generated file.
> 4. No destructive git (checkout, reset, clean, stash, pull) in the PS2Recomp checkout.
> 5. The run command is the one under "Active runner command". Read it, never retype it from memory.
> 6. Three failed fixes for the same problem: stop (see "Circuit breaker").
> 7. Nothing from the game gets published: disc, ELF, IRX, assets, generated C++.

## Game
- Title: Musashi: Samurai Legend
- Serial: SLUS-20983
- Region: USA
- Boot ELF name: SLUS_209.83

## Workspace paths
- Game workspace: /Users/you/Musashi Port
- Console folder: /Users/you/Musashi Port/console
- Disc image: /Users/you/Downloads/Musashi - Samurai Legend (USA).iso
- Extracted disc (cdRoot): /Users/you/Musashi Port/console/disc
- Boot ELF path: /Users/you/Musashi Port/console/disc/SLUS_209.83
- PS2Recomp checkout: /Users/you/PS2Recomp
- Recompiler config (TOML): /Users/you/Musashi Port/console/SLUS-20983.toml
- Ghidra function map (CSV): /Users/you/Musashi Port/console/functions.csv
- Generated C++ (TOML output): /Users/you/Musashi Port/console/output

## Build config
- Host: macOS arm64 (MacBook Air)
- Build dir: /Users/you/PS2Recomp/out/release
- Generator: Ninja
- C++ compiler: AppleClang 21.0.0 (/usr/bin/c++)
- Build type: Release
- Runner executable: /Users/you/PS2Recomp/out/release/ps2xRuntime/ps2EntryRunner
- Runner .cpp count (count only, never list): 42601

## Current phase
- Phase: PHASE_BUILD_RUN (4 of 5: build and boot)

Phases: PHASE_SETUP (0), PHASE_EXTRACT (1), PHASE_FUNCTION_MAP (2), PHASE_RECOMPILE (3),
PHASE_BUILD_RUN (4), PHASE_IO_MENUS (5).

## Active runner command
```
"/Users/you/PS2Recomp/out/release/ps2xRuntime/ps2EntryRunner" "/Users/you/Musashi Port/console/disc/SLUS_209.83"
```

## Binaries
| Binary | Path | TOML | Status |
| --- | --- | --- | --- |
| SLUS_209.83 (boot ELF, CRC-32 0xA89BA77C, PCSX2 CRC 0x675CEB8F) | console/disc/SLUS_209.83 | (not set) | not recompiled yet |

## Stubs and syscalls
Paste rows from `stubs.py scan --markdown` (/console-backend). Mark every ret0/ret1/reta0 as TEMPORARY.

| # | Kind | What | Calls | First PC | First RA | Fix tool | Where | Status |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |

## Crashes
| # | Symptom / PC | Layer | Fix tool | Strikes | Status |
| --- | --- | --- | --- | --- | --- |

## Circuit breaker
One line per open problem, kept by `state.py strike`. At 3 strikes: stop guessing.

## Known upstream issues
Recompiler or runtime bugs found in PS2Recomp itself: function or address, what the MIPS does, what
was generated, the workaround, and the GitHub issue if there is one.

- 431 "Unhandled instruction" errors from ps2_recomp, all inside three Ghidra labels at the end of .text: entry_002dd91c (384), entry_002dd4d0 (31), entry_002dd848 (16), addresses 0x2dd4d0-0x2e4db8. The raw words decode as ASCII ("PsII", "libp", "stuv"), so this is string/table data labelled as code, not real code. Harmless unless executed. If a run ever reaches them, mark the range as data in Ghidra and re-export.
- 5027 control-flow warnings: unresolved JR/JALR (probably switch jump tables), 370307 indirect fallback entries promoted. Expected; if a switch lands wrong at runtime, add `[[jump_tables.table]]` for that function.

## Learned patterns
Write patterns, not events: "X causes Y, fix with Z".
- Binding a function to a runtime handler renames its generated file (FUN_xxxxxxxx_0xADDR.cpp -> name_0xADDR.cpp). The old file stays in output/ and runner/ and calls functions by their old generated names, so it would fail to compile. Move exactly those files aside before the next recompile (done for 185 files: runner -> PS2Recomp/out/stale_runner, output -> console/output_stale), never delete, never list runner/.
- The runtime has handlers for 674 SDK names (121 syscalls + 553 stubs in ps2_call_list.h). ps2_analyzer's SCE scanner finds them by signature even in a stripped ELF; I compiled the checkout's own sce_symbol_scanner.cpp with a tiny driver in the device VM (g++ 11, Linux) and ran it on the ELF: 618 SDK functions found, 200 have a runtime handler. Rule used (same as toml_generator): name or its underscore alias in the handler lists -> [general].stubs "name@0xADDR"; 15 of them are not Ghidra function starts, ps2_recomp synthesizes an entry for those.
- Boot stalls in the game's own libsif: the EE spins in FUN_002a60a8 (0x2a60a8, the SDK's sceSifInitCmd) calling FUN_002a5900 (0x2a5900, = sceSifGetSreg(0), reads the word at 0x4f6900) about 180k times a second, waiting for the IOP's INIT CMD reply. Cause: libsif and libcdvd are linked into the stripped ELF, so they run as recompiled guest code, and nothing binds them to the runtime's high-level handlers (sceSifInitRpc, sceSifInitCmd, sceSifSendCmd, sceSifBindRpc, sceSifCallRpc, sceCd*... are all in ps2_call_list.h). The first sceSifGetReg(0x80000000) returns 0, so the game DMAs its cmd packets to IOP address 0 and nothing answers. Fix tool 1 (TOML): bind the SDK functions with "name@0xADDR" in [general].stubs. Names come from ps2_analyzer's SCE symbol database (console/analyze.sh -> console/analyzer.toml), then merge into console/SLUS-20983.toml. PS2X_TRACE_CALLS=1 writes ps2_log.txt (about 115 MB in 10 s), useful to find hot loops.
- Copying the generated headers into ps2xRuntime/include/ makes the first build re-glob and reconfigure by itself, and CMake rewrites ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/cmake_pch.hxx (401 -> 573 bytes, now also includes ps2_recompiled_functions.h and ps2_recompiled_stubs.h) but leaves an old mtime, so ninja keeps the stale cmake_pch.hxx.pch and clang stops with "file cmake_pch.hxx has been modified since the precompiled header was built" (first 10 unity files, build.log). Fix: `touch` cmake_pch.hxx (the .pch rule depends on it), so only the PCH and the objects rebuild. No rm, no clean, no manual reconfigure.

## Dead ends
What was tried, what happened, why it is not the answer. Read before trying something "new".

## Session log
- 2026-12-07 14:12  state file created by state.py init
- 2026-12-07 14:12  Project started. ISO is in Downloads (1829896192 bytes, 893504 sectors of 2048: plain image). Workspace folder chosen by user: Downloads/Musashi Port.
- 2026-12-07 14:20  phase -> PHASE_EXTRACT
- 2026-12-07 14:20  design.md created
- 2026-12-07 14:20  Disc read: SLUS-20983 USA NTSC, dump complete (893504 sectors). 16 ISO files extracted to console/disc. Boot ELF SLUS_209.83 CRC-32 0xA89BA77C, PCSX2 CRC 0x675CEB8F, has .DVP.overlay sections. Game data is outside ISO 9660 (raw LBA), ELF at LBA 881795.
- 2026-12-07 14:20  Phase 0 not verified yet: ~/PS2Recomp exists (has out/ and ps2xRuntime/), build dir, compiler and runner still to check on this Mac.
- 2026-12-07 14:34  Phase 0 checked: ~/PS2Recomp at commit ccc1655 (Nov 24 2026; the skill's references were checked at eb8688b, Oct 14, so grep before trusting paths). out/build was configured Dec 2 with Unix Makefiles but configure never finished (no Makefile; pkg-config not found, FFmpeg is REQUIRED). No ps2_recomp, ps2_analyzer or ps2EntryRunner exist yet. runner/ holds 1 entry. Plan: new build dir out/release (Ninja, Release), leave out/build untouched. Needs brew: cmake ninja pkg-config ffmpeg.
- 2026-12-07 14:34  Phase 2 inputs found: ExportPS2Functions.java is in the checkout (ps2xRecomp/tools/ghidra/). Ghidra project 'Musashi Ps2 Recomp.rep' in home exists but is empty (nothing imported). ghidra-emotionengine-reloaded is unzipped in Downloads.
- 2026-12-07 14:56  active runner command set
- 2026-12-07 14:56  Phase 0 done on macOS arm64: out/release (Ninja, Release) built ps2_recomp, ps2_analyzer, ps2EntryRunner (all Mach-O arm64) and ps2x_tests. ps2xStudio (optional GUI) failed with 17 errors, error text not seen; it makes a plain 'cmake --build out/release' exit non-zero, so build with --target (build gate: --target ps2EntryRunner). runner/ holds only the stock register_functions.cpp, so the runner is not the game yet.
- 2026-12-07 14:56  phase -> PHASE_FUNCTION_MAP
- 2026-12-07 15:01  active runner command set
- 2026-12-07 15:01  Project folder moved from Downloads/Musashi Port to /Users/you/Musashi Port (copy checked identical, 21 files, old folder removed). The ISO stays in Downloads, untouched.
- 2026-12-07 15:18  Phase 2 done: Ghidra 12.0 auto-analysis of SLUS_209.83 (r5900 LE), then ExportPS2Functions.java (script dir ps2xRecomp/tools/ghidra added in Bundle Manager). Exported 8140 functions + 34460 executable labels (42600 CSV rows, 3.1 MB of code, largest 41388 bytes) to console/functions.csv, and the recompiler config to console/SLUS-20983.toml (54 runtime-known stubs, 0 untracked, 8086 uncategorized). Overlay (.DVP) code is not yet separately mapped: check at recompile.
- 2026-12-07 15:18  phase -> PHASE_RECOMPILE
- 2026-12-07 15:24  Phase 3 done: ps2_recomp (run by the user in Terminal via console/recompile.sh, full log console/recompile.log) finished OK. 42600 functions discovered, 42546 recompiled, 54 stubs, 0 skipped, 0 decode failures, 431 unhandled instructions (data in 3 labels), 5027 warnings (unresolved JR/JALR). Output 42603 files (314 MB). Copied 42601 .cpp into ps2xRuntime/src/runner/ (replaced the 438-byte placeholder register_functions.cpp, 17 MB now) and ps2_recompiled_functions.h / ps2_recompiled_stubs.h into ps2xRuntime/include/ with rsync/cp from the device VM. Next: build gate, then cmake --build out/release --target ps2EntryRunner (run by the user in Terminal).
- 2026-12-07 15:24  phase -> PHASE_BUILD_RUN
- 2026-12-07 15:37  First build.sh run: stopped after 10 unity files with clang 'cmake_pch.hxx has been modified since the precompiled header was built' (size 401 vs 573). Cause: stale PCH after the automatic reconfigure. Fix applied from the device VM: touch cmake_pch.hxx. Not a strike (first attempt, not yet re-run). Next: user re-runs build.sh.
- 2026-12-07 15:56  Phase 4 build OK: second build.sh run (after touching cmake_pch.hxx) compiled 1335 steps, 0 errors, 0 warnings, in about 10 minutes (14:38 to 14:47 UTC) and linked ps2xRuntime/ps2EntryRunner (129 MB, 42601 generated sources in 153 unity files). Added console/boot.sh (runs /console-tester run.py, copied to console/tools/, for 15 s, then triage.py scan with the Ghidra map). Next: user runs boot.sh in Terminal, then I read console/runs/latest.log.
- 2026-12-07 16:29  First boot (boot.sh, 15 s): ELF loads, window opens (Apple M1, Metal), reaches libsif init, then spins silently (no crash, no stub or syscall flagged, triage 0 issues). 10 s trace with PS2X_TRACE_CALLS=1: 1.83M calls of FUN_002a5900 inside FUN_002a60a8 = waiting for IOP INIT CMD reply (sceSifGetSreg(0)). Plan: bind libsif/libcdvd by name through the TOML (ps2_analyzer SCE symbol DB), added console/analyze.sh. Truncated ps2_log.txt (empty, not deleted).
- 2026-12-07 22:37  Fix for the libsif stall: ran PS2Recomp's SCE symbol scanner on the ELF (618 SDK functions: libkernl 195, libgcc 152, libmpeg 94, libcdvd 34, libpad 31, libmc 25, ...; sceSifInitRpc=0x2A60A8, sceSifInitCmd=0x2A5948, sceSifBindRpc=0x2A6850, sceCdRead=0x283A28, scePadRead=0x292E68). Merged 200 stubs with runtime handlers into console/SLUS-20983.toml (54 Ghidra stubs + 200 = 254; original Ghidra export kept as SLUS-20983.ghidra.toml). Moved 185 now-stale generated files aside (runner -> PS2Recomp/out/stale_runner, output -> console/output_stale). Added console/cycle.sh = recompile + rsync + build + 15 s boot test in one command. Next: user runs cycle.sh, I read recompile.log, build.log, runs/latest.log.
- 2026-12-07 22:59  cycle.sh OK (recompile 42614 functions, 42361 recompiled, 253 stubs, 431 unhandled, 5024 warnings; build 1337 steps, 0 errors; 15 s boot PASS, 1014 log lines). libsif stall is fixed: SifInitRpc ok, 7 IRX modules load-emulated (SIO2MAN, PADMAN, MCMAN, MCSERV, LIBSD, IOPSOUND, CDVDSTM), IOP sound driver up, GsSetCrt (interlaced, mode 2), GS register writes and 640x448 frame uploads seen.
- 2026-12-07 22:59  New blocker: endless 'sceCdRead unresolved LBN 0x29cf7 sectors=2 (no mapped file and no configured CD image)' from pc=0x101150 (raw-LBA read outside the ISO9660 files; ISO is 1829896192 bytes = 893520 sectors, so the synthetic mapped-file base 0x100000 does not overlap the image). Cause: the runtime only reads the CD image from IoPaths.cdImage, and nothing outside the unit tests ever sets it. Also seen: sceCdSearchFile of \SLPM_006.34;1 fails (Japanese ELF name probe, expected).
- 2026-12-07 22:59  Fix 1 for the CD image (runtime C++, one attempt): ps2xRuntime/src/lib/ps2_runtime.cpp, configureIoPathsFromElf now reads env PS2X_CD_IMAGE into IoPaths.cdImage. Diff saved in console/patches_cd_image_env.diff (only tracked-file change in the checkout besides generated files). boot.sh and cycle.sh export PS2X_CD_IMAGE=<ISO in Downloads>; new console/fast.sh = build ps2EntryRunner (no recompile) + 15 s boot. Next: user runs console/fast.sh, I read runs/latest.log.
- 2026-12-07 23:08  fast.sh result: build OK (0 errors, only ps2_runtime.cpp relinked), 15 s boot PASS, 359 log lines. The CD fix worked: 0 'sceCdRead unresolved' lines. Strike counter for the CD image: closed (fixed at attempt 1).
- 2026-12-07 23:08  New blocker: [guest-branch:missing-target] JALR at 0x252c48 (in FUN_00252c18) -> 0x252da0, then the EE scheduler stalls on it (tick 120, activeThreads=2). 0x252da0 is a real 6-instruction leaf function (srl/sll/addiu/xor/jr ra/movn) that Ghidra never marked: it sits in a gap between FUN_00252d20 (ends 0x252d9c) and FUN_00252db8. Systemic: scanning .text for code outside every functions.csv range found 2583 uncovered code pieces; 2389 of them are pointed to by data/code words (vtables, callbacks), jal targets or lui/addiu constants.
- 2026-12-07 23:08  Fix 1 for the missing targets (TOML, one attempt): added entry_points = [2389 addresses] to console/SLUS-20983.toml (backup before: SLUS-20983.toml.pre_entries); the recompiler synthesizes a standalone guest function for each (discoverAdditionalEntryPoints). Next: user runs console/cycle.sh (recompile + rsync + build + boot, about 15 min), I read recompile.log for the 'synthesized N standalone configured guest entry point(s)' line and runs/latest.log.
- 2026-12-07 23:23  cycle.sh with the 2389 entry_points: recompile OK (synthesized 2375 standalone entry points, 44989 generated functions, 253 stubs, 0 decode failures), build OK (1411 steps, 0 errors). Boot CRASH after 2 s is NOT a port bug: SIGSEGV in raylib InitWindow -> rlglInit -> rlLoadTexture (null GL context; log shows 'GLFW: Failed to determine Monitor' and no 'Display size' line, so the Mac display was asleep or locked while the build ran). Not a strike. boot.sh, cycle.sh and fast.sh now wake the display (caffeinate -u) and hold it awake (caffeinate -d) during the boot test. Next: user runs console/boot.sh with the screen on.
- 2026-12-07 23:27  boot.sh with the display on: PASS, 358 lines, 0 missing_target (the 2389 entry_points fixed 0x252da0). New stop: '[EeScheduler] thread 1 reached pc=0 from branch_pc=0x12b8c4 ra=0x0; treating as thread exit' at the final 'jr ra' of FUN_0012b778 (game init: malloc, sceCdReadClock, srand, called by jal from 0x12ab50, entry sp=0x1fbffb0 so it is called near the stack top). Saved ra at 16(sp) read back as 0. sceCdReadClock writes only 8 bytes, so it is not the culprit. Frames still upload (tick 120) but the guest sits at pc=0. Added console/trace.sh (5 s boot with PS2X_TRACE_CALLS=1) to see who zeroes the frame. Not a strike yet (diagnosis, no fix applied).
- 2026-12-07 23:37  trace.sh result (886 KB, 26186 lines). Diagnosis of the pc=0 thread exit: crt0 calls SetupThread(gp, stack=-1, size=0x40000), the runtime returned sp = RAM - size = 0x1FC0000 (the BASE of the stack region), so the main stack grows down from 0x1FC0000. The game's allocator init (FUN at 0x107030-0x107060) hard-codes its arena end to 0x1FC0000, i.e. the game expects the stack to live in [0x1FC0000, 0x2000000). Stack and heap tail overlap, the saved ra at 16(sp) of FUN_0012b778 (sp 0x1FBFF70) is overwritten and 'jr ra' lands on 0 (EeScheduler: thread exit). Not caused by the entry_points or sceCdReadClock (writes 8 bytes only).
- 2026-12-07 23:37  Fix 1 for the stack/heap overlap (runtime C++, one attempt): ps2xRuntime/src/lib/Kernel/Syscalls/System.cpp SetupThread: with stack=-1 and a positive size, return the TOP of RAM as sp (same convention as an explicit stack = base + size) and record RAM - size as the thread's initial stack base. Diff in console/patches_setupthread_stack_top.diff. Note: the upstream unit test 'SetupThread exposes stable main stack metadata' expects the old base value for -1; ps2x_tests are not built by our gate. Next: user runs console/fast.sh (runtime-only rebuild + boot).
- 2026-12-07 23:45  fast.sh after the SetupThread fix: build OK (only System.cpp relinked, 0 errors), 15 s boot PASS, 419 log lines, 0 missing_target, no more 'thread reached pc=0'. The main stack now sits at the top of RAM (fix confirmed, strike counter for this problem closed at attempt 1). The game now runs: run:tick shows activeThreads=3, sp=0x501af0, pc=ra=0x100f4c (a libkernl syscall wrapper, so the main thread is blocked waiting), 62 sceDmaSend on ch 0x10008000 (VIF0) in a repeating 4-chain pattern (tadr 0x4fd740/0x5d3a00/0x502200), gif counter stays 128 and gsw=0 (nothing drawn after the first frames), frame:upload keeps showing a 640x448 frame (black). No sceCdRead after the SLUS_209.83 probe. Next: trace.sh again to see which syscall/wait the main thread sits in.
- 2026-12-07 23:51  trace.sh 4 (38.7 MB, 1.19 M lines) after the stack fix: the main thread spins forever in the game's file loader state machine: FUN_00101b00 (state 2) -> FUN_00101a38 -> FUN_001011a8, called from the loop at 0x100f30. FUN_001011a8 = sceCdSync(0) (stub returns 0 = idle), then because [0x3d0a74]==1 (async-callback mode) it reads the status word [0x3d0a50]; the game sets it to -1 before sceCdRead (0x1010b4) and only the CD callback it registers with sceCdCallback(0x100280) can change it (callback(a0==1=SCECdFuncRead) stores sceCdGetError() there). Runtime sceCdCallback was a no-op and sceCdRead never called back, so the status stayed -1 for ever.
- 2026-12-07 23:51  Fix 1 for the CD callback hang (runtime C++, one attempt): ps2xRuntime/src/lib/Kernel/Stubs/CD.cpp: sceCdCallback now stores the guest callback and returns the previous one; a successful sceCdRead queues a GuestInvocation (kind Interrupt, pc=callback, a0=1 SCECdFuncRead) through eeScheduler().queueInvocation, same pattern as MPEG/RPC callbacks. Diff in console/patches_cd_callback.diff. Could not syntax-check here (device VM is aarch64, no immintrin.h): the build will tell. Next: user runs console/fast.sh.
- 2026-12-07 23:59  fast.sh with the CD callback: build OK (CD.cpp compiled first time, 0 errors), 15 s boot PASS, 682 log lines, 0 stub/syscall/missing/iop issues. The hang is gone. The game now: finishes the disc loads, scans the memory card (GetInfo port 0, GetDir BASLUS-20983SYS and GAME01 to GAME10 on an empty mc0: result -4 = not found, as expected), then starts the opening FMV: MPEG decode produces frames (26 by tick 720, 512x448), sceCdStRead streaming (lbn 0x483), GS uploads of 974896 bytes per frame. Strike counter for the CD callback hang closed at attempt 1. Next: the user plays it for real (console/play.sh) and says what is on screen; design.md got the SEEN boot flow.
- 2026-12-07 23:59  Added console/play.sh (interactive run, no timeout, window, PS2X_CD_IMAGE set, log in console/play.log) and console/trace.sh (diagnosis only).
- 2026-12-08 00:10  First real play (user, window): choppy audio, choppy video, poor speed, FMV picture cut into rectangles. Root cause of the rectangles: the game's movie player (loop at 0x129e00, sceMpegGetPicture called at 0x129ce8 with 896 macroblocks) uploads the picture one 16x16 macroblock at a time (builder 0x12a620, 68 qw per macroblock, macroblock n read from buffer + n*1024, raster order), but MPEG.cpp wrote full-height 16 px columns. Fix 4 (runtime): mpegPictureRowOffset() in MPEG.cpp writes macroblocks in raster order by default; PS2X_MPEG_LAYOUT=strips restores the old layout (diff: console/patches_mpeg_layout.diff). Helper checked in isolation: every 64-byte row written exactly once. Not built or run yet.
- 2026-12-08 00:10  Speed: not fixed yet, no data. In the play.log the game uploads one movie frame about every 28 host ticks and sends an 8 KB audio chunk (sceSifSetDma 0x27d3d0) about every 60 ticks, far below real time. The game thread spins at 0x129e10 on EE Timer0 (count < 325). Added console/profile.sh: builds, plays 32 s with PS2X_PERF_LOG=1 and PS2X_GS_STATS=1, and takes a macOS sample profile into console/profile_sample.txt. Next: read [perf] / [gsstats] / the sample and fix the top cost.
- 2026-12-08 00:25  profile.sh run 1 (MPEG fix built): FMV now draws squares (macroblocks in the right place: the rectangle bug is fixed, picture content not judged yet). Speed still bad: [perf] guest_vps 2 to 5 against host_fps 58, audio underruns every 5 s. GS thread 99% idle, 0 primitives drawn. sample profile: the GameThread spends about 90% of its time in C++ exception unwinding: sceSifCallRpc with an end function calls EeScheduler::invokeCurrent, which throws EeDispatcherTransfer through every recompiled frame (FUN_00129c58 > 129ef0 > 27f748 > 27d160 > SifCallRpc), and on this macOS each throw costs about 1 ms (dyld _dyld_find_unwind_sections scans per frame). The movie loop at 0x129e00 calls that RPC path on every iteration while it waits for EE Timer0 to reach 325. Fix 5 (runtime): RPC.cpp finishCall queues the end function with queueInvocation (runs at the next safe point, no throw) when it comes straight from the guest call; PS2X_RPC_CALLBACK=inline restores the old behaviour. Diff: console/patches_rpc_callback_queue.diff. Not built or run yet.
- 2026-12-09 11:25  Opening movie (Dolby Pro Logic II logo) now plays right on mbk2: clean 512x448 picture stretched to 640, no shear, 154 frames at 30 fps (2 vblanks each) over ~5 s, guest_vps 60, audio_underruns +0 during the movie. mbk2 had OLDER code than macbook-air-local, so the patches were rebuilt here; all of them are in console/patches_mbk2_time_display.diff (diff against console/orig_mbk2/; RPC.cpp diagnostics are not in it, no backup). Contents: (1) IOP/EE time coupling: IopSubsystem::cycles(), EeScheduler::advanceEeCyclesOnly(), PS2Runtime::handleIopRpc charges the IOP cycles used by each RPC to the EE clock (PS2X_RPC_TIME=off disables); (2) MPEG strips macroblock layout is the default (PS2X_MPEG_LAYOUT=raster for the old one); (3) display heuristic in gs_cpu_backend.cpp: while the game has not programmed PMODE/DISPFB/DISPLAY the last big host->local CT32 upload is presented (PS2X_MOVIE_DISPLAY=off disables); (4) PS2X_MOVIE_DUMP=<dir> dumps decoded/presented frames as PPM; (5) the deadlock fix below; (6) PS2X_PERF_LOG diagnostics: [diag] counters (include/ps2_diag_counters.h), [sched] thread/semaphore/invocation dump.
- 2026-12-09 11:25  Root cause of the movie stall after ~8 frames (queued RPC end-callback mode): the game sends its sound command (sid 0x1000 rpc 0xa, end fn 0x27d010 = jr ra, client 0x4ead00, wrapper at 0x27d1b8..0x27d26c) from inside a thread-1 invocation (callback/handler, sp in the async stack area 0x1fbfef0) and spins on sceSifCheckStatRpc until the client is not busy; the busy flag is cleared only when the queued end callback completes, but EeScheduler::run started a pending invocation only if the running thread had NO invocation -> deadlock. Fix (EeScheduler.cpp, run loop): a pending RpcCallback may start nested on top of the running thread's invocations (max depth 4); invocationStackTop() already gives one stack per (thread, depth). Result: 421k..4M RPC calls, queuedRun == queued, movie runs to its end.
- 2026-12-09 11:25  Open: after frame 154 the game never leaves the movie. Main thread (entry 0x100008) loops at 30 Hz in the movie player (GetPicture with no frame, sceMpegIsEnd never called, no AddBs) and waits on sema 5 at 0x12ac08 (WaitSema); helper thread 2 (entry 0x12c0f0) signals it then SleepThread; main wakes it from 0x12bfc4 via 0x2a3be8 then iCancelWakeupThread (0x2a2c80) (lost-wakeup risk if thread 2 is preempted before SleepThread: this runtime time-slices equal priorities, the real kernel does not). The sound RPC (sid 0x1000 rpc 0xa) is polled ~190k/s after the movie ended, presumably waiting for the IOP stream to report its end. Not yet analysed: what ends the movie loop.
- 2026-12-09 12:30  Root cause of "game never leaves the Dolby movie" (found by static analysis + guest memory dumps in PS2X_PERF_LOG): Musashi has libmpeg STATICALLY linked and calls its own copy of sceMpegIsEnd at 0x285330 (`lw v1,64(a0); lw v0,0(v1)` = word 0 of the mpeg's inner state at *(mp+0x40)); that address is NOT bound in SLUS-20983.toml (only the symbols the signature scanner named: sceMpegCreate 0x284570, Init 0x285118, AddBs 0x2851d0, GetPicture 0x285210, Reset 0x2852b0 ...), so the HLE sceMpegIsEnd (counter isend=0) never runs and nothing ever raised the flag. Movie scene state machine (FUN_00270858, state in global 0x2dde48, jump table 0x3cc920): state 4 waits for player(+0x50)==2; the player's per-frame update (0x129c08, stage byte +259) sets +0x50=2 only when `*(mp+0x40)->[0]` != 0 (IsEnd), then state 5 counts 1500 ms (global 0x2dde50) with the movie "protected" (movie obj +0x48 bit 2 set by 0x2d87f8(movie,0); stop FUN_0012b940 refuses while bit 2 is set, pad skip is ignored too), state 6.. -> stop 0x12b940 -> next scene. Dumps showed state 4 forever, player +0x50 = 1, player+0x58/+0x90 = 154. Fix (MPEG.cpp, end of sceMpegGetPicture): when the producer hit EOF, the stream ended, no decoded frames are queued and the presentation time elapsed, write 1 to the guest word at *(mp+0x40)+0 (log "[MPEG] end of sequence reached"; PS2X_MPEG_END_FLAG=off disables). Also noticed: the HLE GetPicture writes inner+0xb0/0xd8/0xe4/0xdc/0xe0 (offsets from another SDK build); Musashi's own GetPicture (0x285210) writes 0xc4/0xec/0xf8/0xf0/0xf4 (not yet needed).
- 2026-12-09 12:30  Other changes this round: EeScheduler::run nested RpcCallback now picks the first queued RpcCallback anywhere in m_pendingInvocations (std::find_if) so an Interrupt invocation at the head cannot block it; PS2X_PERF_LOG [sched] dump gained guest backtrace scan (from lastQParentSp for thread 1), [movie]/[game]/[mscene]/[player]/[scene?] guest object dumps (diagnostics only). Tool notes: static call-graph helper /tmp/cg.py and /tmp/dis.py (VM, may vanish); launching tests: select the run_movie_test.command row in Finder with computer_app_click then File>Apri via computer_app_menu (the background double click does not start it).
- 2026-12-09 14:00  Post-movie hang fixed: game override binds sceSifFreeIopHeap 0x2AAF10 / sceSifFreeSysMemory 0x2AAF88 (game_overrides.cpp) so IOP heap frees succeed; scene machine now advances 4->8->9->0xb and the opening FMV (movie 2) decodes at 60 vps, 0 audio underruns.
- 2026-12-09 14:00  Root cause of display alpha 0 / garbage objects: runtime guestMalloc (sceGsExecLoadImage packet etc.) came from the same heap as the game's malloc and zeroed live game objects. Fix in Kernel/Syscalls/System.cpp: SetupHeap reserves the top 6 MB (0x1900000..0x1F00000) for the runtime heap, EndOfHeap returns the game limit. Opt-out PS2X_HEAP_RESERVE=0. Watch for game out-of-memory.
- 2026-12-09 15:40  Root cause of the black FMV: the game uploads each movie frame as 896 16x16 IMAGE tiles to dbp 0 (CT32), copies it to the display buffer FBP 0x70 (CT24) with 112 textured triangles using TEST=0, then clears dbp 0 with 8 sprites. The CPU rasterizer ignored TEST.ZTE (bit 16) and treated ZTST=0 as NEVER, so every pixel was rejected. Fix in gs/gs_cpu_backend.cpp MakePixelPipeline: ZTE=0 -> ztestMethod=1 (always pass). Result: opening FMV plays fully in the window with fades, Square Enix logo visible, guest_vps 60, host_fps ~59, 0 underruns, black_frames 0.
- 2026-12-09 15:40  Diagnostics added (all env-gated, off by default): PS2X_PRIM_LOG, PS2X_EV_LOG/PS2X_EV_START (ordered GS event trace), PS2X_DRAW_PROBE, PS2X_MDTL (movie timeline), PS2X_MOVIE_FALLBACK=1 (present raw upload buffer when display is blank; no longer needed). Next: title screen / scenes after the FMV, pad input, memory card saves, trim noisy logs.
- 2026-12-09 17:05  Long run (3 min): after the opening FMV the game shows the title screen, then the attract demo runs in-game (3D level, HUD, shop dialog) at 60 vps, host ~59 fps, 0 audio underruns.
- 2026-12-09 17:05  Root cause of the half-white title screen: the 512x448 title texture (tbp 10064) is sent on PATH2 as two IMAGE tags (32767 + 24577 qw), each tag in a 1-qword DIRECTHL with the pixels in the following DIRECTHLs. ps2_vif1_interpreter.cpp treated the bytes after a complete tag-only DIRECT as raw pixels (VIF codes included), ended 8 bytes off and parsed the second tag as a bogus UNPACK. Fix: file-scope g_path2ImageContQwc; image data owed by a tag that ended a complete DIRECT is taken only from the payloads of the next DIRECT/DIRECTHL codes and wrapped in its own IMAGE tag; truncated DIRECTs keep the old raw-data path, plus g_vif1PendingDirectQwc carries the rest of a DIRECT that runs past its VIF packet. Title screen now complete (background, logo, copyright).
- 2026-12-09 17:05  Build note: ps2_memory.h was copied back unchanged and its mtime reset (touch -t 202612010000) so the 45k-function runner was not rebuilt. Never touch runtime headers casually: any header change rebuilds the whole runner.
- 2026-12-09 17:05  New env-gated diagnostics: PS2X_UPLOAD_LOG ([upbegin]/[updata]/[updrop] in gs_cpu_backend.cpp, [gifpkt] in ps2_memory.cpp, [viftrace] in ps2_vif1_interpreter.cpp). Next: pad input (press Start, menus), memory card saves.
- 2026-12-09 19:10  Input: PS2X_PAD_SCRIPT="sec:button[:hold],..." (ps2_pad.cpp) drives the pad in test runs (movie_test.sh default presses Start at 138/141 s, Cross after). Start on the title works -> NOW LOADING.
- 2026-12-09 19:10  Overlays: after New Game the loader thread (FUN 0x28fcb8, jalr 0x28fd6c) calls an SN Systems DLL entry: MenuDLL.elf ("C:\BF2\MenuDLL\PS2_CD_Release\MenuDLL.elf"), SNR1 header in RAM at 0x9eaa80, image 0x9fb0d0..0xa0721c, entry __do_global_ctors 0x9fb128, 0x12b symbols (250 imports, 49 in-DLL exports -> menudll_syms.txt). DLLs live compressed in the resource archive (CRsrcEntryDLL), not as plain files on the ISO, so they are cut from RAM: PS2X_RAMDUMP=<file> writes all EE RAM at the first missing-target jump (ps2_runtime.cpp).
- 2026-12-09 19:10  tools/add_overlay.py appends RAM ranges to a copy of the ELF as extra PT_LOAD + .ovl_<name> sections (disc/SLUS_209.83.dll, recompiler input only; the game still boots the original ELF). SLUS-20983.dll.toml = main toml with that input + the 49 MenuDLL exports in entry_points. recompile_dll.command = recompile + build + movie_test. run_movie_test.command runs it once when console/.do_dll_recompile exists. Recompile: 45038 functions, 2096 unhandled instructions (was 431: DLL data decoded as code).
- 2026-12-09 19:10  Result: the DLL runs (no missing target), but then the main thread crawls (guest_vps 0.2-7, white window) in FUN 0x1fd550 called from loop 0x1fdbd0: lhu at pc 0x1fd608 from garbage pointers (0xc1c1716f...), each an unaligned-read C++ exception (PS2Runtime::Load16 -> SignalException), so unwinding eats the time. Open question: is MenuDLL loaded at the same address every run (recompiled code assumes 0x9fb0d0), or is the bad pointer data from elsewhere? Next: hook the DLL loader to log each DLL's name/base/entry per run; if bases move, force fixed load addresses per DLL in a game override.
- 2026-12-09 22:05  Check: MenuDLL image at its entry (hook on 0x9FB128, game_overrides.cpp DllEntryHook) matches ramdump_overlay.bin exactly (sum4k 0x7221077d): load address and relocation are stable, the recompiled DLL is the right code. Note: a hook placed "after orig()" is NOT the end of a guest function when it blocks (the scheduler resumes via entry_<pc>), so the DllLoadHook "done" line is mid-load.
- 2026-12-09 22:05  ROOT CAUSE of the post-menu crawl: recompiler bug in VU0 macro ops. FUN_001fd4a8 bounds-checks with "ctc2 $zero,$vi16; vsub.xyz $vf0,$vf4,$vf0; vsub.xyz $vf0,$vf6,$vf4; cfc2 $a2,$vi16; andi 0xC0". Generated code wrote vf0 (read-only constant on hardware) and never set MAC/status flags, so the check always passed -> out-of-range grid index -> object pointer into a resource blob -> NULL anim (+0x0c) -> lhu from garbage (unaligned-read exceptions, guest_vps 0.4). Fix: ps2xRecomp vu_translator.cpp translate() wrapper (old body = translateImpl, decl added in vu_translator.h): drops writes to vu0_vf[0] in COP2 CO ops and appends PS2_VU0_FMAC_FLAGS(ctx,res,dest) for FMAC ops (add/sub/madd/msub/mul/opmsub, field/q/i and ACC forms); macro in ps2xRuntime/include/ps2_runtime_macros.h sets vu0_mac_flags (Z 0-3, S 4-7) and status Z/S + sticky ZS/SS, keeping I/D and sticky bits. recompile_dll.command now rebuilds ps2_recomp first. Backups /tmp/vu_translator.*.orig, /tmp/ps2_runtime_macros.h.orig (VM, may vanish).
- 2026-12-09 22:05  Result: 0 load faults; after New Game the 3D menu scene renders (pink crystal + figure, decorated background). Speed 7-14 vps (60 target): profile shows VU1Interpreter (cycle-accurate pipeline model: commitReadyPipelines, calculatePairReadyCycle) + software GS rasterizer. Next: VU1 interpreter speed (fast path without per-instruction pipeline timing), then menu navigation with the pad script, more DLLs (each new scene may load one: dump at missing target, add_overlay.py, add exports to the toml).
- 2026-12-09 22:05  Launcher: run_movie_test.command has a mkdir lock (.run_lock) because a background double click can start two copies.
- 2026-12-09 23:30  Menu speed work (VU1 interpreter, ps2xRuntime/src/lib/vu/ps2_vu1_core.cpp; header untouched): (1) commitReadyPipelines scans a pipeline only when its earliest entry is due and finds the new minimum in the same pass (per-instance vuPipeNext() table, updated at every readyCycle assignment); (2) normalizeFmacResult fast path skips the exact long-double recomputation when the float result is finite with FLT_MIN <= |r| < FLT_MAX (same value and flags); (3) [vustats] (PS2X_PERF_LOG) prints VU calls/pairs/cycles/stall per second; (4) PS2X_VU_FAST=1 (movie_test.sh default 1) writes VF/VI/ACC results immediately instead of through the latency queues, keeping hazard stalls, delayed flags, Q/P, stores and the branch-VI quirk. Backups /tmp/ps2_vu1_core.cpp.{orig,pipenext,fmacfast,vustats} (VM).
- 2026-12-09 23:30  Measured in the menu (before VU_FAST): VU1 ~10 M pairs/s (~1.5 M pairs and ~1000 microprogram calls per vsync), stalls 9%, guest 5-7 vps. 60 vps needs ~90 M pairs/s: realistic only with a VU1 microprogram recompiler (microcode is uploaded via VIF MPG at run time: hash each program, generate C++ offline, rebuild, dispatch by hash) or a much leaner interpreter.
- 2026-12-10 00:15  VU1 census (PS2X_VU_CENSUS=<dir>, ps2_vu1_core.cpp): the game uses ONE VU1 microprogram for the menu scene, code image vucensus/vu1_b28250a155671b4f.bin (16 KB, uploaded once), 10 entry points. Pairs by entry: 0x13b0 66.8% (branches straight to 0x0e98 path), 0x0708 19.2%, 0x2d90 4.3%, 0x33e8 3.8%, 0x0240 2.6%, 0x0e98 2.3%, 0x0000 0.6%, 0x30e8, 0x2448, 0x2810. Hand-written clipper/transform code: 13 CLIPw, 19 XGKICK, flag reads = 9 FCAND + 10 FCOR + 1 FCGET (clip flags) + 6 FMAND (MAC), no status-flag reads. Disassembly: vucensus/vu1_b28250a155671b4f.dis (tools/vudis.py, first-pass decoder: lq/sq register fields may be swapped in the text).
- 2026-12-10 00:15  Plan for 60 vps: VU1 static recompiler for this program (python generator -> C++ functions per entry, linked into the runner, dispatched by code hash + start pc, interpreter fallback for any other image). Validate by differential runs (PS2X_VU_VERIFY: run compiled + interpreter on copies, compare VU mem/regs/GIF packets per call). Needs: immediate register writes with static stall/cycle accounting per block, clip-flag pipeline, MAC flags only where FMAND reads them (static liveness), Q/P latency, branch delay slots incl. the VI branch quirk, XGKICK packet output.

## 2026-12-10 00:20 VU1 compiled program: first verify run
- Verify run (PS2X_VU_VERIFY=1, VU_FAST=0): menu 3D at 6.8 vps with the accurate interpreter.
- Bug in vu1gen.py: IADDIU/ISUBIU imm15 was sign-extended; it is unsigned (16494 -> -16274 broke the
  0x0000 dispatcher, +0x4000 EOP bits wrong). Fixed, .inc regenerated (17 lines changed).
- 1-8 ulp diffs: interpreter MADD `acc + a*b` is contracted to FMA by clang (single rounding), compiled
  code rounds the product separately (closer to real VU). Verifier now tolerates |diff| <= 64 per word.
- Verifier logs at most 4 mismatches per start pc.

## 2026-12-10 01:40 VU1 compiled program: verify runs 2-3
- Snapshot replay tool: PS2X_VU_SNAP=<dir> writes in/comp/interp data+state at the first 3 mismatches;
  container harness (rep.cpp + traced .inc) replays the compiled code and shows which pc wrote a word.
- Remaining diffs were catastrophic-cancellation cases of MULA/MADDA/MADD: clang contracted the
  interpreter's `acc + a*b` into FMA. Added `#pragma STDC FP_CONTRACT OFF` (clang only) to
  ps2_vu1_upper/lower/core.cpp. Verify run 3 with PS2X_VU_VERIFY_TOL=0 (default): 0 mismatches.
- Found: the game MSCALs 0x0000 rarely, almost all programs start via MSCNT -> resume(), which bypassed
  the compiled path. resume() now calls execute(pc) when the last stop was a normal end. vu1gen sets
  state->pc to the pair after the E-bit delay slot; verifier compares the end pc too.

## 2026-12-10 02:05 VU1 compiled program WORKS (bit-exact)
- Offline differential harness: interpreter (ps2_vu1_core/upper/lower.cpp + stubs) built in the container
  reproduces the game's results bit for bit from snapshots; compiled code run on the same inputs.
- vu1gen fixes: branch in the delay slot of a branch (b2_/t2_, interpreter semantics: a taken delay-slot
  branch replaces the pending one and lands one pair later); exact-result path (FASTOK/RX/RX0) for
  zero/denormal/+-max FMAC results like normalizeFmacExactResult; pair budget (262144) on taken branches
  -> fall back to the interpreter; E-bit end writes state->pc.
- resume(): compiled path only when the last run ended normally (g_vu1LastEnded).
- PS2X_VU_SNAPALL=N samples inputs every N calls; 400 samples over 8 entry points: 400/400 identical.
- Compiled mode (PS2X_VU_COMPILED=1): menu 3D 6-7 vps -> ~11 vps. VU1 is no longer the bottleneck
  (vu1c run ~10% of the game thread, which now waits on the GS queue).
- New bottleneck: GS CPU backend, "alone" primitives (drawn serially on the GS thread: frame/depth overlap
  or texture aliasing the target) = 47-65% of GS-thread time, ~2000 prims/s. PS2X_ALONE_LOG histogram added.

## 2026-12-10 02:40 GS "alone" primitives
- PS2X_ALONE_LOG histogram: two classes, both "texture overlaps frame" (reason 2):
  A) ~3000 tristrip/s, frame fbp=112 CT24, texture tbp0=0 CT32 512x512 declared -> overlap only because of
     the declared size; B) ~10000 sprites/s, fbp=0 -> tbp0=0 (same buffer), abe=1, post effect.
- QueuePrimitive: tight spans (PS2X_GS_TIGHT_SPANS, default on): frame/depth pages from the vertex row bbox,
  texture pages from the UV bbox (s/q,t/q convex; point vs bilinear margins; REPEAT/CLAMP, mxl=0 only).
  Class A is now batched (alone 64% -> 34% of GS thread). vps unchanged ~11: GS thread still saturated.
- Next: [alonegeo] logs xy/uv of 400 class-B sprites (seen 40000..40400) to design batching of
  non-overlapping self-copies. Screen got locked during the last runs (screenshots = lock screen).
- patches_mbk2_all.diff regenerated; new untracked files in vu1_compiled_new_files.tar.

## 2026-12-10 09:10 GS copy strips in parallel
- [alonegeo]: class B = full-screen post effect drawn as 16 vertical 32-px sprites, frame copied onto itself
  (variant 1: v = y+7, point; variant 2: identity, bilinear at texel centres), abe=1.
- StripGroup (gs_cpu_backend.cpp, PS2X_GS_STRIPS default on): sprites that sample exactly their own columns
  of their own buffer (fst, integer, u==x, v scale 1, zmsk, no mip/region clamp) are collected while their
  columns are disjoint and drawn with runBands, one strip per worker, each with its own copy-on-miss page
  cache; main page cache invalidated after. Flushed from QueuePrimitive (non-strip prim) and from
  WaitInFlightUnlocked. Header: GSCpuBackend::DrawStripGroupUnlocked().
- Result: 11-12 -> 13-17 vps. ~500/s other self-copy sprites (alpha 0x440044, test 0x51001) still alone;
  [alonegeo] now logs alone #8000..8200 with clamp/alpha to see why they are rejected.
- movie_test.sh: background `caffeinate -u -t 25` loop for the whole script (screen locked mid-test twice).
- Visual check of strips/tight spans still pending (screenshots were the lock screen).

## 2026-12-10 09:35 row-local self sprites; cutscene reached
- Remaining alone sprites = horizontal blur strips (u = x +-4, v = y). DrawRowLocalParallelUnlocked
  (PS2X_GS_ROWLOCAL, default on): sprite sampling only its own rows of its own buffer -> parallel row bands,
  each with its own copy-on-miss page cache. GS-thread "alone" 25% -> 6%; 3D scene ~13-21 vps.
- Now raster-bound everywhere (~65 Mpx/s box over ~3 busy threads; heavy post-effect overdraw).
- Screenshots (valid this time): in-engine cutscene after New Game renders correctly (crystal hall, soldier).
  Speech bubble stays EMPTY at 196 s -> PS2X_SPRITE_HIST histogram of sprites (tex/clut/cell) to find text.
- frames_small/: VM-side PIL crops (staging full 3360x2100 PNGs times out).

## 2026-12-10 11:15 MMI instruction fixes (empty speech bubbles)
- Cutscene advances with X (soldier, girl, crystal hall, fight) but bubbles had no text.
- Text = glyph sprites (PSMT4HL/HH font in a CT24 buffer top byte), vertex colour R=0xff/0x88, G=B=A=0 ->
  transparent. Source: FUN_00109d08 computes colour = (c1*c2)>>7 with PEXTLB/PEXTLH/PMULTH/PSRLW/PCGTW/POR/
  PPACH/PPACB. translatePMULTH summed all products into one 64-bit value.
- Rewrote with EE/PCSX2 semantics (ps2_runtime_macros.h PS2_MMI_* + mmi_translation_helpers.cpp):
  PMULTH PMADDH PMSUBH PHMADH PHMSBH PMULTW PMULTUW PMADDW PMADDUW PMSUBW PDIVW PDIVUW PDIVBW,
  PEXEH PEXCH PEXEW PEXCW PROT3W PINTH PINTEH, PMFHI PMFLO PMTHI PMTLO (128-bit HI/LO = {hi,hi1},{lo,lo1}).
  Container test: 20000 random vectors vs reference, 0 failures. Full recompile via .do_dll_recompile.
- Builds: .ninja_deps had a corrupt record (ids restarting) -> every build was full; movie_test.sh deletes it
  once when console/.reset_ninja_deps exists. Incremental builds now ~6 min (mostly the final link).
- PS2X_GLYPH_LOG: first glyph sprites + the GS register writes before them; PS2X_FRAME_DUMP_AT/LEN: all prims.

## 2026-12-10 11:45 dialogue text works
- After the MMI fix: glyph colours 40404040 / f0f0f07c; menu text visible; speech bubbles show the dialogue
  ("Guard: Hurry, Your Highness! They're here!", "Princess: Yes, I know! I must complete the summoning!").
- Only PEXCH/PEXCW (125 each, XYZ2 packing), PMULTH (15) and PROT3W (4) occur in this game's code; the
  old PEXCW/PEXCH also gave a wrong Z in those vertex packers.
- 3D cutscene now ~25 vps (was 13-17).
- OPEN: intermittent main-thread crash, run 1 of 2: EeScheduler "thread 1 reached pc=0 from branch_pc=0x11c560
  ra=0" (FUN_0011c3c0 epilogue: ld ra,0(sp) read 0 -> stack slot clobbered by a callee, the virtual call
  jalr at 0x11c4f8/0x11c534). Run 2 with the same binary: no crash.
- 12:10 8-min run (X every 8 s): cutscene continues to ~480 s with dialogue ("Man: Princess Mycella of the
  Mystics, you clearly misunderstand us.", "Mycella: Your civilization stands on a foundation of blood!"),
  ends on the summoning beam. No crash in 3 more runs (pc=0 crash ~1/4; PS2X_RAMDUMP_PC0 + [pc0] stack
  dump armed). movie_test.sh: screenshots to 480 s (window region, jpg), sleep = gap between shots.

## 2026-12-10 12:30 GAMEPLAY REACHED
- 13-min run (X every 8 s): summoning, "Cat: Aiya! What have we here?", "One week later...", then in-game:
  Musashi in the forest with HUD (health/BP bars, compass), sword swings on X. No crash, no new DLL.
- Gameplay speed ~9 vps (forest scene) -> GS raster bound; next perf work is the per-pixel path.

## 2026-12-10 13:20 user-reported glitches
- FMV audio = white noise (capture: RMS ~15000, lag-1 autocorr 0.03, L/R uncorrelated; in-game music 0.99).
  Disc PSS audio is good PCM16 LE (SShd type 1, 48 kHz, 2 ch, interleave 0x200). Game PCM callback
  FUN_0012a270 skips the 4-byte "ff a0 00 00" sub-header itself. Cause: MPEG stub queues the callback as a
  guest invocation pointing INTO the game's PSS ring; by the time it runs the ring was refilled/wrapped.
  Fix: MpegStreamCallbackEvent.bytes = host copy of the audio payload; dispatch guestMallocs a buffer, copies,
  frees on completion (PS2X_MPEG_AUDIO_COPY=0 disables). [mpegaud] logs first audio payloads.
- Red/white translucent giant triangles in the 340-410 s cutscene (light-beam effects): captured with
  PS2X_DISP_WINDOW=from,to,every + PS2X_DISP_DIR (framebuffer PPM dumps, independent of window position).
  Next run: PS2X_FRAME_DUMP_AT=352 to get the primitives.
- VU1 generator: 'auto' entries (pair after every E-bit delay slot) -> 0x20a8 covered; second program
  e2b76fbd360e40ff (gameplay) compiled too. Gameplay ~10.6 vps.

## 2026-12-10 14:05 FMV noise root cause + red triangles capture
- FMV audio: compared the SPU2 AutoDMA blocks (PS2X_ADMA_DUMP) with the PSS audio track extracted from the ISO
  (PSS at ISO 0x1c8830, 0x4fd030, 0x7b51830, 0xf052030; private stream 1, payload[4:]). The bytes are real
  stream data but out of order: 4 KB slots swapped, others 2 packets (8132 bytes) ahead, at odd offsets ->
  16-bit PCM read misaligned = static. Not SIF (no unaligned sceSifSetDma: [sifx] silent), not a refused
  callback (accepted=4500, refused=0).
  Cause: MPEG stream callbacks were queued as GuestInvocationKind::RpcCallback, and EeScheduler (fix of
  12-09 11:25) lets a pending RpcCallback start NESTED on top of a running invocation. Callback N+1 started
  while callback N was inside memcpy into the game's PCM ring (FUN_00129120 slot ring: +0 base, +4 slot size,
  +8 write offset, +0xC slots, +0xE read slot, +0x10 write slot) -> same write offset, overlapping packets.
  Fix (MPEG.cpp): stream callbacks use GuestInvocationKind::HleCall (never nest). Also: ordered audio queue
  with retry when the callback returns 0 (ring full), like real libmpeg (PS2X_MPEG_AUDIO_RETRY=0 disables,
  PS2X_MPEG_AUDIO_LOG=1 logs). SIF: sceSifSetDma now aligns like the DMAC (src &~15, size rounded to 16;
  PS2X_SIF_HWALIGN=0 disables; PS2X_SIF_XLOG=1 logs unaligned requests).
- Red triangles: PS2X_RED_LOG=1 ([redframe] for frames >12.5% saturated red) + PS2X_RED_FDUMP=N
  (+ _AFTER=s) dumps every primitive of the next N displayed frames. Bad prims: t5 fans, tbp=11104 PSMT8
  128x64, alpha 0x48 (additive), vertices (2299.3,2267.3 z=16777211), (511.9,447.9), (-0.1,-0.1), q ~1e-31,
  colour 636363xx -> broken geometry from the VU1 path inputs. VU_VERIFY over 1.9 M calls: 0 mismatches
  (compiled == interpreter), but that run was too slow to reach the scene.
- EE VU0 macro bugs fixed in the recompiler (vu_translation_helpers.cpp): VDIV x/0 gave 0 (PS2: +-max),
  VRSQRT ignored fs and gave 0 for 0 (now ps2_frsqrt_slow(fs,ft)), VSQRT -> ps2_fsqrt_slow. Game uses
  VDIV x20 (1/w, vf0.w/vf8.w...), VRSQRT x8 (vf0.w/sqrt), VSQRT x3. Recompile + test running.
- New diagnostics: PS2X_DISP_SCALE (downscaled window dumps), PS2X_ADMA_DUMP.
- recompile_dll.command copies the generated headers with rsync -c (unchanged header = no full rebuild).

## 2026-12-10 15:20 red triangles: root cause = VU0 random register (VRGET/CTC2 R)
- FMV audio fix verified: SPU2 AutoDMA blocks == PSS audio track from the ISO, in order (599/599 blocks);
  noisy blocks 12157 -> ~20 (real transients).
- Red triangles chain: VU1 b282 @0x240 draws additive fans (tbp 11104) with vertices clamped to the screen
  corners because the object matrix uploaded by the EE (VIF UNPACK V4-32 to qw 40..43) has X/Z rows of
  0x7fffffff/0xffffffff (PS2 max). VU_VERIFY in the red frames: 0 mismatches -> VU1 is innocent.
  EE objects (light-beam effect, base -80,65,80): matrix +0x00, angles +0x40, scale +0x60 (36,36,14),
  rotation speed +0x70 (0, 0.01, 0), colour +0x80; ~90 instances, angle.y = 0xd52c2e1a (-1.18e13).
  The angle comes from the game's random-vector helper FUN_0013be20: VILWR seed from VU0 mem, LCG
  (x*0x41c64e6d+0x3039) on the EE, CTC2 -> R, VRGET -> vf (expects a float in [1,2)), (r-1)*range.
  Recompiler bugs: CTC2 to R stored the raw 32-bit LCG value (PS2 keeps 23 bits, exponent 1.0), VRNEXT
  /VRINIT/VRXOR were invented LFSRs. Fixed (vu_translator.cpp, vu_translation_helpers.cpp) with PCSX2
  semantics. Also: VU0 macro VILWR/VISWR/VLQI/VSQI/VLQD/VSQD read/wrote EE RAM 0x0..0x3FF0 instead of VU0
  data memory, and VSQI/VSQD had fs/it swapped -> now runtime->memory().getVU0Data(), qword & 0xFF.
  The game uses VSQI x12 (0x11ea9c, 0x134a80.. -> VU0 microprogram inputs) and VILWR/VISWR x6 (seeds).
- Other fixes this round: VU0 macro VDIV/VSQRT/VRSQRT PS2 semantics; VU0 microprogram cycle cap 4096 ->
  1<<20 (PS2X_VU0_MAXCYCLES; none exceeded 4096 in the test).
- Diagnostics added: PS2X_WATCH=addr,..(max 4) + PS2X_WATCH_FROM=tick ([watch] innermost function that
  changed a guest word; checked after every dispatched call and every scheduler step), PS2X_RED_FDUMP also
  enables per-call VU1 verification for those frames and saves inputs of calls emitting |Q|<1e-20
  ([vubad], vusnap/bad<n>_in_*.bin), PS2X_RAMDUMP_BAD=file (EE RAM at the first bad call).

## 2026-12-10 15:45 RED TRIANGLES FIXED (verified)
- Watch run confirmed: angle.y of the beam objects written by FUN_0013be20 (random vector) -> d52c605e, then
  FUN_00116c28 (±π wrap, can't fix a huge value) -> d52c2e1a.
- After the recompile with the VU0 R-register/VRGET and VU0-memory fixes: vsync 12450..14487 covered,
  0 [redframe], 0 [vubad]; the "Man on the stairs + Mycella" scene renders clean (disp_win12, runs/sheet12.png).
  No pc=0 crash, FMV audio callbacks accepted=5500 refused=0.
- patches_mbk2_all.diff regenerated (git diff without runner/register_functions.cpp, + untracked
  ps2_diag_counters.h and vu1_compiled_common.h; vu1c_*.inc are generated by console/tools/vu1gen.py).
- movie_test.sh still has diagnostics on (RED_LOG/RED_FDUMP/RAMDUMP_BAD fire only on red frames,
  DISP_WINDOW dumps 330-440 s at scale 2, SIF_XLOG, MPEG_AUDIO_LOG).

## 2026-12-10 18:25 PERFORMANCE: GS rasterizer on the M1 GPU (Metal)
- Profile (macOS sample, cutscene, CPU GS): GameThread 100% busy but 41% of it blocked in
  GSCpuBackend::Enqueue (GS queue full); GSThread ~93% + 5 raster workers ~57% each = ~3.8 cores of
  software rasterization (WritePixelFor, DrawPrimitiveRows, SampleTextureAxes). GS = the bottleneck.
  The 640 s sample landed on an idle screen (60 vps), so no gameplay profile yet.
- New: ps2xRuntime/src/lib/gs/gs_metal_raster.mm + include/runtime/gs/gs_metal_raster.h,
  shader source gs_metal_shader.inc (generated from gs_metal_tables.metal [tables taken from
  ps2_gs_memory.cpp] + gs_metal_body.metal). Untracked batches (one target, no texture page written by
  the batch) are drawn by a Metal compute kernel straight into GS VRAM (newBufferWithBytesNoCopy; VRAM
  now allocated 16 KB aligned in ps2_memory.cpp). CPU bins primitives into 16x16 tiles; one thread per
  pixel applies its tile's primitives in submission order -> same result as the serial CPU draw. Port of
  WritePixelFor/combineTexture/sampling/CLUT/swizzle; triangle z in double-float (no double on GPU);
  lines expanded to point records on the CPU (Bresenham as DrawLine).
- GSCpuBackend: TryDrawPendingOnGpuUnlocked() in FlushPendingAsyncUnlocked; GPU batch counts as in
  flight (WaitInFlightUnlocked waits for it first); consecutive GPU batches chain without waiting (Metal
  queue order, max 8 outstanding). Skipped (CPU path) when the texture page cache holds a stale copy or
  a target format is not drawable. Texture page cache invalidated after a GPU batch.
- Env: PS2X_GS_GPU=1 (movie_test.sh default 1), PS2X_GS_GPU_VALIDATE=N (redraw every Nth GPU batch on
  the CPU and compare VRAM; [gsgpu-val]). CMake: .mm compiled as CXX with -xobjective-c++ -fobjc-arc,
  links Metal + Foundation (APPLE only; other platforms return false from the GPU path).
- Validation run (VALIDATE=25, to 420 s incl. the cutscene): 8500 validated batches, 0 bytes differ.
  Screenshots correct. [gsgpu] stats line every 5 s.
- 19:00 GPU path tuned (runs/movie_test_cpu.log = CPU baseline, runs/movie_test_gpu*.log):
  * Batches chain on the GPU without waiting; several batches per command buffer (serial compute
    encoder, kBatchesPerCommit=4, max 6 command buffers outstanding), Kick() on idle flushes.
  * Waits only when needed: FlushPendingForUnlocked(reason, readPages, writePages) +
    m_gpuWritePages/m_gpuReadPages; TEXFLUSH, idle flush, CLUT loads and transfers no longer wait
    unless they touch pages GPU work in flight reads/writes. Host->local uploads that would conflict
    are queued on the GPU instead (gsUpload kernel, atomics for sub-word pixels).
  * 8x8 tiles, one threadgroup per occupied tile (tile list), not per bbox tile.
  * GPU waits fell from ~1000/s to ~50/s (drawAlone, strip groups, capture, some CLUT).
  * Result (same script, same input): cutscene stretch 1.75x the CPU baseline; vsync at the end of the
    420 s run 16509 vs 15872 (the tail is a lighter scene). Validated bit-exact earlier (VALIDATE=25).
  * [gsgpu] lines: batches/uploads per s, GPU busy %, wait %, and waits/s by reason.
- spanMask (page sets) rebuilt from 64-bit words: libc++ bitset shifts go bit by bit and cost ~10%
  of the GS thread.
- TEXFLUSH with the GPU path no longer flushes the queued primitives (bigger batches).
- Remaining GS-thread cost: CPU rasterization of "alone" primitives and copy strips (feedback
  effects), QueuePrimitive bookkeeping, ExpandClut per palette, uploads. GameThread: VU1 + waiting.

## 2026-12-10 21:25 Gameplay speed work (test now skips the opening movie)
- movie_test.sh pad script: Start at 8 s skips the pre-rendered movie, Start/Start/Cross/Cross at 20-34 s
  through the title (pressing too early skipped the title scene and hung on "Now Loading"), then Circle
  every 2 s (Circle advances event dialogue; Cross does not) + Up. The in-engine intro (~4.5 min) cannot
  be skipped; gameplay (forest, "One week later...") starts ~300 s in. Samples at 300 s and 420 s.
  Old long-intro variant kept as movie_test_long_intro.sh.
- Gameplay was ~19.5 vps (GPU GS). Game-thread profile: vuCompiledKick 18% (byte-by-byte packet
  gather + FNV hash) -> rewritten with memcpy runs, hash only in verify runs; VU0 microprograms ~21% in the
  interpreter -> compiled: census now dumps VU0 images (vucensus/vu0_<hash>.bin), tools/vu1gen.py --vu0
  (4 KB code mask 0xFFF, data mask 0x0FF0, namespace vu0c_), runtime vu0CompiledLookup via
  src/lib/vu/vu0c_registry.inc (image 4738154ad3eccb4e). resetScheduler only when the interpreter runs.
- GPU GS: persistent 96 MB shared ring for per-batch data (no MTLBuffer per batch), max 24 command
  buffers in flight, uploads do not count toward commit grouping.
- Audio stutter = game below full speed: SPU2 output is produced in step with emulated time
  (audio_rate ~ 48000 * vps/60), so the host buffer underruns. Fix is speed (or time-stretching).
- OPEN pc=0 crash (again, ~1 in 4 runs; this time on the princess scene): FUN_0011c3c0 frame at
  sp=0x1fffc00 has its 32 bytes (ra, s1) overwritten with vector data (0,0,0,1.0 / 0x74ad,0x742a,
  0x78c, 0.0038) during its virtual calls (jalr 0x11c4f8/0x11c534). Value watch (PS2X_WATCH_VAL) is
  too noisy there (vector routines 0x117300/0x117b70/0x1172d0 legitimately write 1.0 to that slot when
  their frames are there). Suspect a dangling pointer to a stack buffer used later (thread/callback
  timing). runs/movie_test_pc0crash.log, ramdump_pc0.bin.

## 2026-12-14 (morning) — GS thread work, audio, detectors
- GS queue: m_queueCompleted atomic, notify only with waiters; Enqueue notifies only when queue was empty (wasEmpty computed right after the wait — deadlock fix).
- Page bitsets: spanMask from 64-bit words (cached), markPages/anyPage per word, markPages memo (16 entries, epoch bumped in ClearPendingUnlocked).
- VIF1 UNPACK fast path (no mask, mode 0, cl==wl, vl<=2): VIF1 ~9% -> ~1.5% of game thread.
- Audio: WSOLA time-stretch when game speed < 0.93 (PS2X_AUDIO_STRETCH=0 disables). Choppy cutscene audio fixed (user confirmed).
- Copy strips (sprites sampling their own framebuffer) now go to the Metal GPU: a gsCopy kernel snapshots VRAM in-order before the group, the raster kernel reads textures from buffer(7) (VRAM or snapshot). Group start no longer waits for the GPU.
- Detectors: PS2X_WATCH_CLOBBER (default 0x1fffc00) fires also on dead frames (no crash in that run) — too noisy to prove the pc=0 cause alone.
- Gameplay speed before strips-on-GPU: ~19-20 vps (target 60). Game thread ~35% waiting on GS queue -> GS thread is the bottleneck.
- Plan: strips/feedback on GPU -> VU1/VIF1/GIF worker thread (PS2X_MTVU) -> shared GLSL shader (SPIRV-Cross) -> Vulkan backend for Windows/Linux.

## 2026-12-14 (midday) — pc=0 crash fixed, MTVU worker
- **pc=0 crash root cause (fixed):** PS2Runtime::dispatchGuestBranch treated "callee came back with pc == its entry"
  as "returned" (meant for HLE stubs). Recursion through vtables (c3c0 jalr -> 0x2b7448 -> jal 0x11d430 -> jalr ->
  0x2b7448) stopped at a safe point right at the inner 0x2b7448 entry also leaves pc == entry, so c3c0 continued at
  0x11c53c with d430's sp (0x1fffc00) and its epilogue loaded ra=0 / s0=0x2b745c / s1=0x74ad (matches [pc0] dump).
  Now also requires sp == sp at call. First run after fix: no pc=0 through intro + gameplay.
- **PS2X_MTVU=1 (default in movie_test.sh):** VIF1 + GIF path3 DMA data copied at kick and run in order on a worker
  thread (ps2_memory.cpp, ps2_mtvu.h). ps2MtvuSync() on VU1 mem, GIF/VIF regs + FIFOs, GS priv regs,
  direct GS stubs, submitGifPacket/processVIF1Data/tryProcessNative* from the EE. EE now ~60% idle (waits in
  readIORegister poll at FUN_00290070).
- Pipeline now: worker (VU1 ~55%, rest blocked on GS queue) -> GS thread (waits ~25% on Metal) -> GPU at ~82% busy.
  Gameplay 25-29 vps, intro often 60. Next: find what costs GPU time (PS2X_GPU_EXPERIMENT=<s> cycles kernel modes
  0 normal / 1 no pixel work / 2 no textured prims every 10 s and logs [gsgpu-exp]).
- Frame dumps: screen-region screencapture removed (it captured the user's desktop). PS2X_MOVIE_DUMP_EVERY=600 makes
  the runtime write frames_mb/disp_NNN.ppm itself.
- GS: markPages/anyPage skipped for a primitive with the same spans as the previous one (no self-alias, untracked).

## 2026-12-14 (afternoon) — GPU rasterizer moved from Metal to Vulkan (user: "use MoltenVK, no Metal")
- New ps2xRuntime/src/lib/gs/gs_vk_raster.cpp implements the same GSMetal::Raster interface with Vulkan compute.
  Built on every platform; the Vulkan library is dlopen'ed at run time (PS2X_VULKAN_LIB, else
  @executable_path/libMoltenVK.dylib, libMoltenVK.dylib, libvulkan.1.dylib, /opt/homebrew/lib/...; vulkan-1.dll;
  libvulkan.so.1). Headers vendored in ps2xRuntime/third_party/vulkan/include. gs_metal_raster.mm is out of the build.
- VRAM is imported with VK_EXT_external_memory_host (16 KB aligned allocation, already in ps2_memory.cpp).
  Snapshot buffer device-local; 96 MB(+16 MB) mapped ring; 2 dynamic storage buffers (prims, words) + push constants.
- Shaders: src/lib/gs/shaders/gs_vk_{raster,upload,copy}.comp (GLSL, ported from the Metal kernel; 16-bit target writes
  use atomicAnd/Or), compiled offline by shaders/make_vk_shaders.py into gs_vk_shaders.inc (SPIR-V, Vulkan 1.1).
  MVK_CONFIG_FAST_MATH_ENABLED=0 is set before instance creation (depth double-float math).
- Shared CPU packing code moved to src/lib/gs/gs_gpu_pack.inc.
- Tested in the cloud container on Mesa llvmpipe with the Khronos validation layer: uploads, flat sprite, textured
  sprite and snapshot copy strip all bit-exact, no validation errors. MoltenVK 1.4.2 installed via Homebrew.
- run_movie_test.command: a console/.do_script file (containing a script name) runs that script once instead.

## 2026-12-14 evening — paraLLEl-GS renders the game (PS2X_GS_PGS=1)
- Root cause of black screen / compute_page_rect hang: the VIF1 interpreter forwards an IMAGE tag alone when its
  data lands in a later DMA chunk, then re-sends the data behind a synthesized IMAGE tag (fine for our packet-based
  renderer). paraLLEl-GS is a per-path stream parser: it ate the synthesized tag as pixels and lost sync forever.
  Fix: include/runtime/gs/gif_norm.h (GifPathNormalizer) strips the synthesized tag in GSPgs::Gif (per path).
- paraLLEl-GS on MoltenVK verified with synthetic draws (untextured, textured, RT/texture overlap): all correct.
  Note: game writes PRMODECONT=1 itself; synthetic tests must too.
- Tools: console/pgs_replay.command (+ sandbox/pgs_replay.cpp in parallel-gs) replays PS2X_PGS_RECORD streams
  headless, dumps scanouts/VRAM, env knobs PGS_STOPREC/PGS_PREFILL_AT/PGS_PATCH_AT/PGS_SELFTEST.
  tools/gsstream.py decodes a recorded stream; tools/vramview.py renders a VRAM PSMCT32 region.
- First full run: correct picture, no hang. Intro cutscene 60 vps, gameplay ~49.5 vps (own Vulkan renderer: ~31).
- Profile (gameplay): EE GameThread ~84% busy (16% waiting in ps2MtvuSync from the game's idle-wait loop
  FUN_00290070 polling D1/D2_CHCR, VIF1_STAT, VPU_STAT, GIF_STAT); MTVU thread 63% in VU1 compiled code;
  bridge thread waited 31% in Granite PerFrame::wait -> init_frame_contexts raised 4 -> 12.
- PS2X_PGS_RECORD now off by default in movie_test.sh.
- Perf work after the picture fix (gameplay ~45-49 vps; intro 60):
  * bridge: batch-drains its queue (one lock per batch), notify only on empty->non-empty; readback ring of 3
    with non-blocking fence polls (no GPU wait per vsync); frame contexts 12.
  * VU0 VCALLMS: resetState() instead of reset() (pipeline model cleared only when interpreting).
  * EE: timers/IPU advanced in 256-cycle batches; serviceIpuDma caches the fromIPU CHCR pointer;
    ps2xWatchCheck only when PS2X_WATCH*/CLOBBER set.
  * vu1gen.py: registers in locals with RAII write-back; VU1 dispatch switch only for entries + BAL returns
    (VU0 keeps all); 4-lane vector FMAC path (clang/gcc vector_size; MSVC would need a fallback) with exact
    scalar fallback per lane. VU0 compiled 3x faster; VU1 almost unchanged -> measuring with [vu1stat].
  * Backups: tools/vu1gen.py.pre_locals, tools/vu1gen.py.pre_simd.

## 2026-12-14 23:10 Saves + Continue work
- User saves (PS3 .PSV exports, 100% file) converted with tools/psv2folder.py into disc/mc0 (BASLUS-20983GAME03,
  GAME05, SYS); identical to a PCSX2 folder save the user supplied.
- MemoryCard.cpp: fds now lowest-free from 0 (MCMAN behaviour); Musashi reads saves via fd 0 regardless of the
  Open result -> every read failed before (empty slot list). [MC] Open/Read/Close now logged.
- Continue loads MenuDLL at 0x9f7cd0 (New Game: 0x9fb0d0). Second copy recompiled from ramdump_overlay.bin
  (disc/SLUS_209.83.dllB, SLUS-20983.dllB.toml -> outputB, recompile_dllB.command, ~12 s), renamed *_ovB by
  tools/make_menudll_b.py into src/runner/menudll_b.cpp; DllLoadHook calls ps2xMenuDllSelect(base) to switch the
  function-table range. Result: Continue -> file 1 -> in the forest with HUD, ~47 vps.
- load_probe.command: Start, CONTINUE, file 1 (cross x5), frames every 0.5 s in disp_load/.

## 2026-12-15 00:00 Display freeze fix + where gameplay time goes now
- Readback ring bug (mine, same evening): with the GPU >3 frames behind, slots were overwritten unfinished and
  nothing was published -> window froze on an old frame (slot menu without boxes/text). Now the oldest in-flight
  slot is waited for and published before reuse. Slot menu correct (matches the replay and the built-in renderer).
- PS2X_AUDIO_CAPTURE no longer set by default in movie_test.sh (WAV fseek per audio block, ~3% game thread).
- game_perf.command: Continue -> file 1, samples at 75 s. Gameplay (forest): guest_vps ~47.
  [pgsstat]: per frame 20.2k prims, 36 render passes, ~52 copies, ~198 CLUT loads, 21.3 ms/frame.
  Profile: bridge thread 41% blocked in Granite PerFrame::wait (GPU behind), EE idle 36%, MTVU idle 58%
  -> GPU-bound (paraLLEl-GS compute through MoltenVK on the M1). MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=0 gives
  60 vps but vkQueueSubmit2 fails (-4, device lost) and every frame is black: not usable; default kept (1).

## 2026-12-15 — M1 GPU analysis (forest from the save, offline replay of pgs_game.bin)
- `ioreg` IOAccelerator "Device Utilization %" reads 89-96% during a single replay: the 7-core M1 GPU is genuinely saturated (earlier "two replays don't slow each other" was wrong; 3 parallel replays do slow down).
- Ablations (gspatch on PRIM/TEST): no alpha blend ~-2%, no fog ~-2%, no texture+test ~-23% (16.8 ms vs 21.8 ms). Coarse tile size 3..6 makes no difference -> binning is not the cost; per-tile shading of the one ~20k-prim pass is.
- Render passes per frame were 35.6, almost all TexHazard: the game post-processes the framebuffer in 32/64-px vertical strips that sample the FB in place; page-granular hazard tracking flushed on every strip.
- Fix (third_party/parallel-gs, env `PGS_NO_SPLIT=1` disables): `compute_page_rect` now gives a block mask for single-page-column rects; FB-write and texture-read rects are split at page-column boundaries (`compute_page_rects_split`). Passes/frame 35.6 -> 21.8, image sum identical (16370475), ~4% faster.
- MVK fast math: ~4% faster in replay, identical image sum; still off by default (was disabled earlier for a reason).
- Diagnostics added: `PGS_RP_STATS=1` prints flush reasons / pass sizes ([rpstat]); `PGS_COARSE=n` overrides coarse tile size for big passes. No xctrace on this Mac (Command Line Tools only).
- Live check (game_perf2.command, Continue -> file 1, forest): 22 passes/frame, 19.6 ms/frame, guest_vps 51 (was ~47). 
- game_perf2.command = game_perf with a build; its stop timer now starts when play starts (the old 130 s timer fired during the build and stopped the run at 6 s).
- Diffs: patches_mbk2_all.diff regenerated; paraLLEl-GS changes are in patches_parallel_gs.diff (separate git repo).
- Next: remaining cost is ubershader shading of the ~20k-prim forest pass on a saturated 7-core GPU (needs ~15% more). Shader edits need slangmosh (Granite tool, GRANITE_SHADER_COMPILER=ON) — not built yet.

## 2026-12-15 morning — forest gameplay reaches 60 fps on the M1
- Live (game_perf2.command, save -> forest): guest_vps 58.3-60.0, pgsstat 16.6-17.7 ms/frame (was 19.6 / 51 vps). Frame dumps frames_mb/disp_009/011 render correctly (check_0912.png).
- Cost breakdown on the replay (shader ablations via PGS_UBER_SPV): the ubershader's shading is only ~6-7 ms; the rest was ~500 small dispatches/frame (texupload 243, clut 121, vramcopy 70, render 3x22) at ~10-20 us each under MoltenVK.
- Fix 1: palette (CLUT) loads. The serial single-workgroup clut_write (one dispatch per split, 121/frame) is replaced by gs/shaders/clut_write_par.comp: one workgroup per CLUT instance, each halfword resolves the latest upload that wrote it, chain info packed in CLUTDescriptor.instance bits 10-23 (kind/value). One dispatch per flush (~20/frame). Image sums identical. `PGS_CLUT_SERIAL=1` restores the original path.
- Fix 2: ubershader SPIR-V recompiled with current glslang without spirv-opt (~7% faster through SPIRV-Cross/Metal than the shipped optimized SPIR-V). `PGS_UBER_BUILTIN=1` restores the shipped one.
- Both SPIR-V blobs are embedded in gs/shaders/pgs_extra_spirv.hpp (console/tools/spv2hpp.py); slangmosh.hpp picks them by default. Overrides for experiments: PGS_UBER_SPV=<file>, PGS_CLUT_SPV=<file>.
- Toolchain: glslang built at ~/PS2Recomp/tools_ext/glslang (StandAlone/glslang). console/uber_test.command and clut_test.command compile console/shader_work/*.comp and A/B them on pgs_game.bin. Shader ablation macros in shader_work/ubershader.comp: ABL_NOTEX, ABL_NORESOLVE, ABL_NOBIN, ABL_EMPTY, ABL_NOLOOP.
- Replay stats: dispatch counts per call site, barriers, fills ([granite]/sites lines at the end of pgs-replay). Timing-only skips: PGS_SKIP_RENDER/SETUP/TEXUP/COPY/CLUT.
- Next candidates if other areas are slower: batch the ~243 texture-upload dispatches per frame; vram copies (70/frame).

## 2026-12-15 late morning — walking around, input, more shader work
- Input: the character moves with the LEFT STICK only (d-pad does nothing in gameplay). ps2_pad.cpp keyboard: WASD = left stick, IJKL = right stick (camera), arrows = d-pad (was WASD = d-pad). Pad script gained stick pseudo-buttons lup/ldown/lleft/lright/rup/rdown/rleft/rright.
- game_explore.command: Continue -> file 1, then ~3 min of stick walking + attacks (frames in frames_mb, sheet_explore*.png). First stick run fell into water -> GAME OVER screen (renders fine).
- Walk recording pgs_walk.bin (PS2X_PGS_RECORD_FROM=10350, game_walkrec.command): open areas cost ~21 ms/frame before the fix below; ubershader shading ~11 ms of it, texture sampling ~6 ms (ABL_NOTEX). Replacing the fetch with a constant saved little -> cost is code size/register pressure, not the fetch.
- Fix 3: OPT_TRILOOP in gs/shaders/ubershader_pgs.comp (default on, PGS_NO_OPT_TRILOOP to compile the old form): both trilinear taps share one sampling site. Identical image sums; walk replay ~10% faster, forest ~4%.
- Live walk after all fixes: guest_vps 59.6-60.2 throughout, one 57.3 sample. The post-Continue stage load still drops to ~25-30 fps for ~4 s (230 copies/250 palettes per frame while streaming).
- Tried, no gain (kept off): compute replacements for vkCmdFillBuffer/CopyBuffer in flush_transfer (PGS_COMPUTE_FILLS=1, shader buffer_ops.comp); MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=1 (=0 crashes).
- Embedded SPIR-V (gs/shaders/pgs_extra_spirv.hpp): pgs_spv_ubershader (ubershader_pgs.comp), pgs_spv_clut_write_par, pgs_spv_buffer_ops. Regenerate: compile with tools_ext glslang (-V --target-env vulkan1.1 -DFEEDBACK_COLOR=0 -DFEEDBACK_DEPTH=0, GL_GOOGLE_include_directive) then tools/spv2hpp.py.

## 2026-12-15 afternoon — VRAM copy fast path, Linux/Windows build check
- Fix 4 (gs_renderer.cpp flush_transfer/copy_vram): a copy batch whose copies write disjoint VRAM pages (or a single copy) skips the linked-list prepare pass and its clears; the copy pass sees clear hazard bits and takes the exclusive path exactly as before. Hazard bits are cleared lazily (copy_hazard_bits_dirty). PGS_FULL_COPY_PREP=1 restores the old path. Identical image sums on all three replays; forest 14.0 -> 12.1 ms/frame, walk heavy segment 19.5 -> 16.5, warp 41 -> 34. Copy batches: ~26 disjoint vs ~3 overlapping per frame.
- Live walk test after fix 4: 60.0 vps through the whole walk; the post-Continue warp-in effect (white flash + blue orb, ~5 s) now 45-51 vps (was 35-38). Recording: pgs_warp.bin (game_introrec.command, PS2X_PGS_RECORD_FROM=2420). Its remaining cost is mostly render passes (~20 ms of ~34) on full-screen additive sprites.
- No gain, left opt-in: page-local hazard clears (PGS_PAGE_HAZARD_CLEAR), one-dispatch multi-range fills (PGS_BATCH_FILLS, shader multi_fill.comp).
- Linux x86-64 build check (cloud container, gcc 13 and clang 18): ps2_runtime, ps2_iop, parallel-gs all compile after one fix: top-level CMakeLists.txt now adds -msse4.2 for x86 GCC/Clang/clang-cl (the runtime uses SSE4.1 intrinsics; it failed before with "target specific option mismatch"). menudll_b.cpp compiles with gcc. The runner itself (45k generated files) was not built there.
- Windows: the compiled VU code uses GCC/Clang vector extensions, so plain cl.exe cannot build the runtime; CMake now stops with a clear message unless the compiler is clang-cl (cmake -T ClangCL), override PS2X_ALLOW_PLAIN_MSVC=ON.
- Debug overhead removed from the hot path: EeScheduler called ps2xWatchCheck after every scheduled function even with no watch set (now gated like the dispatcher's); the Musashi fade/movie/alpha trace hooks (wrapping gsSyncPath, gameTick, ...) were installed whenever PS2X_PERF_LOG was set — i.e. in every test run — and now need PS2X_TRACE_HOOKS=1.
- Live walk test after this: 60.0 vps throughout; warp-in 44/51 for its ~5 s. Warp's main pass: 2258 prims with 253 textures on a full-screen additive burst (passes dump with PGS_RP_STATS=1 PGS_RP_FROM=<seq>).

## 2026-12-15 afternoon — light bursts / flashes (warp-in after Continue as the test case)
- The flash frame: ~2.3k-3.8k prims but ~9 M shaded pixels/frame (40 screens of overdraw: big additive sprites and light-ray triangles), plus ~110 texture-streaming cycles per frame (upload texture + CLUT, draw, overwrite the same VRAM slot) -> ~110 copy batches, ~110 CLUT dispatches, ~240 texture decodes per frame. tools/gsprims.py <stream> <first_vsync> <count> prints exact clipped coverage per state.
- Metal register pressure proxy: tools/mslinfo (built by mslinfo.command/regs_test.command) compiles the MoltenVK-dumped MSL (MVK_CONFIG_SHADER_DUMP_DIR) and prints maxTotalThreadsPerThreadgroup; the ubershader was at 512-576 (high register use), STRIPALL 704, EMPTY 1024.
- Fix 5 (per-pass VARIANT_FLAG_NO_MIPMAP_BIT, bit 7): when no prim in the pass is mipmapped/trilinear (this game: TEX1=0x60 everywhere) LOD/trilinear code is compiled out. Identical images; walk -16%, flash -8%. PGS_NO_MIP_VARIANT_OFF=1 disables.
- Fix 6 (VARIANT_FLAG_EAGER_RESOLVE_BIT, bit 8; shader loop moved to gs/shaders/uber_loop.h, instantiated twice): resolve the pending pixel before a primitive that could need it, so the new pixel is never live across the resolve (register proxy 576 -> 640). Chosen per pass when the mean scissor-clipped prim bbox >= 2000 px (PGS_EAGER_AREA, PGS_EAGER=0/1 to force, PGS_EAGER_LOG=1 to print). Flash passes ~6300 px -> eager (-13..16%); forest ~255 px -> classic (eager there would be +10%). Identical image sums.
- Live after fixes 5+6: flash 50.3 / 57.6 vps (was 44/51, originally 35-38); rest of the walk 60.0.
- Measured, no gain (kept opt-in): eliding back-to-back memory barriers in Granite (PGS_ELIDE_BARRIERS=1). Skipping ALL barriers (unsafe, timing only) was -16% on the flash: the remaining flash cost is the serial copy -> CLUT -> texture-decode chain per streamed texture (~440 dependent steps/frame).
- Fix 7 (gs_interface.cpp flush_pending_transfer + page_tracker write_gen): redundant host->VRAM upload elimination. The flash re-uploads the same texture/CLUT payload to the same slot ~98.7% of the time. Each complete upload is memoised by (BITBLTBUF, TRXPOS, TRXREG) with its payload and the write generation of every destination page; a repeat is skipped only if the payload is byte-identical, no page has pending FB access and no page was written since (all writes - FB, copies, transfers, host writes, clears - bump write_gen). PGS_NO_UPLOAD_DEDUP=1 disables, PGS_DEDUP_LOG=1 logs. Replay: flash skips 80k of 82k uploads, copies/vsync 212 -> 8, barriers 686 -> 100, ~27 -> ~16.5 ms/frame; identical image sums on game/walk/warp.
- Live after fix 7 (game_explore: Continue -> warp-in -> 3 min walk/attacks, particle effects): guest_vps 58.6-60.2 for the whole run, warp-in included (was 50.3/57.6). Frames correct.

## 2026-12-15 — controllers (console-controller skill)
- console/controls.json (layout playstation; raylib maps pads by position, so the same file serves DualSense/DS4, Xbox and Switch Pro: bottom face button = Cross). Keyboard always on: arrows d-pad, WASD left stick (Musashi moves), IJKL camera, X/Space Cross, C Circle, Z Square, V Triangle, Q/E L1/R1, 1/3 L2/R2, LShift/F L3/R3, Enter Start, Tab Select. Esc quits (raylib).
- Generated console/ps2_pad.cpp (padmap.py gen --replay: first connected pad, radial deadzone 0.15, analog-trigger L2/R2, PS2X_INPUT_SCRIPT/PS2X_INPUT_RECORD), then console/tools/pad_overlay.py adds our test hooks (PS2X_SKIP_FMV, PS2X_PAD_SCRIPT with stick pseudo-buttons, g_ps2xMpegLastActiveNs) -> installed as ps2xRuntime/src/lib/ps2_pad.cpp. Regenerate: padmap.py gen --replay && tools/pad_overlay.py console/ps2_pad.cpp <repo>/ps2xRuntime/src/lib/ps2_pad.cpp. Previous file in console/backups/.
- Compiles clean with gcc and clang (-Wall -Wextra); live scripted run: pad script + FMV skip work, 59.5-60.1 vps. Still to do: press every button on a real pad.

## Regression runs
One command runs them all: console/regress.command (launch via .do_script). Output: console/regress_out.txt; logs console/runs/R1.log, R2.log, soak-*.json. Run after every runtime change.
- R1 boot -> title: run.py boot --seconds 45 --expect "ELF file loaded" --expect "opening movie over" --until-expect (PS2X_PAD_SCRIPT=$MENU, PS2X_SKIP_FMV=1)
- R2 in game: run.py boot --seconds 150 --expect "t=43.* press mask=0x4000" --expect "guest_vps" (PS2X_PAD_SCRIPT=$WALK: Continue -> file 1 -> warp-in -> stick walk + attacks); pass also needs guest_vps >= 58 after load
- R3 soak: run.py soak --runs 3 --seconds 50 (menu -> load)
- 2026-12-15 15:47  all PASS after fix 7 + new pad file: R1 title at 12.1 s; R2 guest_vps 59.8-60.1, triage 0 issues; R3 3/3 PASS, no flaky crash.
- 2026-12-15 17:25  User: interactive play (play.command) stuck on "Now loading" with the generated pad file. Reverted ps2_pad.cpp to backups/ps2_pad.cpp.20261215-141854 (pre-controller file; generated one kept as backups/ps2_pad.cpp.generated-*). play.command now runs from the workspace folder like movie_test.sh (it ran from disc/ before). Rebuilt; play running at 60 vps. Cause of the stall not yet isolated (pad file vs working folder).
- 2026-12-15 17:40  Pause menu froze: [guest-branch:missing-target] DirectCall JAL at 0x2720d8 (FUN_00271e60, caseD_79) -> target 0 (the ELF has "jal 0", fixed up at run time, like a DLL import). Main thread exited at pc=0. Fix (ps2_runtime.cpp dispatchGuestBranch): a DirectCall to a missing target re-reads the JAL word from RAM at sourcePc and calls the live target if it is a known function; logs [guest-branch:patched-jal] once per source/target. Backup backups/ps2_runtime.cpp.pre_jalpatch. play.command now sets PS2X_RAMDUMP=ramdump_missing.bin in case the live target is not recompiled. Awaiting user test.
- 2026-12-15 17:58  Pause freeze, real cause: the patched JAL at 0x2720d8 goes to 0x9e7780 (Continue base; New Game: 0x9eab80 = SNR1 hdr+0x100), code that the DLL loader places between the SNR1 header and MenuDLL's image base and that was never recompiled (dllB covered only 0x9f7cd0..0xa03e1c). Same for 0x272394 -> 0x9f5e00. disc/SLUS_209.83.dllB now has two overlays (MenuDLLBpre 0x9e7780..0x9f7cd0 + MenuDLLB, both from ramdump_overlay.bin, identical to the pause-time dump); +68 entry points (pre_region_entries.txt: prologues, JAL targets, vtable pointers); make_menudll_b.py LO=0x9e7780 with BASE=0x9f7cd0. pause_fix.command = recompile B + menudll_b.cpp + build + play. 117 functions in menudll_b.cpp. Backups *.pre_pause. New Game path (base 0x9fb0d0, pre-region 0x9eab80) not done yet.
- 2026-12-15 18:04  User: pause menu works on the Continue path, no freezes.

## 2026-12-15 evening — display settings overlay
- ps2xRuntime/src/lib/ps2x_overlay_menu.inl (+ ps2x_overlay_fonts.inl: Potta One + M PLUS Rounded 1c, OFL), #included by ps2_runtime.cpp (no new compiled source, no header change). Port-drawn menu in the game's style; prompt "SELECT Display settings" on title (mode 0x0F), main menu (0x13) and pause (0x7A) via g_ps2xOverlayAllowedFn set in game_overrides.cpp (mode word 0x2DDE48). SELECT/Tab opens, F2 anywhere. Pad released while open (ps2_pad.cpp), SELECT stripped while the prompt shows.
- Settings (all pending until Apply; Triangle/Start = Apply; Back discards): display mode windowed/fullscreen/borderless, resolution (common modes up to 3840x2160 that fit the monitor), internal resolution 1x-4x (GPU renders 1x, or 2x via paraLLEl-GS high_resolution_scanout from 4x SSAA; above that FSR-upscaled), SSAA off/2/4/8/16 (capped to GPU max: M1 = 4x), upscaling sharp/smooth/FSR 1.0 (EASU+RCAS GLSL 330), aspect 4:3/16:9 stretched/fill, V-Sync, FPS counter. File: ps2x_settings.ini next to the runner executable (bridge reads it at init, before the ELF path is known).
- SSAA can change live only if the session started with SSAA > 1 (dynamic_super_sampling costs VRAM/time at 1x); otherwise Apply says it starts after a restart.
- gs_frontend.cpp: PGS frame kept at its own width (stride s_pgsFrameStride) so 1024x896 reaches the window; UploadFrame grows the texture.
- Tests: standalone preview console/ovtest.command (fake game image, PS2X_OVERLAY_TEST shots), in-game overlay_test.command. Overlay costs nothing measurable (walk 58.8-60.2 vps).
- Open: real 4x internal (scanout from 16x SSAA; GPUs with 16x only, not the M1); proper 16:9 widescreen needs a game FOV patch.
- 2026-12-15 19:05  Freeze on enemy kill: the game reads the frame back with a GS local->host transfer in PSM 0x12 (PS_GPU24); paraLLEl-GS had no readback for it ("Unrecognized FIFO readback PSM: 18"), then the EE stalled in host code. gs_interface.cpp now reads PS_GPU24 like PSMCT24 (24-bit packed). Safety: ReadFifo waits at most 2 s (zeros + log) and keeps its completion flag alive (shared_ptr); stall watchdog ([watchdog] line after 3 s without vblanks) names the EE host wait (g_ps2xEeHostWait: readback / MTVU sync / GS queue full) and the GS thread state (g_ps2xPgsWhere). Not yet confirmed by the user.
- Display modes: no exclusive fullscreen any more (macOS gave a 1280x720 screen on a 1280x800 framebuffer = wrong scaling). macOS: fullscreen/borderless = native NSWindow toggleFullScreen (objc runtime); Windows/Linux: borderless window over the monitor. Fullscreen renders the picture into a target at the chosen resolution (any mode up to 4K) and scales it to fill; layout is recomputed from the live window size every frame.
- Widescreen: tools/widescreen.py scan -> 60 candidates (patches/widescreen-try.pnach); needs in-game A/B tests to find the camera constant (hor+), HUD separately.
- 2026-12-15 19:50  "Now loading" hang: MenuDLL's heap block moves with the save (0x9e7680 / 0x9e7780 / New Game 0x9eaa80), recompiled code exists for one address only. Fix: game_overrides.cpp MenuDllFixHook wraps FUN_00132588 / FUN_001325c0 and copies the raw SNR1 module to 0x1E80000 (top of the runtime heap window, unused) before the game relocates it; resource pointer updated. ps2_runtime.cpp: extra function table for 0x1E80000..0x1F00000 (outside the dense generated table). MenuDLL recompiled once at the fixed base (tools/prep_dllF.py, recompile_dllF.command, outputF, make_menudll_f.py -> runner/menudll_b.cpp, suffix _ovF, 120 functions incl. the pre-image code). Test: Continue -> in game -> pause -> unpause, no missing target, 60 vps. New Game path should use the same copy (not run yet).
- 2026-12-15 20:10  Enemy-kill freeze #2 (after the GPU24 fix): watchdog said EE blocked on "GS queue full", GS thread inside a GIF packet = the LOCAL_TO_HOST readback in init_transfer waiting on a GPU timeline value that was never submitted. gs_interface.cpp: submit pending work (mark_submission_timeline + flush_submit) whenever the timeline has not reached the pages' value, then wait. gs_renderer.cpp wait_timeline logs "[pgs] still waiting for GPU timeline" every 3 s. run_movie_test lock: rebuild_play3.command kills a frozen runner first. Awaiting user test.
- 2026-12-15 20:33  Enemy-kill freeze, real cause (macOS `sample` of the frozen process, sample_game.command): GS thread in ParallelGS::compute_page_rect -> swizzle_block_mask_PS2 from drawing_kick_update_texture. For a rect whose base is not page aligned and spans pages, max_block_x/y (taken modulo the page) can be below min_block_x/y -> unsigned count underflow -> ~4G-iteration loop. gs_util.cpp guards it (treat as straddling: page_width++). EE then waited on MTVU sync / GS queue full. Previous readback fixes (GPU24, timeline submit) kept.
- Open: white squares with 4x SSAA (title screen) — SSAA path vs our renderer changes, to investigate with replays.
- 2026-12-15 21:00  Bike section froze on "loading": RideAndSlash.elf, a second SN DLL (never recompiled). Fixed-address DLL slots generalised (game_overrides.cpp kFixedDllSlots: MenuDLL 0x1E80000, RideAndSlash 0x1D00000, any other DLL -> spare slot 0x1D80000 so a dump is taken at a fixed address); extra function table now 0x1D00000..0x1F00000. tools/reloc_snr1.py re-relocates a loaded SNR1 module to another address from its own relocation table (types 2/4/5/6, local vs import), validated byte-identical against the game's own relocation of MenuDLL; used to move the RideAndSlash dump (ramdump_ride_orig.bin, loaded at 0x110a700) to its slot without another trip to the level. tools/prep_dlls.py + make_dlls.py + recompile_dlls.command: one recompile for all fixed DLLs (507 functions, runner/menudll_b.cpp ~24 MB, ~15 min build). Not yet confirmed in the bike section.
- 2026-12-15 22:30  "Everything broken after the bike part" + garbage GS transfer PSMs: my fixed-slot hook rewrote the game's resource record (heap block {ptr,size,refcount,vtable}) to point at the slot; releasing the resource freed a non-heap address -> game heap corruption. Now the module is copied to the slot and FUN_00132588/FUN_001325c0 are re-implemented in the hook (obj+0x38 = slot, call the loader / 0x263808 with a0 = slot); the resource keeps its own block. selftest.command: mc0 zip backup, Continue, walk + attacks + pause, frame dumps (frames_self): fine, 59.4-60.1 vps, no warnings. The bike section and later need a user save there to test.
- Savestates: not possible in this runtime (guest call stacks live on the native host stack mid-function); use game saves + mc0 backups (saves/backups/).
- 2026-12-15 23:30  GIF garbage (random readback PSMs, broken textures/models after kills and after the bike part): PS2X_GIF_TRAP (bridge ring of the last 48 GS packets, dumped when a readback has an impossible PSM; tools: gstrap/*.bin) showed PATH2 (VIF1 DIRECT) desync: a 128x128 PSMT8 IMAGE tag (1024 qw) followed by 1025 qw of pixels. Cause: ps2_vif1_interpreter.cpp's old CPU-renderer workaround re-tags an IMAGE that continues in the next DIRECT/packet with a synthetic IMAGE GIF tag; paraLLEl-GS keeps PATH2 GIF state itself, so it read the synthetic tag as 16 bytes of pixels. Under GSPgs::Active() the continuation is now passed raw (no synthetic tags). Likely also the white squares on the title. Awaiting user confirmation.

## 2026-12-21 — graphics corruption after kills: root cause fixed; self-play bot
- Root cause: ps2_memory.cpp DMA chain builder capped chains at kMaxChainTags=4096. Musashi's VIF1 chains reach
  3.9k tags in the forest and 6.9k in the cave fight; the cut chain lost its tail (pixels of a texture whose IMAGE
  tag had been sent), the next transfer was read as those pixels, and PATH2 stayed desynchronised. Cap now 1<<20
  (loop guard only, logged). Bot run: cave fight with kills + level up, no corrupt GIF tag, 60 fps.
- Also this session: paraLLEl-GS optimized PACKED handler read past the buffer (size vs size-i) — fixed;
  EE invocation stacks leaked per deleted thread ("stack space exhausted") — recycled.
- Tooling: agent.command (user-started; runs console/.do_script jobs), build.command, stop.command, bot.command
  (PS2X_PAD_LIVE=bot/pad.txt live input "btn[+btn] hold [delay]", PS2X_LIVE_SNAP=bot/snap screenshots every 1 s,
  PS2X_CHAIN_LOG). Detectors: [gsbadtag], [gsdesync], [gstrap], [watchdog], [dma].
- Build: ThinLTO cache enabled but a runtime change still links in ~12 min (thin-link dominated). Next: a dev build
  dir with PS2X_ENABLE_LTO=OFF for fast iteration.

## 2026-12-26 — VU1 5.4x faster, EE rounding, cheats page
- Slowdown past the cave / bike / fights (31-50 vps): macOS `sample` (bot/slow_*.txt, slow_sampler.command) = the MTVU
  worker saturated, ~80% in vu1c_*::run. Old code re-derived every zero/denormal lane in long double, clamped every
  operand, copied lanes one by one.
- tools/vu1gen.py v2 + vu/vu1_compiled_v2.h: registers = SIMD locals, FPU in RZ + FZ mode inside run() (FpMode_), operand
  clamp (CL) only where a forward dataflow analysis cannot prove the register holds an arithmetic result, vector
  MAC sign flags / CLIP / MAX / MIN / ITOF / FTOI. v1 files: backups/vu_v1/.
- Validated in the device VM (arm64, ziglang clang): harness replays real VIF1 captures (backups/gstrap_*/vif1trap_00.bin)
  through old and new code: 213k calls, 5 calls differ by 1 ulp, 0 GIF packet differences; VU0: 400k random calls, 0
  differences. 6.4 -> 1.18 ns/pair.
- EE FPU: GameThread ran in round-to-nearest; the R5900 only truncates (and CVT.W.S always truncates; FPU_CVT_W_S uses
  nearbyintf = host mode). ps2xSetPs2FloatMode() sets RZ + flush-to-zero on the GameThread. Gameplay-wide change: watch
  for regressions.
- Elevator after the factory fight: scripted walk-in never ends, Musashi walks on the spot at (4.02, 0.05, -121.08)
  (elevator/ram_stuck1/2.bin, elevator/run_stuck.log; EE healthy, 60 vps, HUD hidden, mode 0x65). Hypothesis: rounding.
- Cheats page (L1/R1 in the SELECT overlay): Infinite HP, Infinite MP, Max money (stats record 0x6C6B88). User toggled them
  in game; money verified in RAM.
- play.command: GIF trap off, screenshot every 5 s compressed on a background thread (was ~150 ms on the display thread).
- Elevator: FIXED by the EE round-toward-zero change (user confirmed 00:52).

## 2026-12-26 01:15 — every DLL on the disc recompiled, warp menu
- "Loading" forever after the last elevator = BossFogRoid.elf never recompiled ([dll] ... spare slot + missing-target 0x1d85450).
- tools/extract_dlls.py: finds all .rel modules in the disc archives and unpacks them (dlls/*.snr1). Archive table: 48-byte
  records at a sector boundary (name[16], size, id, parent, type 0x1f=.rel, sectors, sector offset, compressed flag);
  compression = game's ExpandData 0x102b08 (LZSS, 256-byte ring, MSB-first bits, independent 4096-byte input blocks).
- tools/link_dll.py: raw SNR1 module -> placed + linked like the game's loader (imports from the ELF's 12118-entry export
  table). Verified byte-identical against the game's own result for BossFogRoid, MenuDLL, RideAndSlash.
- tools/dll_build.py (prep / gather / select) + build_all_dlls.command: 11 recompiler runs -> ps2xRuntime/src/dlls/dll_*.cpp
  (static library ps2x_game_dlls, NOT in src/runner: that would reshuffle unity batches); runner/menudll_b.cpp is now the
  dispatcher ps2xDllSelect(). Slots: WorldMap 0x1E30000, Boss* 0x1E40000, Area* 0x1E70000, Ride 0x1EB0000,
  Menu 0x1EE0000; runtime heap capped at 0x1E30000. The slot's function table is cleared and refilled on every load.
  BossGorger is linked against Area4DLL (its imports). Not handled: two areas (or two bosses) resident at once.
- Function names for the whole ELF: exports() in link_dll.py.
- Scenes: request = s16 scene @0x3D0A30, s16 area @0x3D0A32, start @0x2DD90C=1, pending @0x2DD908=1
  (CSceneChanger::reqChangeScene 0x2675A0). Current (scene, area) @0x3D0C78. Archives SL<area><scene>. Prologue: 1-10 forest,
  1-15 cave, 1-3 bike, 1-4/1-5 factory, 1-9 FogRoid.
- Warp row on the Cheats page (kMusashiWarps, 162 places); tests: bot/snap/warpreq "area scene".
- mc0 slot 5 (GAME05) is a level 18 save far into the game: use it for later areas.
- Warp to 1-9 with Prologue-start flags loads the arena but the boss never starts: the scene needs the story state. Fix that works
  live: write tools/after_princess.pnach (record diff from loading2/ram_load1.bin) into the pnach file, then only prev scene
  0x3D0C78 = 5,1, then warp, then empty the pnach. Result: Mycella cutscene in the FogRoid arena plays, 60 fps.
  0x3D0C78 is CSceneChanger::m_PrevAreaScene (previous scene, not the current one).
  TODO: build story states into the Warp row.
- 2026-12-26 01:28: user beat FogRoid, finished the Prologue, reached Anthedon and saved there (backup in backups/mc0_*_anthedon).
## 2026-12-26 01:55 — Anthedon forest slowdowns, level cheat
- Slow (38-52 fps) in the night forest after Anthedon: EE thread, not the GS. 20-24 % of it was waiting for a GPU readback each frame:
  CLensEffect::checkOcclusive (0x14B468, is the moon/lantern hidden) -> sceGsExecStoreImage. Now GSPgs::ReadFifoLate gives the previous
  finished readback, only for the caller whose return address is in g_ps2xLateReadbackRa (0x14B4E8).
  Also: sceSifSetDma log lines off (PS2X_TRACE_SIF=1 turns them on), DMA chain buffer reserved at its recent size.
  Left: PS_LOG_ENTRY guard in every function (~3 %, header: full rebuild), thread switches by C++ exception (~2.5 %), IOP ~8 %.
- Level: record +0x80 level (0 = Lv 1), +0x84 exp; table 0x2DD988, 0x28 bytes a level (exp, then 5 stat choices). Exp only makes level-ups
  available; MenuDLL's level-up page gives the stats. Cheats page row "Level up" sets the exp. Test file bot/snap/levelreq.
- build_bg.command: build at low priority while the user plays (does not restart). Backups *.pre_level.
## 2026-12-26 02:20 — Sword of Earth freeze, story counter
- Freeze at the Sword of Earth = missing-target 0x1e45308 in BossScorpion: dll_build.py took "addiu sp,sp,-N" in a branch delay slot as a
  function start and cut the function. Fixed (delay()); also Arakulia 0x1e4e0b8 and Asura 0x1e56590. fix_dlls.command + .dll_runs rebuild
  only the runs named. Check: no branch leaves a function to an unregistered address in any of the 19 modules.
- STORY COUNTER = record +0x40 (0x6C6B6C): 0x1a last elevator, 0x65 Anthedon save, 0x6c Burrini carried out of Wellspring Woods (1-7 plays the
  sword cutscene), 0x6d Scorpion fight. Flags group 0 at 0x6C76B0 (id = bit), group 1 at 0x6C7DF0; ints 0x6C6B30 / 0x6C77F0; villagers table 0x2DBFD8.
- tools/warp_story.sh <counter hex> <area> <scene> <prev word>: e.g. 6C 1 7 00010006 = Burrini / Sword of Earth.
- Enemy HP: CBaseEnemy +0x32C.
- 4x SSAA is too much for the M1 in the prologue forest and Scorpion room (30-60 ms per frame). Scorpion room 30-40 fps at 1x too: to profile.
## 2026-12-26 02:35 — Scorpion beaten, Sword of Earth taken, saved in slot 3 by the user (backup backups/mc0_*_earth_sword)
- DONE (see 03:30 below): Scorpion on fire 34-37 fps at 1x SSAA (EE and VU1 fine, both wait for the GS queue). ~217 copies + 218 palettes a frame.
  GS thread: 29 % GPU wait in next_frame_context, 34 % in GSInterface::flush called from packed_ADONLY (an upload per flame sprite forces
  a flush + separate compute encoders). Ideas: skip uploads whose data equals what is already in VRAM; batch copies without a flush when no
  pending draw touches the pages. Repro: new game, tools/earthsword.pnach, warp_story.sh 6D 1 7 00010006, stand still. Profiles in scorpion_slow/.
- play.command (used now) also has live pad / cheats file / warpreq; log play.log.

## 2026-12-26 03:30 — palette deferral, five more DLLs, whole-disc tour
- Scorpion on fire 34-37 -> 60 fps (GS replay 32 -> 12.8 ms). The game streams 3 palettes through one VRAM slot (0x3e40) 149 times a frame,
  alternating. gs_interface.cpp: DeferredPalette / try_defer_palette / get_palette_content_id: palettes are identified by their bytes, an upload
  the render pass has already loaded is kept back (written when another access touches those pages) and its CLUT instance reused.
  PGS_NO_PALETTE_DEFER=1 = old behaviour. scorp_replay.command: old vs new on 4 recordings, 193 frames, all pixel-identical.
  Recording of the scene: pgs_scorp.bin (scorp_rec.command).
- DLL names on the disc are cut at 16 characters: FlyingMachine, BossGranDrake, BossRothchild, BossWindMaiden, BossVolcanicMaster were
  missed. All five converted (boss slot 0x1E40000, runs 11-15). fix_dlls.command: runs in .dll_runs + select + build + bot run.
- Tour (tools/tour.sh, tnext.sh; result tour_2026-12-26.txt): all scenes of kMusashiWarps load, no missing target, 60 fps at 1x SSAA except
  2-2 flying machine ~48, 6-23 Shadow ~52, 0-127 / 0-128 ~57. Scene 0-120 crashed once (RAM overwritten; log backups/run_crash_0_120.log),
  second visit fine: not reproduced. Standing still ~9 s per scene, no fights: BossWindMaiden never seen loading.
- Level cheat checked: +3 -> "Level Up!!" on Status in the pause menu.
## 2026-12-26 04:20 — GS thread and blur passes: every tour scene at 60 fps, 1x SSAA
- Texture pool for any size (gs_renderer.cpp odd_recycled_image_pool, PGS_NO_ODD_POOL=1 = upstream): 512x448 frame textures were created and
  destroyed for every pass (MTLTexture + residency set). GS thread 2-2: 90 -> 37 % busy, 0-128: 95 -> 63 %. Pixel-identical.
- StripSweep (gs_interface.cpp, PGS_NO_STRIP_SWEEP=1 = old): self-copy blurs in 32-pixel strips take one render pass per sweep instead of one
  per strip. Passes a frame: 2-2 111 -> 22, 6-23 40 -> 11, most scenes 21 -> 7. Only seams between strips change (max 15/255 on 4 columns).
- 2-2 48 -> 60, 6-23 52 -> 60, 0-127/0-128 57 -> 60 fps. 2x SSAA still too heavy: 2-2 45, 0-128 47, 2-6 47, 0-1 49, 6-23 55.
- Tools: bot_prof.command (bot/snap/sampreq = label -> bot/prof_<label>.txt), bot/snap/recreq = path -> new GS recording,
  abl.command + .abl_jobs (replays with settings). Recordings pgs_s2_2, pgs_s6_23, pgs_s0_128, pgs_scorp.
- src_snapshot_1226/: copies of the changed sources; patches_*.diff regenerated.
## 2026-12-26 04:40 — automated fight tour (tools/atour.sh, anext.sh; result fight_tour_2026-12-26.txt)
- 53 places, ~16 s each of running / jumping / attacking at 1x SSAA: 60 fps, no missing code; single slower seconds in 1-14, 2-6, 5-7, 5-10, 2-13, 6-23.
- User wants graphics improvements next: graphics first, then optimize for what they cost.

## Widescreen "16:9 Wide" and HUD size (2026-12-26, ~05:00)
- Setting `aspect = wide` (menu: Screen shape → 16:9 Wide): the game itself shows more at both sides, nothing is stretched. How: GRAPHDEF::ASPECT_RATE_X (0x3DD108) 0.8 → 0.6 in game modes 0x60+, CFrustum::initialize (0x134EA8) f12 × 0.75. Title, main menu and movies stay 4:3.
- 2D parts: sprite hook in paraLLEl-GS (`set_sprite_hook`, only GIF paths 2/3) + `musashiSprite` in game_overrides.cpp: dials stay at the top-left, radar at the bottom-right, menus squeezed back around the centre, pause menu's name panel kept at the right edge, full-screen fades untouched. Text that scrolls inside a scissor is cut before the squeeze.
- Setting `hud_size` (menu: HUD size, 50–150 %): scales dials and radar from their corners, in every screen shape.
- Speech bubbles (tinted fan, rgb E0F0FF) shrink around their own middle and are never taken for the dials. World map: the night-sky backdrop (path 1, TEX0 0x221312300, z <= 470) is stretched to the sides (`set_sprite_hook_world`).

## Anti-aliasing "Auto", SSAA fix, textures by content (2026-12-26, ~07:45)
- SSAA bug fixed: HUD and message boxes vanished where the frame is blurred. Passes that read their own frame now run at 1x (`reads_own_frame`); also much cheaper (2-2 at 4x: 48 -> 24 ms in replays).
- `ssaa = auto` (new default): bridge AutoSuperSampling() tries 1x -> 2x -> 4x after ~1 s at full pace and steps down within a few frames; 1x on loading screens. Log lines [autoaa]. GPU busy time alone cannot predict headroom (clock scaling).
- Textures by content (gs_interface ContentSlot ...): uploads identified per VRAM block, decoded images kept and reused, repeated uploads kept back until something else needs the blocks. PGS_NO_CONTENT=1 off, PGS_CONTENT_LOG=1 statistics. 130 replay frames pixel-identical. World map (wide) 17.6 -> 16.7 ms.
- Visual tour with wide + Auto: 139 places at 60 fps (tour_wide_auto_2026-12-26.txt). White pictures 5-2 .. 6-20 there = fade left over from leaving the 5-1 cutscene by warp; fine when entered directly.
- Test files in bot/snap: uireq (buttons for the settings menu).
- Known: "Internal resolution 2x" shows no more detail in this game (the frame copy drops the samples; needs super_sampled_textures, which brings the HUD bug back in blur scenes).
- Next: replacement textures by content hash; sharper default upscaling; EE overhead.

## True double resolution, FSR, SSAA root cause (2026-12-26, ~08:45)
- Root cause of the SSAA bugs (HUD gone, wrong blur, probably the white squares): my "eager resolve" ubershader variant is wrong with super-sampling; now only used at 1x (gs_renderer.cpp).
- The frame's alpha = strength of the game's depth-of-field / motion blur (0 = none). The blur strips (own frame as texture) run at 1x; ubershader end_tile keeps the samples of pixels whose alpha is 0. Shader source: shader_work/ubershader.comp, built and embedded by mk_uber.command (backup backups/pgs_extra_spirv.hpp.pre_keep).
- Double resolution = 4x SSAA + high_resolution_scanout + super_sampled_textures; the game's frame copy (triangle strips FBP 0 -> 0x70) is sampled per sample (gs_interface.cpp). Auto has it as step 5.
- FSR works on at most 1.5 MP and is then scaled by the display.
- Heat: after hours of tests the fanless Mac throttles (2-6: 16.7 -> 32 ms). Let it rest ~5 min before judging speed.

## Lazy palettes, new textures (2026-12-26, ~10:00)
- Lazy palettes (gs_interface LazyPalette): a palette load whose bytes are known is only done when a texture must be decoded. 2-6 replay 26 -> 17 ms/frame. PGS_NO_LAZY=1 off.
- New textures: `texture_swap.hpp` reads `textures/new.pak` (beside ps2x_settings.ini; index + BC7 with mips). Menu row "Textures" (setting `textures = new|original`), switchable live. Textures are named by row/column sums of their pixels + palette, so the ones the game scrolls pixel by pixel share one picture (offset goes into TexInfo.bias).
- Shader: `sample_swapped` in ubershader (TEX_INFO_SWAPPED; alpha mode bits 8-15, fixed alpha 16-23, read as UNSIGNED). LOD from the pixel footprint, never blurrier than the game's own texture.
- Making the pack: `.tex_dump` file present -> bot.command dumps textures to texdump/ (PGS_TEX_DUMP); tools/tex_tool.py decodes, tools/tex_pack.py: `cache <dump>` upscales (Real-ESRGAN anime 4x; soft transparency = bicubic), then `<dump> new.pak` packs. 1517 textures from 137 places.
- .uber_def: extra defines for mk_uber.command. stop.command / bot.command only touch the test game (the process writing bot/run.log); bot.command refuses to start while the user's game runs.
- (WRONG, see "Blur, frame pacing, scene memory") Crash when warping 0-119 -> 0-121: operator new fails (0x100330 -> 0x10036c -> throw at 0x2ad1d8): leaving a cutscene by warp keeps its memory, the next scene does not fit. Only the warp tool does that; skip 0-121 in tours.
- Final pack: 1640 textures, 1.4 GB (`out/release/ps2xRuntime/textures/new.pak`). Rules in tex_pack.py: soft transparency and pure-grey water/steam = smooth scaling; original fine grain added back (`detail`). Tour with new textures: 134 places, 0-127 17.1 ms, 2-2 18.5 ms (GPU limit, same with original textures), rest 60 fps (tour_new_textures_2026-12-26.txt); up to 374 MB of new textures in memory over a whole tour.
- Palettes across two memory pages are recognised now (get_palette_content_id): no unknown palettes left; 121 replay frames identical.
- One crash at 0-125 after ~20 cutscene jumps in one run (backups/run_crash_0_125.log, JAL at 0x24f6d8 returned to 0); 0-125 loads fine from a fresh start. Cause not proven, probably memory as with 0-121.
- Next: 2-2 below 16.7 ms (22 render passes), smaller pack on disk (zstd halves it), Windows/Linux builds.

## Blur, frame pacing, scene memory (2026-12-26, ~12:45)
- "Ghosting": the game's own background blur (CDeFocusPrim::_makePktDeFocus 0x2454B0, CBlurPrim::_makePktBlur 0x245B30) draws the whole frame over itself shifted by 2-3 pixels, so pale copies of the characters appear beside them. Setting `background_blur = off|original` (menu "Background blur", default off): the two functions return at once in mode 0x65. 2-2: 18.5 -> 16.7 ms.
- Display loop: V-Sync + raylib's 60 fps timer missed refreshes (56 shown of 60); finished frames were dropped when two were ready together. Now a queue in order (gs_pgs_bridge m_ready, WaitFrame) and PaceDisplay() in ps2_runtime.cpp: [present] 60.0 new frames/s, 0 repeated.
- No memory leak: heap (CMemMan: base 0x2D9154, top 0x2D9158, last 0x2D915C, end 0x2D9150, used 0x2D9164; 25 MB) returns to 13.0 MB in 0-1 every time ([heap] line at each warp).
- ROOT CAUSE of the crashes after cutscene jumps (0-119, 0-121, 0-125; perhaps random ones in play too): the runtime's own guest allocations (guestMalloc: GS packets, SIF, MPEG) started at 0x1900000, but the game's CMemMan is hard-wired up to 0x1FC0000. In scenes above ~18 MB (0-118, 0-120, 0-121, 2-2, 4-10 ...) sceGsExecStoreImage (CLensEffect::checkOcclusive, sun glare, every frame) wrote its 80-byte packet over game objects at 0x1900C00. Fix: ps2_runtime.cpp resetGuestHeapLocked hands out 0x80000..0x100000 (kernel RAM, empty) first; "[guestheap]" is logged when something does not fit there.
- Still inside the game's range: code module slots 0x1D80000..0x1F00000 and callback stacks above 0x1F00000. Highest game top seen 0x1CB8B30 (2-2); "[heap] WARNING" when it passes 0x1D80000.
- Test tools: tl/hchk.sh (RAM dump + full heap check), tl/loop.sh (tour with the check).
- Full tour in one run, blur off, cutscenes included: 139 of 139 places, slowest 17.0 ms, no crash, heap check ok at the end, display 59.9 new frames/s (tour_no_blur_2026-12-26.txt). src_snapshot_1226d.
- Areas 5 and 6 seen with blur off (43 of 44, entered directly): fine.

## Sharp 2x, better Auto, end of the game's memory (2026-12-26, ~15:30)
- 2x at double resolution (1024x896): the two samples of a pixel lie diagonally = a checkerboard; `shaders/sample_circuit.frag` (SUPER_SAMPLES == 2) puts both at their true place and fills the gaps along the direction that differs less; single samples that stand out from all 8 known neighbours are limited to their range (dotted seams). Needs super_sampled_textures (the frame copy must keep both samples). Replays: +1.5 ms over plain 2x; 4-10 13.3 ms against 19.5 ms for 4x, nearly the same picture. Embedded by mk_uber.command (pgs_spv_sample_circuit / _promoted).
- Auto steps: 1x, 2x, 3 (= sharp 2x), 5 (= sharp 4x); plain 4x is gone. A new place starts at 2x or 3, not 1x; a slow arrival blocks the next try for 3 s only; drops ahead of time (4x: view grows 1.4 times; arriving at 3 with > 15000 prims); 4x only after 3 s of calm. Log "[autoaa] 3x" means sharp 2x.
- The game's memory now ends at 0x1E30000 (HeapEndHook on CMemMan::_initHeap 0x107038; was 0x1FC0000), below the code modules and callback stacks: no collision possible. Least free memory in all tours 1.84 MB, never "no room". The spare DLL slot 0x1D80000 is only used when the game does not reach it (every module on the disc has its own slot).
- Full tour: 138 of 138 places, average 16.67 ms, slowest second 19.3 ms (0-116), heap check ok, save identical (tour_sharp2x_2026-12-26.txt). Levels in use: 1x 9, 2x 125, sharp 2x 98, sharp 4x 2 log samples (before: 85/26/6/2).
- src_snapshot_1226e. Next: Windows/Linux builds, smaller texture pack (user wants to discuss both first), real playthrough.
- patches_mbk2_all.diff (without the generated register_functions.cpp, with new files under src/lib and include) and patches_parallel_gs.diff regenerated.

## Clean cut-out textures (2026-12-26, ~16:40)
- Black dust / hairs / dark outlines around leaves, vines, grass: the clear part of those textures has a flat dark background, which the upscaler drew as an outline, plus noise in the alpha. tex_pack.py now: `clean` (colour of the visible part continues under the clear part; clear parts with a picture of their own, faces, stay), KIND plant | cut | mask, `crisp` borders, `ink` (thin even outline in the plant's own darker colour), `tame` (nothing much darker/brighter than the original around that spot), `dust`. 404 cut-outs/masks redone + 149 opaque ones.
- BC7 turns alpha 0 into 1..8 here and there (floating specks): sample_swapped treats alpha < 4.5 as 0, for plants (alpha_mode bit 2) < 36.
- tools/tex_sub.py builds a small pack of changed textures, tools/pack_merge.py merges packs. Previous pack: textures/new_v1.pak (1.4 GB, can go when the user is happy).

## Bridge (4-10) repainted by code (2026-12-26, ~17:30)
- 22 environment textures of 4-10 redrawn at 512..1024 px: tools/repaint.py (paint_leaves, paint_grass, paint_wood, paint_bark; colours sampled from the original, keep_mood holds the large-scale colour), tools/repaint_bridge.py (which texture gets what), tools/pack_folder.py (folder of PNGs -> small pack), tools/pack_merge.py. Workspace: cloud /home/claude/tex (repaint/).
- List of a place's textures: replay a recording with PGS_TEX_DUMP=<folder without spaces>.
- textures/: new.pak = with the bridge, new_v2.pak = clean cut-outs only, new_v1.pak = first version. 60 fps, no change in speed.
- Plan: the full repaint of all 1640 with a free image generator on the user's Windows PC (RX 7900), later. Other areas can be done with these tools if the user likes the bridge.

## Scaling check of all options, frame generation (2026-12-26, ~18:30)
- Checked by script (tl/sweep.sh name "key = value;..." -> bot/snap/setreq + shotreq; tl/geo.py compares the picture's rectangle with the expected one): 5 window sizes x 4 aspect ratios, 3 filters x 4 quality levels, small windows, fullscreen below/above the screen's size, borderless, back to window: all exact to the pixel.
- Fixed: picture texture has exactly the frame's size (was only ever growing: black bled into the right/bottom edges after 1024x896 -> 512x448); FSR no longer used when one direction shrinks; cubic filter as wide as an output pixel for shrinking; "Sharp pixels" even at any scale and in every quality; whole-pixel placement; fullscreen above the screen's size scales once; cap of 1.5 MP for FSR only on macOS; internal resolution is 1x or 2x (3x/4x did nothing), 2x works from 2x anti-aliasing, Auto stays Auto; Auto starts measuring afresh after a fixed setting.
- HUD (squeeze in 16:9, HUD size) had stopped working since the background blur is off: the hook waited for the blur. Now the HUD starts at the first 2D part with z >= FFFF (checked with PGS_HOOKLOG=<vsync> in pgs-replay).
- FSR 2/3/4 need motion vectors, depth and camera jitter from the game: not possible here without rebuilding its renderer. FSR 1 stays.
- Frame generation: ps2x_framegen.inl / ps2x_framegen_shaders.inl (OpenGL 3.3 fragment shaders: block search both ways, coarse to fine, blocks pushed halfway, best candidate per pixel). Setting frame_generation, default 0; only on screens >= 90 Hz; skipped on cuts, size changes and when the display is late. console/.fg_force makes bot.command run it on 60 Hz. [present] shows "generated". Prototype and tests: cloud fg/. Tested on real frames at twice the distance: 27.2 dB against 24.9 dB blended and 20.7 dB repeated. M1: about 20-40 of 60 possible.
- Test hooks in the PS2X_LIVE_SNAP folder: setreq, shotreq (window without overlay), framereq "<count> <file>" (raw frames).
- src_snapshot_1226f. Next: dotted seam on the 4-10 trunk at plain 2x, Windows build (user's RX 7900), rest of the woods repainted, smaller pack.

## Windows version (2026-12-26, evening)
- Builds with clang-cl (VS Build Tools 2022, on E:) in `E:\Musashi Windows`: musashi/windows/*.bat; build ~10 s for small changes. RX 7900 XT: 2048x1792 (every 16x sample a pixel of its own, internal_resolution 4) at 60 fps with ~2 ms per frame.
- VCLIP flag bits in the VU translator had the wrong order (+x -x +y -y +z -z is right): the big gear of the pause menu was missing. THE MAC COPY STILL NEEDS THIS and everything below.
- Menus, icons, letters in full detail: flat pieces with a new texture are no longer snapped to PS2 pixels (shade_early in ubershader_pgs.comp); letters (PSMT4HL/HH, flag TEX_INFO_GLYPHS) are drawn as smooth curves (sample_glyphs).
- Button signs (L1, circle ..) sit at the address of the shown frame, in its unused upper byte. They were taken for a read of the frame: low resolution, wrong place in 16:9, page layout decided anew. texture_is_own_frame() compares the bits too. The ability page went from 6.9 render passes to 1.
- Flat pictures: the filter stays inside the piece that is drawn (stray lines beside portraits). Mode 17 of sample_circuit.frag: single samples that stand out from all around them are clamped (dotted seams).
- load_lazy_palettes wrote replaced palettes back in the wrong order (Modena's portrait): older slots first now.
- 16:9 menu: gear = the pieces at depth 0 from the menu sheet (tex0 221312600), anchored left; main page's buttons too; status page has the same panel but wide boxes (known from the frame before); name plates run to the right edge; focus gauge belongs to the HUD; long pieces at the picture's border (speed lines) are not squeezed (NOT SEEN yet in play).
- <pack>.more beside a pack adds textures (menu frames, "Completed", portraits). Pictures smaller than their texture (96x96 of 128x128) can be replaced too.
- Tests: recreq also saves the GS memory (<file>.vram, PGS_VRAM of pgs-replay), so letters show in replays; hookreq "<frames>" lists every 2D piece in snap/pieces.txt; PGS_TEX_DUMP with a pack loaded writes only what the pack lacks; quitreq ends the game. Do not replace Test.bat while it runs (cmd reads on in the new file and starts the game again).
- pgs-replay on llvmpipe crashes now and then inside LLVM while compiling: just run it again.
- Open: portraits of the people not rescued yet have no new texture; fine horizontal stripes in the blurred menu background.
- Heat haze of the last boss (6-18): the frame copied aside comes back in 256 tiles (CT32 texture); not squeezed any more. A seam between the top quarters is left; pgs-replay shows a small one too with all shortcuts off.
- Tour of 45 places at 2048x1792 (bosses, village, start of area 1): no crash, 60 fps; 6-23 has 54..57 for the first ten seconds. The tour's own pictures are black on Windows (use live_NNN.png); to be fixed.
- Aspect ratio "16:10 Wide" (`aspect = wide16:10`, for MacBooks): g_musashiSqueeze = 4:3 / shape (0.75 or 0.833) drives camera, culling, HUD, menus and the world map's backdrop. More 16:10 resolutions in the list (2880x1800, 3024x1890, 3456x2160). Checked on the PC at 1920x1200: 4-10, pause menu, Equipment. Not on the Mac yet.
- 2026-12-27 04:05  Night work (Windows). (1) Settings / cheats pages and the SELECT prompt in the game's own style: ps2x_overlay_style.inl draws them from textures/menu/{font.png,font.txt,sheet.png,icons.png}, made by musashi/tools/menu_assets.py from the player's own disc data (never in the repository); without these files plain shapes and the built-in font. (2) Pause menu backdrop: the game's three passes of shifted copies are skipped (BlurHook, modes 0x79-0x7F) and the final copy of the frame is softened in the ubershader (TEX_INFO_SOFT_FRAME, GSPgs::SetSoftFrame(frame, picture)), ramped over 0.33 s; memory card pages of the title (0x14-0x1F) soften only the title picture, because their text is in the same frame. (3) Untextured shapes are no longer drawn in PS2 pixels (single_sample_heuristic demoted them), and lines are true rectangles from 4x samples up (PGS_PLAIN_LINES=1: old way): maps, pointers, message boxes. The radar's round red mark under the arrow is left out. (4) Message box outlines are lines and stay in the middle (GSSpriteHookInfo::line). (5) Uploads up to 128 pages are tracked, so the title picture (512x448, 32 bit) can have a new texture (babe97d60bad56b7). (6) "Display 33" while "Game 60": the monitor sleeps and Windows composes on its timer; the tour now prints the game's own rate too.
- 2026-12-27 04:30  Heavy places (2-6: 53k primitives a frame, 6-23: 33k) ran at 44..55 fps on the PC with every thread half idle. Found with the new sampling profiler (Windows: file "profreq" <seconds> in the snap folder -> profile.txt; names from build/ps2EntryRunner.map; ps2x_windows_launch.cpp): the EE thread waited in mtvuPush because more than 8 MB of VIF data per frame were queued. Now 24 MB, DMA chains are handed over instead of copied and their buffers are reused: 2-6 steady 60 at 16x; the whole tour of 151 places at 16x / 2048x1792: 58.7 to 60.8, no audio underruns. (Settings asked for with setreq are saved: put the ini back afterwards.) Also: coarse tile size of the binning no longer jumps from 16 to 32 pixels at 26.7k primitives (limit 62 MB instead of 48).
- 2026-12-27 10:10  Menu letters: the palette of the font (block 15944) is 00 2b 5e 80 09 11 1a 22 33 3b 44 4d 55 66 6f 77; menu_assets.py had guessed the order (lumpy, heavy letters). Letters are now traced as smooth outlines and stored as distance fields (font.txt "128 sdf 32"), drawn by a small shader, sharp at any size. SELECT button: two lines, narrow, clear of the help bar. Portraits of the rescue list: ME2101..ME2128.RTM on the disc (TIM2 96x96, 16 colours; ME2000 no. 3 = "unknown"), read with textures-ai/portraits/faces.py; dots removed, Real-ESRGAN anime twice, smooth outline, original colours, 512x512; ids computed in ids.py (both palette id variants). All 28 checked in game. Pitfall: numpy uint8*128 wraps. "shotreq" pictures do not contain our own overlay; live_*.png do. pad.txt: third number = start in seconds from reading, not a pause.
- 2026-12-27 10:15  Rescue list ends at 28: RescueListHook on dispRescueFaceSprt__8CBF2Menuii (MenuDLL 0x1EED210), set after every load of MenuDLL; no picture, no name for persons above 28. Checked with the 28/28 save.

## Button icons and the wide title (27 Dec 2026)
- `textures/menu/pictures.pak` (made by `musashi/tools/picture_pack.py`, not in the repo: it holds game art): 1 = title picture in 16:9, 2 = button signs. The sprite hook can swap a sprite for one of these pictures (`GSSpriteHookResult::picture`). Without the file everything falls back to the game's own signs and a 4:3 title.
- `src/lib/musashi_pictures.inl`: signs in the game's text and pages (disc cell + symbol/letters + digit become one sign), title placement. The replay tool includes it too: `PGS_PICTURES`, `PGS_SIGNS=0..2`, `PGS_TITLE=<4:3 / shape>`.
- `button_icons = auto|playstation|xbox|nintendo`; auto goes by the controller's name. Signs go by position on the pad.
- The title is wide in modes 0x0A-0x1F; movies stay 4:3. A movie counts as over as soon as the mode moves on to 0x0D or later.

## Launcher (27 Dec 2026)
- `src/lib/ps2x_launcher.inl`, opened by main.cpp between loadELF and run, in the game's window: Play (HD textures, fullscreen), Video, Controls (lights up what is pressed), Cheats. Same drawing code (`Look`, `drawTabs`, `settingLine`) and settings file as the menu in the game; changes are saved at once, the window changes on Play. Controller, keyboard, mouse.
- `PS2X_LAUNCHER=0` skips it. Tests skip it unless a file `launcher` is in the PS2X_LIVE_SNAP folder; `uireq` presses its buttons.
- The GS starts before it: anti-aliasing from "Off" to anything else needs a new process. Exit code 77 (Windows: ps2x_windows_launch.cpp and game.bat start it again), execv elsewhere.
- Pictures (not in the repo): `textures/menu/title.png` 2560x1440 and `icon.png`.

## First start (27 Dec 2026)
- `src/lib/ps2x_setup.inl`: opens when `disc/` or the image beside the program is missing (Windows: ps2x_windows_launch.cpp runs `Musashi.exe --setup`, exit 78 = done; elsewhere main.cpp when started without arguments). Drop, choose or find the .iso (SLUS-20983 only), read it once from start to end, hard link (same drive) or copy it beside the program, unpack the 16 files the port opens, each checked by size and CRC-32. Nothing is compiled: the translated code is in the program.
- `textures/menu/loading.png` (not in the repo): the nine running poses and the words as distance fields, `musashi/tools/loading_art.py` from a recording of the loading screen.
- Tests: `dropreq` (path) in the PS2X_LIVE_SNAP folder is a dropped file; `musashi/windows/First start test.bat` goes into `test\` and tries everything in an empty folder.

## Mods (27 Dec 2026)
Five mods by GAME-BOZZA (github.com/gn754061-design/musashi-samurai-legend-arabic, MIT): Modern camera, Jump cancel, Modern sprint, Modern respawn, Stability fixes. Page Mods in the launcher and in the game's settings menu (SELECT), all Off by default, `mods` = hex bits in the ini.
- `musashi/tools/mods_from_pnach.py` turns the author's .pnach files into `src/lib/musashi_mods.inl`. `ps2x_mods.cpp` carries out the machine code of the changed functions while a mod is on and gives the translated functions back when it is off. Switched between two frames, no restart.
- Checked: 33,000 random runs of the untouched functions against the translated ones, no difference. In the game: fresh / on / off in the same spot, off = fresh for speed, L3, jump cancel and both camera axes.
- Modern respawn makes real checkpoints (0x251100: place AND progress). Switching it off stops new ones; the last one stays until the next normal checkpoint. Do not undo only the place (game+0xF0).
- Tests: `setreq` takes `mods = 1f` and `cheats = 0`, file `diereq` takes all HP, file `launcher` opens the launcher, `[modtest]` lines in test.log.
- Keyboard: F = L3.

## Languages (27 Dec 2026)
French, German, Spanish, Italian from the player's own European disc (SLES-53521), chosen on the launcher's page Languages. Voices stay English (the European disc has no others).
- Both discs are built alike; the 8th number of a 48-byte directory entry is the language (US: 0 Japanese, 1 English; Europe: 0 Japanese, 1 American English, 2 English, 3 French, 4 Spanish, 5 German, 6 Italian). The American loader always takes 1.
- `ps2x_language.cpp`: ps2xLanguageBuild() makes `languages.pak` (13.8 MB, 0.4 s) beside the program: changed directory entries and the files they point to. `readCdSectors` (Support.h) hands them out: entries patched on the way, sectors from 0x400000 on answered from the file. Nothing of the game's code changes.
- `musashi_languages.inl` (positions and numbers only) comes from `musashi/tools/languages/gen.py` (needs usa.iso, pal.iso, scan.py, cmp2.py, tex.py first): 4847 lines by run of equal English lines, 57 picture files, boxes with the translators' sizes. Raise the number in kMagic when the format or the table changes: the page then asks for the disc again.
- Letters: Europe writes accents as 0x99 xx (sign 0x272 + xx). They become two-byte codes of the same signs (658..895 copied from the European font over unused kanji); AccentHook (game_overrides.cpp) gives them their width in CFnt::drawFont and CFnt::getSize.
- English on purpose: ending credits (ME5009, other layout), title picture (our wide one), wanted pictures (MP60017), DEBUG MENU, three lines of SL00117. European extras (art gallery, jukebox, difficulty modes) are program code, not texts.
- Own menus: `ps2x_translations.inl`, looked up in gameText/textSize by the English line. Menu font: `musashi/tools/menu_font_accents.py` adds the accents from the European font.
- Fixed on the way: letters that start far left were taken for the health dials (musashiPlace).

## Platforms (27 Dec 2026)
- One source for all. Started without arguments (macOS, Linux, Android) main.cpp finds its folder, runs the setup, sets the PS2X_ switches and, if nobody reads its output, writes `musashi.log` there. macOS: inside `Musashi.app` the files lie beside the app, MoltenVK in Contents/Frameworks, `caffeinate` keeps the screen on.
- Linux: clang 18, about 40 min on two cores. FFmpeg static with only mpeg2video, linked with `-static-libstdc++ -static-libgcc`; needs glibc 2.38. Checked with a software GPU (Xvfb, lavapipe): setup from the disc image, launcher, title, menus, memory card, 4-6 up to the boss. lavapipe is far too slow for paraLLEl-GS (its pipelines take minutes); `PS2X_GS_PGS=0` for such tests.
- macOS check without a Mac: every runtime file compiles with `zig c++ -target aarch64-macos` (pip package ziglang brings the headers; no frameworks, so no linking).
- Android: built with the NDK r28c sysroot and clang 18 (cross file: ANDROID=TRUE, `--target=aarch64-linux-android29`, compiler-rt, libunwind.a), packed by `android/build-apk.sh`. OpenGL ES 3 for menus and picture (ps2xGlsl() turns the 330 heads into 300 es), Vulkan for the GS. Not run on a device yet.
- Android differences: setup and launcher share one window (an app cannot start itself anew), "Off" to other anti-aliasing counts from the next start, no frame generation, the game waits while another app is in front (ps2xAppPaused), menu files come from the APK's assets (`files.txt`).
- Buttons on the screen: `ps2x_touch.inl`, fed into raylib's controller 0. `PS2X_TOUCH=1` draws them on a computer, `PS2X_WINDOW=2400x1080` gives the window a phone's shape.
- The game's thread gets 32 MB of stack on macOS and Android (GameThread in ps2_runtime.cpp).
- Tests: `PS2X_PAD_LIVE` takes one press per line. An incomplete save folder (icon.sys or an .ICO missing) counts as no save.
- `Musashi.app` built on Linux (27 Dec 2026, not started on a Mac yet): zig c++ (`-target aarch64-macos.13.0 -mcpu=apple_m1`) for all objects, raylib's own release library for macOS (its Cocoa part needs Apple's headers), MoltenVK from Khronos' release, ld64.lld with small .tbd files that only name the frameworks and `-undefined dynamic_lookup`, static libc++ with nothing exported, bundle signed ad hoc with rcodesign. unity_1407 (ps2_debug_panel.cpp) needs `-include float.h` instead of the precompiled header.
- An app keeps its data in `~/Library/Application Support/Musashi` (main.cpp macData()): menu files copied out of Contents/Resources/files, saves and texture packs of the first Mac version taken over. Beside the app if `disc` or `textures/menu` are there.

## FSR 2, 3, 4 and AMD's frame generation (27 Dec 2026)
- `src/lib/gs/temporal/` (GsTemporal::Engine) sits between paraLLEl-GS and the picture: takes the finished 3D picture, depth (ZBP 0xE0, PSMZ16S, larger = nearer) and motion, runs the upscaler and hands the result back before the 2D part (HUD, bubbles) is drawn. Motion is exact: every triangle is matched with the same one in the last frame. Camera from `CWorldEnv::main` (0x1241F0, matrix at +0x80).
- `third_party/fidelityfx/`: AMD SDK 1.1.4 (MIT) with its Vulkan backend, own shader build. FSR 2, FSR 3, frame interpolation, optical flow on every system. FSR 4: AMD's signed `amd_fidelityfx_upscaler_vk.dll` (SDK 2.4.0, `bin/`, redistributable with its licence), Windows only, loaded at run time (`gs_fsr4.cpp`); if it offers no 4.x for the card, FSR 3 is used. RX 7900 XT: 4.1.2.
- Settings: `filter = sharp|smooth|fsr|fsr2|fsr3|fsr4`, `fsr_quality = 0..3` (0 = by the graphics card; replaced fsr_scale on 2026-12-28), `internal_resolution = 1..6`, `frame_generator = own|fsr3`.
- Generated pictures: HUD copied from the finished picture, never interpolated.
- Speech bubbles have garbage z: the start of the 2D part is recognised by their fill picture (`fillImage`). Tile seams (see-through rows in letters) came from the 0.5 texel inset in ubershader_pgs.comp.
- Granite named VK_SHADER_STAGE_ALL for its bindless sets: lavapipe writes one slot per stage bit, past its own memory (random crashes and hangs). Now graphics + compute, in `granite.patch`.
- Checked on the PC: 160 places at 60 fps (first 80 FSR 3 + generated frames, last 80 FSR 4). Not run yet on Mac, Android, Steam Deck or an Nvidia card. DLSS waits for an RTX card to test on.

## Launcher without game code (28 Dec 2026)
- `-DPS2X_GAME_LIBRARY=ON`: ps2EntryRunner without src/runner and src/dlls. `src/lib/ps2x_game_host.cpp` opens `game/musashi_game_<n>.dll|so|dylib` and copies its function table; interface `gamelib/game_api.h`, C functions only, because the library is built by Zig's clang (Windows: mingw ABI) and the program by clang-cl. Raise `kBuild` in ps2x_builder.inl when R5900Context, VU1State or the API change.
- `musashi/tools/make_game.py`: from_disc.py, then about 80 pieces of 2.5 MB plus one per module, compiled with `zig c++`. RX 7900 XT PC: compiling 5.5 min on all threads. Same speed in the game (60 fps, tour).
- `musashi/tools/from_disc.py`: disc image to all generated code, identical to the code of the tested builds (44,989 functions, 24 modules, 3 vector programs). `musashi/config/functions.csv.gz` is the address map. ps2_recomp writes one file (PS2X_RECOMP_PACK) because virus scanners slow down 45,000 small ones (disc to code on Windows: 10 min before, 2.5 min now).
- `ps2xRuntime/launcher/menu` is drawn by `musashi/tools/launcher_art.py`; nothing comes from the game. `pack_launcher.sh` stops when it finds anything of the game.
- HD textures: `ps2x_textures.inl` takes a stored .zip or new.pak from the player's computer. Nothing is downloaded.
- Tests: `Launcher test.bat` logic: `Musashi.exe --setup` with PS2X_LIVE_SNAP, `dropreq`, `uireq`, `texreq`.

## Android app from the launcher (2026-12-28)
- Page "Android" (ps2x_android_maker.inl) -> tools/make_apk.py: make_game.py --target android (Zig, aarch64-linux-musl, x18 reserved, 16 KB pages, linked against empty stand-ins for libc.so/libm.so: only strstr is taken from the phone), then the empty app (tools/android/app.apk) + library + languages.pak, signed in plain Python (APK Signature Scheme v2, RSA 2048, key kept in game/android.key).
- Checked: apksigner verifies it; the library was loaded by a small ELF loader under qemu-aarch64 and ps2xGameOpen accepts the app's structure sizes (1648/664/48). Never run on a phone yet.
- pack_launcher.sh must keep Zig's musl headers for this (PHONE).

## 2026-12-28, night: picture, stutters, pop-in

- FSR looked grainy because it was fed 512x448 without anti-aliasing and then sharpened at 0.87 by FSR 1's pass. Levels now: 1 performance (512x448 in, 1024x896 out), 2 quality (1024x896 in, 1536x1344 out), 3 best (1024x896 with 16 samples, 2048x1792 out). Sharpness 0.18 for FSR 2-4, 0.55 for FSR 1. The HUD is laid over the upscaled picture unfiltered (`still.comp`). FSR is left out for films and 2D screens.
- Internal resolution x3: 16 samples shrunk on the graphics card (`shrink.comp`); x4: every sample a pixel; x5, x6: the FSR 3 engine over several frames from 2048x1792. The menu shows x5 and x6 only with 16 samples.
- Stutters: the diagnostic dump that read all of the game's memory twice every 5 seconds ran for everybody (Windows start sets PS2X_PERF_LOG=1); it needs =2 now. Shaders are compiled ahead from `gs_variants.inl` and kept in `cache/shaders.bin`; new ones met in play go to `cache/variants.txt`. `[present] ... longest wait` in the log is the longest gap between two frames shown.
- HD textures: a card of its own with 6 GB or more loads all of them ahead and keeps them; from 4 GB 1 GB is kept; otherwise 384 MB. The log says which: `[textures]`. Without BC7 (many phones) they are unpacked at half size (`bcdec.h`); test with `PGS_NO_BC7=1`.
- Pop-in: `DetailHook` in game_overrides.cpp (enemies, objects, chests: shadows and effects at 2x, movement at 2.5x the distance; `PS2X_FAR_DETAIL=0` turns it off) and three words in the TOML at 0x210050.. (townspeople).
- 16 samples do not run on lavapipe: x3 to x6 and FSR "best" must be looked at on a real card.
- Loading screens run up to six times as fast (`LoadingHook` on CGame::LoadIngDisp + `g_ps2xHurryUntil` in EeScheduler.cpp): the game only counts frames there. `PS2X_FAST_LOADING=0` turns it off; the log says `[loading] frames in s`.
- FSR "auto" is "best" on cards of their own with 8 GB and 16 samples. FSR 2 "quality" is fed from 16 samples too: from one sample per point it leaves steps on the edges of what moves.
- Steady 32-33 frames shown while the game makes 60, VSync on or off, wait inside atio6axx.dll below SwapBuffers: a limiter of the AMD driver, not the port.
