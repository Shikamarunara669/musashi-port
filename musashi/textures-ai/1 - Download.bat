@echo off
rem Downloads the free image generator and its model files into this folder and checks them. Nothing is installed elsewhere.
rem FLUX 3 Image Klein: FLUX Kommunity License. stable-diffusion.cpp: MIT. Qwen3-VL: Apache 2.0.
title Downloading the texture painter - keep this window open
cd /d "%~dp0"
if not exist models mkdir models
echo download started %date% %time% > setup.log
call :get sd.zip "https://github.com/leejet/stable-diffusion.cpp/releases/download/master-1307-0a45f1e/sd-master-0a45f1e-bin-win-vulkan-x64.zip" c5243240d92027d2b59e835e8e863d83bfad5494b2ba551707189767ef56b8f8
call :get models\flux2-vae.safetensors "https://huggingface.co/Comfy-Org/flux2-dev/resolve/main/split_files/vae/flux2-vae.safetensors" d64f3a68e1cc4f9f4e29b6e0da38a0204fe9a49f2d4053f0ec1fa1ca02f9c4b5
call :get models\Qwen3VL-4B-Instruct-Q8_0.gguf "https://huggingface.co/Qwen/Qwen3-VL-4B-Instruct-GGUF/resolve/main/Qwen3VL-4B-Instruct-Q8_0.gguf" 054721f478bc5fa6beffb7f38eae575d45298f88cbb8d2f83ef675a727863eb1
call :get models\flux3-image-klein-Q8_0.gguf "https://huggingface.co/leejet/flux-3-image-klein-GGUF/resolve/main/flux3-image-klein-Q8_0.gguf" 8b71ffd749bcacbd50cc0acca4f2d31a044c94412743e1e780db99bf13f89752
if exist sd.zip.ok (
  if not exist program mkdir program
  tar -xf sd.zip -C program
  echo unpacked %time% >> setup.log
)
echo download ended %date% %time% >> setup.log
timeout /t 5 > nul
exit /b

:get
if exist "%~1.ok" (echo have %~1 >> setup.log & exit /b)
echo.
echo %~1
echo get %~1 %time% >> setup.log
curl.exe -L --fail --retry 10 --retry-delay 5 -C - -o "%~1" "%~2"
echo   curl exit %errorlevel% %time% >> setup.log
set "SUM="
for /f "skip=1 delims=" %%h in ('certutil -hashfile "%~1" SHA256') do if not defined SUM set "SUM=%%h"
set "SUM=%SUM: =%"
if /i "%SUM%"=="%~3" (echo ok > "%~1.ok" & echo   verified >> setup.log) else (echo   WRONG CHECKSUM %SUM% >> setup.log & del "%~1")
exit /b
