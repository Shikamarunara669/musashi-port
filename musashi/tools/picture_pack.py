#!/usr/bin/env python3
"""Pictures of our own for the sprite hook: picture_pack.py <out pictures.pak> <id>=<png>[:opaque] ...   (ids 1 .. 31; textures/menu/pictures.pak)"""
import sys, struct, os, cv2, numpy as np, etcpak
P=etcpak.BC7CompressBlockParams(); P.init_linear_weights()
ents=[]; blobs=[]; off=0
for a in sys.argv[2:]:
    i,p=a.split('=',1); opaque=p.endswith(':opaque'); p=p[:-7] if opaque else p
    im=cv2.imread(p,-1); im=np.dstack([im,np.full(im.shape[:2],255,np.uint8)]) if im.shape[2]==3 else im
    im=im[...,[2,1,0,3]].astype(np.float32); im[...,:3]*=im[...,3:]/255; ms=[im]   # smaller levels from premultiplied colors
    while min(ms[-1].shape[:2])>4 and len(ms)<9: h,w=ms[-1].shape[:2]; ms.append(cv2.resize(ms[-1],(w//2,h//2),interpolation=cv2.INTER_AREA))
    data=b''
    for m in ms:
        m=m.copy(); al=m[...,3:]; m[...,:3]=np.where(al>0,m[...,:3]*255/np.maximum(al,1e-3),0); m=np.clip(m+.5,0,255).astype(np.uint8)
        h,w=m.shape[:2]; m=np.pad(m,((0,-h%4),(0,-w%4),(0,0)),mode='edge'); data+=etcpak.compress_bc7(np.ascontiguousarray(m).tobytes(),m.shape[1],m.shape[0],P)
    ents.append((int(i),off,len(data),im.shape[1],im.shape[0],len(ms),1,2 if opaque else 1,128 if opaque else 0,0)); blobs.append(data); off+=len(data)
base=16+32*len(ents)
with open(sys.argv[1],'wb') as o:
    o.write(struct.pack('<4I',0x4b505854,1,len(ents),0))
    for e in ents: o.write(struct.pack('<QQIHHBBBBI',e[0],e[1]+base,*e[2:]))
    for b in blobs: o.write(b)
print(len(ents),'pictures',os.path.getsize(sys.argv[1])>>10,'KB')
