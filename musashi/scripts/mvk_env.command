#!/bin/bash
C="$(cd "$(dirname "$0")" && pwd)"
strings /opt/homebrew/lib/libMoltenVK.dylib | grep "^MVK_CONFIG_" | sort -u > "$C/mvk_env.txt"
strings /opt/homebrew/lib/libMoltenVK.dylib | grep -i "dispatchType\|Concurrent" | head -20 >> "$C/mvk_env.txt"
