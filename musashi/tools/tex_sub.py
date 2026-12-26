# builds a small pack of the changed textures only: sub.py <out> <part> <parts>
import sys,glob,os,struct,shutil; sys.path.insert(0,'tools')
import cv2,numpy as np,etcpak,tex_tool as T,tex_pack as K
out,part,parts=sys.argv[1],int(sys.argv[2]),int(sys.argv[3])
ids=sorted([os.path.basename(x)[:-4] for x in glob.glob('cache2/*.png')]+[l.split()[1] for l in open('pick.txt') if float(l.split()[0])>.02])[part::parts]
ents=[];sigs=[];blobs=[];off=nsig=0
for n in ids:
    f=f'texdump/{n}.tex'; info,rgba=T.load(f); w,h=info['w'],info['h']; c=K.clean(rgba)
    p=f'cache2/{n}.png'; im=cv2.cvtColor(cv2.imread(p if os.path.exists(p) else f'cache/{n}.png',-1),cv2.COLOR_BGRA2RGBA)
    im=K.ink(K.tame(info,c,K.detail(info,c,K.dust(c[...,3],im)))); a=im[...,3]; lo,hi=int(a.min()),int(a.max())
    mode,val=(2,lo) if lo==hi else (1,0) if hi<=128 else (0,0); data=b''; ms=K.mips(im)
    for m in ms:
        m=m.copy()
        if mode==2: m[...,3]=255
        elif mode==1: m[...,3]=np.minimum(255,np.round(m[...,3].astype(np.float32)*255/128)).astype(np.uint8)
        data+=etcpak.compress_bc7(np.ascontiguousarray(m).tobytes(),m.shape[1],m.shape[0],K.BC7)
    sigs.append(open(f,'rb').read()[-4*(w+h):]); ents.append((int(n,16),off,len(data),im.shape[1],im.shape[0],len(ms),1,mode | (4 if K.KIND == 'plant' else 0),val,nsig)); nsig+=w+h; blobs.append(data); off+=len(data)
base=16+32*len(ents)+4*nsig
with open(out,'wb') as o:
    o.write(struct.pack('<4I',0x4b505854,1,len(ents),nsig))
    for e in ents: o.write(struct.pack('<QQIHHBBBBI',e[0],e[1]+base,*e[2:]))
    for s in sigs: o.write(s)
    for b in blobs: o.write(b)
print(out,len(ents),os.path.getsize(out)>>20,'MB')
