import json,ctypes,hashlib,struct
from disc import *
L=ctypes.CDLL('/home/claude/lang/ex.so'); L.expand.restype=ctypes.c_long
D={k:Disc(k) for k in('usa','pal')}
A={k:json.load(open('/home/claude/lang/%s.json'%k)) for k in('usa','pal')}
def get(k,lba,r):
    n,size,idn,par,typ,ns,off,fl,loc=r
    b=D[k].rd((lba+off)*2048,ns*2048)
    if not fl: return b[:size]
    o=ctypes.create_string_buffer(size+64); w=L.expand(b,ctypes.c_long(len(b)),o,ctypes.c_long(size+64))
    if w<size: BAD.append((k,lba,r,w))
    return o.raw[:size]
BAD=[]
def package(raw):
    o=0;E=[];lim=len(raw)
    while o+32<=lim and raw[o]:
        rel,a,b,sz=struct.unpack_from('<4I',raw,o+16)
        if rel+sz>len(raw) or rel<32: break
        lim=min(lim,rel); E.append((raw[o:o+16].split(b'\0')[0].decode('latin1'),raw[rel:rel+sz],a,b)); o+=32
    return E
