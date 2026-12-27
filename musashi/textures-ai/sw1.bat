@echo off
cd /d "%~dp0"
echo %time% > swap.log
tasklist /fi "imagename eq Musashi.exe" | find /i "Musashi.exe" > nul && (echo Close the game first. & echo GAME RUNNING >> swap.log & timeout /t 6 & exit /b)
if not exist "..\game\textures\new.pak" (echo NO new.pak >> swap.log & exit /b)
if not exist "..\game\textures\redrawn.pak" if not exist "..\game\textures\before.pak" (echo NOTHING TO SWAP >> swap.log & exit /b)
cd ..\game\textures
if exist redrawn.pak (
  ren new.pak before.pak
  if exist new.pak.more ren new.pak.more before.pak.more
  ren redrawn.pak new.pak
  if exist redrawn.pak.more ren redrawn.pak.more new.pak.more
  echo Now on: the REDRAWN textures.
  echo REDRAWN >> "%~dp0swap.log"
) else (
  ren new.pak redrawn.pak
  if exist new.pak.more ren new.pak.more redrawn.pak.more
  ren before.pak new.pak
  if exist before.pak.more ren before.pak.more new.pak.more
  echo Now on: the textures from BEFORE.
  echo BEFORE >> "%~dp0swap.log"
)
timeout /t 4 > nul
