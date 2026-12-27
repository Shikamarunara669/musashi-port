import struct,glob
# usa.iso and pal.iso lie in this folder
class Disc:
    N=1<<40
    def __init__(s,k): s.f=[open(x,'rb') for x in sorted([k+'.iso'])]
    def rd(s,off,n):
        o=b''
        while n>0:
            i,r=divmod(off,s.N)
            if i>=len(s.f): break
            s.f[i].seek(r); b=s.f[i].read(min(n,s.N-r))
            if not b: break
            o+=b; off+=len(b); n-=len(b)
        return o
    def files(s,lba=None,size=None,pre=''):
        if lba is None:
            p=s.rd(16*2048,2048); lba,=struct.unpack_from('<I',p,158); size,=struct.unpack_from('<I',p,166)
        d=s.rd(lba*2048,size); i=0
        while i<len(d):
            n=d[i]
            if n==0: i=(i//2048+1)*2048; continue
            l,=struct.unpack_from('<I',d,i+2); z,=struct.unpack_from('<I',d,i+10); nm=d[i+33:i+33+d[i+32]]
            if nm not in(b'\0',b'\1'):
                nm=nm.decode(); 
                if d[i+25]&2: yield from s.files(l,z,pre+nm+'/')
                else: yield pre+nm,l,z
            i+=n
