from data import *
import collections,pickle
# unique contents by name: usa best record (loc 1 else 0), pal per loc
def uniq(k):
    M=collections.defaultdict(lambda: collections.defaultdict(dict))
    for lba,T in A[k]:
        for r in T: M[r[0]][r[8]].setdefault((r[1],r[4]),[]).append((lba,r))
    return M
if __name__=='__main__':
    US=uniq('usa'); PL=uniq('pal'); out={}; c=collections.Counter()
    for n in sorted(PL):
        ls=[l for l in PL[n] if l>=3]
        if not ls or n not in US: 
            if ls: print('no US',n,{l:len(v) for l,v in PL[n].items()})
            continue
        t=next(iter(PL[n][ls[0]]))[1]
        if t in(54,): continue
        c[t]+=1
        ul=1 if 1 in US[n] else 0
        ub={}
        for key,L in US[n][ul].items():
            for lba,r in L:
                b=get('usa',lba,r); ub.setdefault(hashlib.md5(b).hexdigest(),[b,0,(lba,r)])[1]+=1
        pb={}
        for l in PL[n]:
            for key,L in PL[n][l].items():
                for lba,r in L:
                    b=get('pal',lba,r); pb.setdefault(l,{}).setdefault(hashlib.md5(b).hexdigest(),[b,0,(lba,r)])[1]+=1
        out[n]=(t,ul,ub,pb)
    pickle.dump(out,open('tex.pkl','wb')); print(c)
    for n,(t,ul,ub,pb) in out.items():
        en={h for l in(0,1,2) if l in pb for h in pb[l]}
        s=[]
        for h,(b,k,w) in ub.items():
            m=[l for l in(0,1,2) if l in pb and h in pb[l]]
            x=package(b); 
            if m: s.append('exact%s x%d'%(m,k)); continue
            q=[]
            for fn,fd,_,_ in x:
                same=any(fd==g for l in(0,1,2) if l in pb for hb in pb[l].values() for gn,g,_,_ in package(hb[0]) if gn==fn)
                diff={l for l in pb if l>=3 for hb in pb[l].values() for gn,g,_,_ in package(hb[0]) if gn==fn and g!=fd}
                q.append((fn,len(fd),'=' if same else '#',sorted(diff)))
            s.append('x%d %s'%(k,[z for z in q if z[2]=='#' or z[3]][:8]))
        langdiff=[l for l in pb if l>=3 and not set(pb[l])&en]
        print(t,n,'US',ul,s,'PALlangs differing',langdiff)
