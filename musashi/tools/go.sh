#!/bin/bash
# go.sh <seconds> <line>... : append pad lines, wait, sheet of 4 evenly spaced shots -> bot/sheet.jpg
B="$HOME/mnt/YOU/Musashi Port/console/bot"; w=$1; shift
a=$(cut -d' ' -f1 "$B/snap/latest"); for l in "$@"; do echo "$l"; done >> "$B/pad.txt"; sleep $w
b=$(cut -d' ' -f1 "$B/snap/latest")
python3 - "$B" $a $b <<'P'
import sys
from PIL import Image,ImageDraw
B,a,b=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); n=4
im=Image.new('RGB',(1280,960))
for i in range(n):
    k=round(a+(b-a)*(i+1)/n)
    try: s=Image.open('%s/snap/live_%03d.png'%(B,k%300)).convert('RGB').resize((640,480))
    except Exception as e: print(e); continue
    ImageDraw.Draw(s).text((300,5),'#%d'%k,fill=(255,255,0)); im.paste(s,((i%2)*640,(i//2)*480))
im.save(B+'/sheet.jpg',quality=80); print(a,b)
P
grep -E "gsbadtag|gstrap\]|gsdesync|watchdog|Error|exhausted|wanted to skip" "$B/run.log" | tail -3
grep "\[perf\]" "$B/run.log" | grep -oE "guest_vps=[0-9.]+" | tail -4 | tr '\n' ' '
