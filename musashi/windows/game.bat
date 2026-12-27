@echo off
rem Shared by "Play Musashi.bat" and "Test.bat": the settings the game runs with.
cd /d "%~dp0game"
if not exist ..\logs mkdir ..\logs
if not exist ..\saves-backup mkdir ..\saves-backup
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss"') do set "STAMP=%%i"
tar -acf "..\saves-backup\mc0-%STAMP%.zip" -C disc mc0
set "PS2X_CD_IMAGE=%CD%\Musashi - Samurai Legend (USA).iso"
set PS2X_PERF_LOG=1
set PS2X_VU_COMPILED=1
set PS2X_MTVU=1
set PS2X_GS_PGS=1
set PS2X_SIF_HWALIGN=1
set PS2X_GS_STRIPS=1
set PS2X_GS_ROWLOCAL=1
set PS2X_GS_TIGHT_SPANS=1
set PS2X_GS_GPU=1
if exist "..\logs\%1.log" move /y "..\logs\%1.log" "..\logs\%1_prev.log" > nul
echo %1 started %date% %time% > "..\logs\%1.log"
Musashi.exe "%CD%\disc\SLUS_209.83" >> "..\logs\%1.log" 2>&1
rem 77: settings chosen in the launcher need a new start, now straight into the game.
if not %errorlevel%==77 goto ended
set PS2X_LAUNCHER=0
Musashi.exe "%CD%\disc\SLUS_209.83" >> "..\logs\%1.log" 2>&1
:ended
echo %1 ended %date% %time% exit %errorlevel% >> "..\logs\%1.log"
