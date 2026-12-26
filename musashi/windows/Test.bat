@echo off
rem Claude's test run: input comes from test\pad.txt, pictures and state go to test\snap.
setlocal
set "T=%~dp0test"
if not exist "%T%\snap" mkdir "%T%\snap"
type nul > "%T%\pad.txt"
echo // none > "%T%\cheats.pnach"
set "PS2X_PAD_LIVE=%T%\pad.txt"
set "PS2X_LIVE_SNAP=%T%\snap"
set PS2X_LIVE_SNAP_EVERY=2
set "PS2X_CHEATS=%T%\cheats.pnach"
set PS2X_SKIP_FMV=1
set PS2X_CHAIN_LOG=1
if exist "%T%\texdump\" set "PGS_TEX_DUMP=%T%\texdump"
if exist "%T%\fg_force" set PS2X_FG_FORCE=1
title Musashi test
call "%~dp0game.bat" test
