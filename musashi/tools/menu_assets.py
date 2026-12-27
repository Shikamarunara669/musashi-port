#!/usr/bin/env python3
"""The game's own letters and menu pieces for the port's settings menu: menu_assets.py <out folder> <vram dump of a pause menu>
<menu sheet png (b714454e3487579c, 1024x1024)> <icon sheet png (579018cf4727444a, 1024x512)>
Writes font.png + font.txt, sheet.png, icons.png. They come from the user's disc: they go beside the texture pack, never into the repository."""
import sys, os, numpy as np, cv2
BT=[[0,1,4,5,16,17,20,21],[2,3,6,7,18,19,22,23],[8,9,12,13,24,25,28,29],[10,11,14,15,26,27,30,31]]
CT=[0,1,4,5,8,9,12,13,2,3,6,7,10,11,14,15,16,17,20,21,24,25,28,29,18,19,22,23,26,27,30,31,32,33,36,37,40,41,44,45,34,35,38,39,42,43,46,47,48,49,52,53,56,57,60,61,50,51,54,55,58,59,62,63]
def page(v,tbp,high):
    o=np.zeros((128,128),np.uint8)
    for y in range(128):
        for x in range(128):
            w=tbp*64+((y//32)*2+x//64)*2048+BT[(y%32)//8][(x%64)//8]*64+CT[(y%8)*8+x%8]; b=v[w*4+3]; o[y,x]=(b>>4) if high else (b&15)
    return ((o&3)<<2)|(o>>2)          # the main shape is in the low two bits, the finer steps in the high two
out,vram,sheet,icons=sys.argv[1:5]; v=open(vram,'rb').read(); os.makedirs(out,exist_ok=True)
A,B,C=page(v,4608,1),page(v,4608,0),page(v,4864,0)
def cell(c):
    if 0x2D<=c<=0x6C: p,i=A,c-0x2D
    elif 0x6D<=c<=0x7E: p,i=C,c-0x6D
    elif 0x21<=c<=0x2C: p,i=B,c-0x21+0x7F-0x4B
    else: return np.zeros((16,16),np.uint8)
    return p[i//8*16:i//8*16+16,i%8*16:i%8*16+16]
# letter widths of the game (sixteenths of the size), read from its own text; the rest: ink + 1
ADV={' ':7,"'":4,'/':8,'.':5,',':5,'0':11,'1':8,'9':11,'A':13,'B':12,'C':11,'E':10,'G':13,'H':12,'I':4,'K':11,'L':9,'M':14,'O':13,'P':10,'R':11,'S':12,'T':10,'U':11,'W':16,'a':10,'b':10,'c':9,'d':12,'e':10,'f':8,'g':10,'h':9,'i':5,'k':9,'l':4,'m':14,'n':9,'o':10,'p':10,'q':10,'r':7,'s':9,'t':9,'u':9,'v':9,'w':12,'y':9,':':5}
N=8; PAD=8; CELL=16*N+2*PAD; W=12; chars=[chr(c) for c in range(32,127)]; at=np.zeros((((len(chars)+W-1)//W)*CELL,W*CELL),np.uint8); lines=[]
for k,ch in enumerate(chars):
    g=cell(ord(ch)).astype(np.float32); g=np.pad(np.clip(g/max(1,min(12,g.max())),0,1),2)
    big=cv2.resize(g,None,fx=N*4,fy=N*4,interpolation=cv2.INTER_LINEAR); big=cv2.GaussianBlur(big,(0,0),N*4*.55)
    big=np.clip((big-.56)*8+.5,0,1); big=cv2.resize(big,None,fx=.25,fy=.25,interpolation=cv2.INTER_AREA)   # smooth outline, one firm border
    big=big[2*N-PAD:-(2*N-PAD),2*N-PAD:-(2*N-PAD)]; x,y=k%W*CELL,k//W*CELL; at[y:y+CELL,x:x+CELL]=(big*255).round()
    ink=np.where(cell(ord(ch)).max(0)>3)[0]; a=ADV.get(ch,(ink.max()+2) if len(ink) else 7); lines.append(f'{ord(ch)} {x} {y} {CELL} {CELL} {-PAD} {-PAD} {a*N}')
cv2.imwrite(out+'/font.png',np.dstack([np.full_like(at,255)]*3+[at])); open(out+'/font.txt','w').write(f'{16*N}\n'+'\n'.join(lines)+'\n')
for src,name in ((sheet,'sheet.png'),(icons,'icons.png')):
    a=cv2.imread(src,-1)
    if a[...,3].max()<=136: a[...,3]=np.minimum(a[...,3].astype(int)*2,255)   # 128 is opaque on the PS2
    cv2.imwrite(f'{out}/{name}',a)
print('ok',at.shape)
