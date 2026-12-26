@echo off
rem Builds the Windows version. Everything stays in this folder: source\ (code), build\ (compiler output), game\ (the result).
setlocal
cd /d "%~dp0"
set "ROOT=%CD%"
if not exist logs mkdir logs
set "LOG=%ROOT%\logs\build.log"
echo build started %date% %time% > "%LOG%"
echo Building the Windows version. This window closes when it is done. Progress: logs\build.log

set "VSROOT=E:\VisualStudio\BuildTools"
if not exist "%VSROOT%\Common7\Tools\VsDevCmd.bat" for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath`) do set "VSROOT=%%i"
if not exist "%VSROOT%\Common7\Tools\VsDevCmd.bat" (echo Visual Studio Build Tools not found >> "%LOG%" & set RC=90 & goto end)
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >> "%LOG%" 2>&1
set "PATH=%VSROOT%\VC\Tools\Llvm\x64\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
clang-cl --version >> "%LOG%" 2>&1
cmake --version >> "%LOG%" 2>&1

set "SRC=%ROOT%\source\musashi-port"
if not exist "%SRC%\CMakeLists.txt" (
  echo unpacking the source >> "%LOG%"
  tar -xf "%ROOT%\source\musashi-port-windows.zip" -C "%ROOT%\source" >> "%LOG%" 2>&1
)
if not exist "%SRC%\ps2xRuntime\src\dlls\dll_MenuDLL.cpp" (
  echo unpacking the game code >> "%LOG%"
  tar -xf "%ROOT%\source\game-code.tar.gz" -C "%SRC%\ps2xRuntime" >> "%LOG%" 2>&1
)
if not exist "%ROOT%\build\build.ninja" (
  cmake -S "%SRC%" -B "%ROOT%\build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPS2X_ENABLE_LTO=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_SCCACHE=OFF -DPS2X_BUILD_RECOMP=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF >> "%LOG%" 2>&1
  if errorlevel 1 (set RC=91 & goto end)
)
ninja -C "%ROOT%\build" -k 20 ps2EntryRunner >> "%LOG%" 2>&1
set RC=%errorlevel%
if not "%RC%"=="0" goto end
copy /y "%ROOT%\build\ps2xRuntime\ps2EntryRunner.exe" "%ROOT%\game\Musashi.exe" >> "%LOG%" 2>&1
copy /y "%ROOT%\build\ps2xRuntime\*.dll" "%ROOT%\game\" >> "%LOG%" 2>&1
:end
echo build exit %RC% %date% %time% >> "%LOG%"
endlocal
