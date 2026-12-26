@echo off
rem The steps of build.bat; started by it, its output goes to logs\build.log.
cd /d "%~dp0"
set "ROOT=%CD%"
set "VSROOT=E:\VisualStudio\BuildTools"
if not exist "%VSROOT%\Common7\Tools\VsDevCmd.bat" for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do set "VSROOT=%%i"
if not exist "%VSROOT%\Common7\Tools\VsDevCmd.bat" (echo Visual Studio Build Tools not found & exit 90)
echo step: compiler settings
set VSCMD_SKIP_SENDTELEMETRY=1
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64
echo step: path
set "PATH=%VSROOT%\VC\Tools\Llvm\x64\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
clang-cl --version
cmake --version

echo step: source
set "SRC=%ROOT%\source\musashi-port"
if not exist "%SRC%\CMakeLists.txt" (
  echo unpacking the source
  tar -xf "%ROOT%\source\musashi-port-windows.zip" -C "%ROOT%\source"
)
if not exist "%SRC%\ps2xRuntime\src\dlls\dll_MenuDLL.cpp" (
  echo unpacking the game code
  tar -xf "%ROOT%\source\game-code.tar.gz" -C "%SRC%\ps2xRuntime"
)
rem Changed files sent as one archive: unpacked over the source once.
if exist "%ROOT%\source\update.tar.gz" (
  echo unpacking the update
  tar -xf "%ROOT%\source\update.tar.gz" -C "%SRC%\ps2xRuntime"
  move /y "%ROOT%\source\update.tar.gz" "%ROOT%\source\update_done.tar.gz"
)
echo step: configure
if not exist "%ROOT%\build\build.ninja" (
  cmake -S "%SRC%" -B "%ROOT%\build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_SCCACHE=OFF -DPS2X_BUILD_RECOMP=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF
  if errorlevel 1 (exit 91)
)
echo step: compile %time%
ninja -C "%ROOT%\build" -k 20 ps2EntryRunner
if errorlevel 1 exit 92
echo waiting until the game is closed, then replacing it %time%
set TRIES=0
:replace
copy /y "%ROOT%\build\ps2xRuntime\ps2EntryRunner.exe" "%ROOT%\game\Musashi.exe" > nul 2>&1
if not errorlevel 1 goto replaced
set /a TRIES+=1
if %TRIES% geq 900 (echo Musashi.exe is still in use & exit 93)
ping -n 3 127.0.0.1 > nul
goto replace
:replaced
copy /y "%ROOT%\build\ps2xRuntime\*.dll" "%ROOT%\game\"
echo step: done %time%
exit 0
