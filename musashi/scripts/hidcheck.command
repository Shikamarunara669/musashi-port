#!/bin/bash
C="$HOME/Musashi Port/console"
{ system_profiler SPBluetoothDataType 2>/dev/null | grep -vE "Address|Serial|Firmware|Vendor ID|Product ID|Chipset|Transport|Discoverable|Supported services" ; ioreg -r -c IOHIDDevice -l 2>/dev/null | grep -E '"Product" =' | sort | uniq -c; } > "$C/hidcheck.txt" 2>&1
