# pack of finished pictures: sub2.py <folder> <out>
import sys,glob,os,struct; sys.path.insert(0,'tools')
import cv2,numpy as np,etcpak,tex_tool as T,tex_pack as K
ents=[];sigs=[];blobs=[];off=nsig=0; YELLOW=('c6ed4d03',)
for p in sorted(glob.glob(sys.argv[1]+'/*.png')):
    n=os.path.basename(p)[:-4]; f=f'texdump/{n}.tex'; info,rgba=T.load(f); w,h=info['w'],info['h']; K.clean(rgba)
    if n[:8] in YELLOW: K.KIND='plant'
    im=cv2.cvtColor(cv2.imread(p,-1),cv2.COLOR_BGRA2RGBA); a=im[...,3]; lo,hi=int(a.min()),int(a.max()); src=rgba[...,3]
    mode,val=(2,int(src.max())) if src.min()==src.max() else (1,0) if src.max()<=128 else (0,0); data=b''; ms=K.mips(im)
    for m in ms:
        m=m.copy()
        if mode==2: m[...,3]=255
        elif mode==1: m[...,3]=np.minimum(255,np.round(m[...,3].astype(np.float32)*255/128)).astype(np.uint8)
        data+=etcpak.compress_bc7(np.ascontiguousarray(m).tobytes(),m.shape[1],m.shape[0],K.BC7)
    sigs.append(open(f,'rb').read()[-4*(w+h):]); ents.append((int(n,16),off,len(data),im.shape[1],im.shape[0],len(ms),1,mode|(4 if K.KIND=='plant' else 0),val,nsig)); nsig+=w+h; blobs.append(data); off+=len(data)
base=16+32*len(ents)+4*nsig
with open(sys.argv[2],'wb') as o:
    o.write(struct.pack('<4I',0x4b505854,1,len(ents),nsig))
    for e in ents: o.write(struct.pack('<QQIHHBBBBI',e[0],e[1]+base,*e[2:]))
    for s in sigs: o.write(s)
    for b in blobs: o.write(b)
print(len(ents),os.path.getsize(sys.argv[2])>>20,'MB')
