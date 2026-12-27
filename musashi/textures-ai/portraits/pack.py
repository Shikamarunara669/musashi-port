import sys,json,struct,cv2,numpy as np,etcpak
sys.path.insert(0,'/home/claude/tex/tools'); import tex_pack as K
N=json.load(open('names.json')); src=sys.argv[1]
ents=[];sigs=[];blobs=[];off=ns=0
import ids
for n in sorted(N):
    if n in('2129','2130'): continue
    im=cv2.cvtColor(cv2.imread(f'{src}/{n}.png',-1),cv2.COLOR_BGRA2RGBA); im[...,3]=np.round(im[...,3].astype(np.float32)*128/255.).astype(np.uint8)
    w,h,psm,px,p=ids.tim(N[n][2]); amax=max(p[3::4]); data=b''; ms=K.mips(im)
    for m in ms: m=m.copy(); m[...,3]=np.minimum(255,np.round(m[...,3].astype(np.float32)*255/128)).astype(np.uint8); data+=etcpak.compress_bc7(np.ascontiguousarray(m).tobytes(),m.shape[1],m.shape[0],K.BC7)
    for k in N[n][:2]:
        s=ids.name(px,w,h,psm,p)[1]; sigs.append(struct.pack(f'<{w+h}I',*s)); ents.append((int(k,16),off,len(data),512,512,len(ms),1,1,0,ns)); ns+=w+h; blobs.append(data); off+=len(data)
base=16+32*len(ents)+4*ns
with open('faces.pak','wb') as o:
    o.write(struct.pack('<4I',0x4b505854,1,len(ents),ns))
    for e in ents: o.write(struct.pack('<QQIHHBBBBI',e[0],e[1]+base,*e[2:]))
    for s in sigs: o.write(s)
    for b in blobs: o.write(b)
print(len(ents),amax)
