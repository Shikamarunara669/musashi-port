import struct,zipfile,numpy as np
M=(1<<64)-1
Z=zipfile.ZipFile('/mnt/user-data/uploads/Musashi Windows/textures-ai/faces/faces.zip')
tab=[];x=0x9E3779B9
for _ in range(256):
    x^=(x<<13)&0xffffffff; x^=x>>17; x^=(x<<5)&0xffffffff; tab.append(x)
def palhash(b):
    v=struct.unpack(f'<{len(b)//8}Q',b); h=0x9E3779B97F4A7C15^len(v)
    for q in v: h^=q; h=h*0xFF51AFD7ED558CCD&M; h^=h>>32
    return h or 1
def hbytes(b):
    d=struct.unpack(f'<{len(b)//8}Q',b); K=0x9FB21C651E98DF25; h=[0x9E3779B97F4A7C15^len(d),0xC2B2AE3D27D4EB4F,0x165667B19E3779F9,0x27D4EB2F165667C5]; i=0
    while i+4<=len(d):
        for k in range(4): h[k]=(h[k]^d[i+k])*K&M; h[k]^=h[k]>>29
        i+=4
    while i<len(d): h[0]=(h[0]^d[i])*K&M; h[0]^=h[0]>>29; i+=1
    r=0
    for v in h: r=(r^v)*0xFF51AFD7ED558CCD&M; r^=r>>32
    return r or 1
def blockid(sl,n=1):
    h=0x27D4EB2F165667C5
    for i in range(n): h=(h^sl)*0x9FB21C651E98DF25&M; h=(h^(h>>31)^i)*0xFF51AFD7ED558CCD&M; h^=h>>32
    return h or 1
def palids(pal):
    out={'kept':palhash(pal),'block':blockid(hbytes(pal))}
    for w,h in((8,2),(16,1),(16,16)): out[f'up{w}']=blockid(hbytes(pal)^((w<<24|h)*0x9E3779B97F4A7C15&M),4 if h==16 else 1)
    return out
def spread(v): v=(v+0x9E3779B97F4A7C15)*0xBF58476D1CE4E5B9&M; v=(v^(v>>29))*0x94D049BB133111EB&M; return v^(v>>32)
def name(px,w,h,psm,pal,pid=None):
    a=np.frombuffer(px,np.uint8); i=(np.stack([a&15,a>>4],1).reshape(h,w) if psm==20 else a.reshape(h,w)); v=np.array(tab,np.uint64)[i]
    R=[int(q)&0xffffffff for q in v.sum(1)]; C=[int(q)&0xffffffff for q in v.sum(0)]
    H=0xcbf29ce484222325
    def u32(q):
        nonlocal H; H=(H*0x100000001b3&M)^q
    for q in (sum(map(spread,R))&M,sum(map(spread,C))&M,pid or palhash(pal)): u32(q&0xffffffff);u32(q>>32)
    u32(psm);u32(w<<16|h); return '%016x'%H,R+C
def tim(n):
    d=Z.read(n); tot,cl,im=struct.unpack_from('<3I',d,16); hs,=struct.unpack_from('<H',d,28); w,h=struct.unpack_from('<HH',d,36); f=d[35]
    px=d[16+hs:16+hs+im]; p=np.frombuffer(d,np.uint8,cl,16+hs+im).reshape(-1,4).copy(); p[:,3]=(p[:,3].astype(int)+1)>>1; return w,h,(20 if f==4 else 19),px,p.tobytes()
def all():
    out={}
    for n in sorted(Z.namelist()):
        w,h,psm,px,p=tim(n); k,s=name(px,w,h,psm,p); out[n[:6]+('' if n[:6]!='ME2000' else n[10:14])]=(k,w,h)
        tw=128 if w>64 else 64
        open(f'texdump/{k}.tex','wb').write(struct.pack('<16I',1480938545,psm,w,h,tw,tw,1,0,1,1,0,0,len(px),len(p),1,8388736)+px+p+struct.pack(f'<{w+h}I',*s))
    return out
if __name__=='__main__':
    for a,b in all().items(): print(a,b)
