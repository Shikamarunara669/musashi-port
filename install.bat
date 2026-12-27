@echo off
rem Builds Musashi: Samurai Legend from your own disc image, on Windows 10/11 (64 bit). See INSTALL.md.
rem   Drop the .iso on this file, or:  install.bat "D:\Musashi.iso"
setlocal EnableExtensions
title Building Musashi - keep this window open
cd /d "%~dp0"
set "REPO=%CD%"
set "OUT=%REPO%\out"
set "LOG=%OUT%\install.log"
set "GAME=%OUT%\Musashi"
if "%~1"=="" (set "WHY=Drop your disc image (.iso) on install.bat." & goto stop)
if not exist "%~1" (set "WHY=There is no such file: %~1" & goto stop)
set "ISO=%~f1"
if not "%REPO: =%"=="%REPO%" (set "WHY=The path of this folder has a space in it. Move it, for example to C:\musashi-port." & goto stop)
if not "%REPO:~40,1%"=="" (set "WHY=The path of this folder is too long for Windows. Move it, for example to C:\musashi-port." & goto stop)
if not exist "%OUT%" mkdir "%OUT%"
echo started %date% %time% > "%LOG%"

where git > nul 2>&1 || (set "WHY=Git is missing. Step 1 in INSTALL.md installs it." & goto stop)
set "PY="
for %%p in (python.exe py.exe) do if not defined PY (%%p -c "import sys; sys.exit(sys.version_info < (3, 8))" > nul 2>&1 && set "PY=%%p")
if not defined PY (set "WHY=Python 3 is missing. Step 1 in INSTALL.md installs it." & goto stop)
set "BASH="
for /f "delims=" %%g in ('where git') do if not defined BASH if exist "%%~dpg..\bin\bash.exe" set "BASH=%%~dpg..\bin\bash.exe"
if not defined BASH (set "WHY=Git for Windows (with its bash.exe) is needed. Step 1 in INSTALL.md installs it." & goto stop)
set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -products * -latest -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (set "WHY=The Visual Studio Build Tools with Clang are missing. Step 1 in INSTALL.md installs them." & goto stop)
set VSCMD_SKIP_SENDTELEMETRY=1
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >> "%LOG%" 2>&1
set "PATH=%VSROOT%\VC\Tools\Llvm\x64\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
cd /d "%REPO%"
for %%t in (clang-cl cmake ninja) do where %%t > nul 2>&1 || (set "WHY=%%t is missing from the Visual Studio Build Tools. Step 1 in INSTALL.md installs it." & goto stop)
set FLAGS=-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_SCCACHE=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF

echo 1/5 Recompiler
cmake -S . -B "%OUT%\recomp" %FLAGS% -DPS2X_BUILD_RUNTIME=OFF >> "%LOG%" 2>&1 || (set "WHY=The recompiler could not be configured." & goto stop)
ninja -C "%OUT%\recomp" ps2_recomp >> "%LOG%" 2>&1 || (set "WHY=The recompiler did not build." & goto stop)
echo 2/5 Your disc is turned into code (5 to 15 minutes)
if exist "%OUT%\disc_done.txt" goto converted
%PY% musashi\tools\from_disc.py "%ISO%" --recomp "%OUT%\recomp\ps2xRecomp\ps2_recomp.exe" || (set "WHY=The disc could not be converted. The reason is in the lines above." & goto stop)
echo done > "%OUT%\disc_done.txt"
:converted
echo 3/5 Renderer (paraLLEl-GS)
"%BASH%" ps2xRuntime/patches/parallel-gs/setup.sh >> "%LOG%" 2>&1 || (set "WHY=paraLLEl-GS could not be fetched." & goto stop)
echo 4/5 The game itself: the long part, 10 minutes to over an hour
cmake -S . -B "%OUT%\game" %FLAGS% -DPS2X_BUILD_RECOMP=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF >> "%LOG%" 2>&1 || (set "WHY=Configuring failed." & goto stop)
ninja -C "%OUT%\game" ps2EntryRunner >> "%LOG%" 2>&1 || (set "WHY=The build ended with an error." & goto stop)
echo 5/5 Putting it together
if not exist "%GAME%" mkdir "%GAME%"
copy /y "%OUT%\game\ps2xRuntime\ps2EntryRunner.exe" "%GAME%\Musashi.exe" >> "%LOG%" || (set "WHY=The program could not be copied. Is the game still open?" & goto stop)
copy /y "%OUT%\game\ps2xRuntime\*.dll" "%GAME%\" >> "%LOG%"
copy /y "%OUT%\game\ps2xRuntime\AMD FSR licence.txt" "%GAME%\" >> "%LOG%" 2>&1
echo.
echo Done: %GAME%\Musashi.exe
echo Start it and give it your disc image once more. The folders out\game and out\recomp can be deleted.
echo Keep the program to yourself: it contains code made from the game.
pause
exit /b 0
:stop
echo.
echo STOPPED: %WHY%
if exist "%LOG%" echo Details: %LOG%
pause
exit /b 1
