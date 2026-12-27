import sys,re,struct,json
from disc import *
NAME=re.compile(rb'[\x20-\x7e]{1,16}\0*$')
def scan(k):
    d=Disc(k); tot=(7*402653184+284098560) if k=='pal' else (4*402653184+219283456)
    out=[]; B=64<<20
    seen=0
    for s in range(0,tot,B):
        b=d.rd(s,B)
        for q in range(0,len(b)-48,2048):
            if not(33<=b[q]<127): continue
            if not NAME.match(b[q:q+16]): continue
            sz,idn,par,typ,ns,off,fl,z=struct.unpack_from('<8I',b,q+16)
            if z>15 or fl>1 or typ>0x100 or not ns or ns>200000 or off>400000: continue
            t=b[q:q+0x10000] if q+0x10000<=len(b) else d.rd(s+q,0x10000)
            i=0;L=[]
            while i+48<=len(t):
                n=t[i:i+16]
                if n[0]==0 or not NAME.match(n): break
                r=struct.unpack_from('<8I',t,i+16)
                if r[7]>15 or r[3]>0x100: break
                L.append((n.rstrip(b'\0').decode(),)+r); i+=48
            out.append(((s+q)//2048,L))
    json.dump(out,open(k+'.json','w'))
    print(k,len(out),sum(len(l) for _,l in out))
for k in('usa','pal'): scan(k)
