#!/usr/bin/env python3
"""Adds the accented letters of the European version (m2fontv6.fnt) to the menu font: menu_font_accents.py <menu folder> <m2fontv6.fnt> <SLES_535.21>
The folder's font.png and font.txt (menu_assets.py) get the Latin-1 letters. From the user's disc: never into the repository."""
import sys,re,numpy as np,cv2,struct
from scipy.ndimage import distance_transform_edt as edt
src=open(__file__.replace('menu_font_accents','menu_assets')).read()
exec(re.search(r'SHADE=.*',src).group(0)); exec(src[src.index('S=16; P=2'):src.index('CELL=16*N')])
d,fnt,elf=sys.argv[1:4]; F=open(fnt,'rb').read(); e=open(elf,'rb').read()
key=bytes([8,6,6,11,11,14,12,4,6,7,9,11,5,10,5,8]); w=e.index(key); W0=e[w:w+224]
CELL=16*N+2*PAD; W=12; at=cv2.imread(d+'/font.png',-1)[...,3]; L=[l for l in open(d+'/font.txt').read().split('\n') if l]
L=L[:1]+[l for l in L[1:] if int(l.split()[0])<127]; n0=len(L)-1; at=at[:((n0+W-1)//W)*CELL]
chars=[0xA1,0xAB,0xB0,0xBB,0xBF]+[c for c in range(0xC0,0x100) if c not in(0xD7,0xF7)]; rows=(n0+len(chars)+W-1)//W
at=np.vstack([at,np.zeros((rows*CELL-at.shape[0],W*CELL),np.uint8)])
for i,c in enumerate(chars):
    g=np.frombuffer(F,np.uint8,128,(0x272+c-0x20)*128); g=SHADE[np.stack([g&15,g>>4],1).reshape(16,16)]; g=np.clip(g/max(.4,min(1.,g.max())),0,1)
    k=n0+i; x,y=k%W*CELL,k//W*CELL; q=cv2.resize(trace(g),(CELL,CELL),interpolation=cv2.INTER_AREA)*N/SPREAD+.5; at[y:y+CELL,x:x+CELL]=(np.clip(q,0,1)*255).round()
    L.append(f'{c} {x} {y} {CELL} {CELL} {-PAD} {-PAD} {W0[c-0x20]*N}')
cv2.imwrite(d+'/font.png',np.dstack([np.full_like(at,255)]*3+[at])); open(d+'/font.txt','w').write('\n'.join(L)+'\n'); print('letters',len(L)-1,at.shape)
