@echo off
title Texture painter - close this window to stop it
cd /d "%~dp0"
where py > nul 2> nul && (py -3 paint.py & goto end)
python paint.py
:end
timeout /t 5 > nul
