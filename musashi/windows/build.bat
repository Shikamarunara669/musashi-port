@echo off
rem Builds the Windows version. Everything stays in this folder: source\ (code), build\ (compiler output), game\ (the result).
title Building Musashi - keep this window open
cd /d "%~dp0"
if not exist logs mkdir logs
echo Building the Windows version. Please keep this window open: it closes by itself when it is done.
echo Progress is written to logs\build.log
echo build started %date% %time% > logs\build.log
cmd /d /c build_steps.bat >> logs\build.log 2>&1 < nul
echo build exit %errorlevel% %date% %time% >> logs\build.log
