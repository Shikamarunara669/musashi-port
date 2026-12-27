@echo off
title Musashi - new textures: joining the file
cd /d "%~dp0"
echo start %time% > join.log
if exist remake.pak del remake.pak
copy /b p000+p001+p002+p003+p004+p005+p006+p007+p008+p009+p010+p011+p012+p013+p014+p015+p016+p017+p018+p019+p020+p021+p022+p023+p024+p025+p026+p027+p028+p029+p030 part1 >> join.log
copy /b p031+p032+p033+p034+p035+p036+p037+p038+p039+p040+p041+p042+p043+p044+p045+p046+p047+p048+p049+p050+p051+p052+p053+p054+p055+p056+p057+p058+p059+p060 part2 >> join.log
copy /b part1+part2 remake.pak >> join.log
certutil -hashfile remake.pak SHA256 | findstr /i /c:"d6ad8eb0e45def6ef5d0a9ef4e9e477b72dd98c489ca6560a4ddc94e25d7a31b" > nul
if errorlevel 1 (echo BAD >> join.log) else (echo GOOD >> join.log & del p0?? part1 part2 & move /y remake.pak ..\..\game\textures\redrawn.pak >> join.log)
echo end %time% >> join.log
