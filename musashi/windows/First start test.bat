@echo off
rem Claude: tries the first start in an empty folder (test\fresh), which is deleted again afterwards. The game folder is not touched.
setlocal
cd /d "%~dp0"
set "T=%CD%"
if exist fresh rmdir /s /q fresh
mkdir fresh\textures\menu
copy /y ..\game\Musashi.exe fresh\ > nul
copy /y ..\game\*.dll fresh\ > nul
copy /y ..\game\textures\menu\*.* fresh\textures\menu\ > nul
type nul > pad.txt
set "PS2X_PAD_LIVE=%T%\pad.txt"
set "PS2X_LIVE_SNAP=%T%\snap"
set PS2X_LIVE_SNAP_EVERY=1
set PS2X_SKIP_FMV=1
title Musashi first start test
fresh\Musashi.exe
dir /s /a fresh\disc > ..\logs\fresh_files.log
dir /a fresh >> ..\logs\fresh_files.log
copy /y fresh\logs\setup.log ..\logs\fresh_setup.log > nul
copy /y fresh\logs\play.log ..\logs\fresh_play.log > nul
rmdir /s /q fresh
echo ended >> ..\logs\fresh_files.log
