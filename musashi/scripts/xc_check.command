#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
exec > "$C/xc_check.txt" 2>&1
xcode-select -p; xcrun --find xctrace; xcrun xctrace version; ls /Applications | grep -i -e xcode -e instruments; sysctl -n machdep.cpu.brand_string; system_profiler SPDisplaysDataType | head -20
