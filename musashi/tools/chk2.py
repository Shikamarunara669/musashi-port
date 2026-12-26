import re,os,glob
D=os.path.expanduser("~/mnt/PS2Recomp/ps2xRuntime/src/dlls/")
for p in sorted(glob.glob(D+"dll_*.cpp")):
    t=open(p).read(); n=os.path.basename(p)[4:-4]
    slots={int(a,16) for a in re.findall(r"\{0x([0-9a-f]+)u, &",t)}
    miss=[]
    for f in re.split(r"\n// Address: ",t)[1:]:
        m=re.match(r"0x([0-9a-f]+) - 0x([0-9a-f]+)",f); a,b=int(m[1],16),int(m[2],16)
        for x,wd in re.findall(r"// 0x([0-9a-f]+): 0x([0-9a-f]+) ",f):
            x,wd=int(x,16),int(wd,16); op=wd>>26
            if op in(1,4,5,6,7,20,21,22,23) or (op in(16,17,18) and (wd>>21)&31==8):
                o=wd&0xffff; o-=0x10000*(o>>15); T=x+4+4*o
                if not a<=T<b and T not in slots: miss.append((hex(x),hex(T)))
        ws=[int(x,16) for x,_ in re.findall(r"// 0x([0-9a-f]+): 0x([0-9a-f]+) ",f)]
        if ws and max(ws)+4<b and 0: pass
    print(n,len(miss),miss[:6])
