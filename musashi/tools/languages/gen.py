"""Where the texts and pictures of the European disc (SLES-53521) belong on the American one (SLUS-20983): writes
musashi_languages.inl, a table of positions and numbers only. Needs both images (disc.py, scan.py, cmp2.py, tex.py before)."""
import sys,pickle
from data import *
from ctd import ctd
import difflib,collections
C=pickle.load(open('c.pkl','rb')); O=pickle.load(open('tex.pkl','rb'))
Z=(0,0,0,0)
def src(lba,r): return (lba+r[6],r[5],r[1],r[7])
def good(k,lba,r):
    n=len(BAD); b=get(k,lba,r); return b if len(BAD)==n else None
pal=collections.defaultdict(list)      # subfile -> [(archive name, {lang:(src,index,ctd)})]
arch=collections.defaultdict(dict)
for (n,t,l),v in C['pal'].items():
    if t==54:
        for h,(c,b,w) in v.items(): arch[n].setdefault(l,[]).append((c,b,w))
for n,L in arch.items():
    if not all(l in L for l in range(1,7)): continue
    # variants of an archive differ between copies in little things: the one with most copies
    for vi in range(1):
        S={l:sorted(L[l],key=lambda x:-x[0])[0] for l in range(1,7)}
        P={l:package(S[l][1]) for l in S}
        for i,(fn,fd,_,_) in enumerate(P[1]):
            if all(i<len(P[l]) and P[l][i][0]==fn for l in P) : pal[fn].append((n,{l:(src(*S[l][2]),i,ctd(P[l][i][1])) for l in P}))
items=[];recs=[];subs=[];runs=[];log=[]
def mapping(f,a,b):
    M={}
    if f=='ct10020.ctd': return {i:i for i in range(len(a))}
    for i,j,n in difflib.SequenceMatcher(None,a,b,False).get_matching_blocks():
        for k in range(n): M[i+k]=j+k
    free=set(range(len(b)))-set(M.values())
    for i in range(len(a)):
        if i in M: continue
        c=sorted(((difflib.SequenceMatcher(None,a[i],b[j],False).ratio(),-abs(i-j),j) for j in free),reverse=True)
        if c and c[0][0]>.6: M[i]=c[0][2]; free.discard(c[0][2])
    for i in range(len(a)):
        if i not in M:
            p=M[i-1] if i-1 in M else (-1 if i==0 else None)
            if p is not None and p+1 in free and f!='ct00000.ctd': M[i]=p+1; free.discard(p+1)
    return M
byhash=collections.defaultdict(list)
for lba,T in A['usa']:
    for i,r in enumerate(T):
        if (r[4]==54 and r[8]==1) or r[0] in O:
            if r[0] in O and r[8]!=O[r[0]][1]: continue
            b=good('usa',lba,r)
            if b: byhash[r[0],r[4],hashlib.md5(b).hexdigest()].append((lba,i,r,b))
stat=collections.Counter()
for (n,t,h),L in sorted(byhash.items()):
    lba,_,r,b=L[0]; it=None
    if t==54:
        ss=[]
        for i,(fn,fd,_,_) in enumerate(package(b)):
            a=ctd(fd); best=None
            for an,P in pal.get(fn,[]):
                if len({len(P[l][2]['s']) for l in range(2,7)})!=1: continue
                e=P[1][2]['s'] if len(P[1][2]['s'])==len(P[2][2]['s']) else P[2][2]['s']
                if fn=='ct10020.ctd': e=P[1][2]['s']
                M=mapping(fn,a['s'],e); q=len(M)
                if best is None or q>best[0]: best=(q,M,P,an)
            if not best or best[0]<len(a['s'])*.5: log.append(('english stays',n,fn,len(a['s']),best and best[0])); continue
            q,M,P,an=best; miss=[k for k in range(len(a['s'])) if k not in M]
            if miss: log.append(('lines stay',n,fn,miss))
            R=[]
            for k in sorted(M):
                if R and R[-1][0]+R[-1][2]==k and R[-1][1]+R[-1][2]==M[k]: R[-1][2]+=1
                else: R.append([k,M[k],1])
            ss.append((i,[P[l][0] for l in range(1,7)],P[1][1],len(runs),len(R))); runs+=R; stat['strings']+=len(M)
        if ss: it=(n,0,src(lba,r),[Z]*6,len(subs),len(ss)); subs+=ss
    elif n=='SY5000.RTM':
        # the loading animation: 16 colours in America, 256 in Europe
        pb=O[n][3]; it=(n,2,src(lba,r),[Z,Z]+[src(*next(iter(pb[l].values()))[2]) for l in range(3,7)],0,0)
    elif t in(12,51) and n not in("ME5009.RTM","SY4900.RTM"):
        ub,pb=O[n][2],O[n][3]; en=[l for l in(1,2,0) if l in pb and h in pb[l]]
        best={}
        for l in range(3,7):
            for hh,(bb,c,w) in sorted(pb.get(l,{}).items(),key=lambda x:-x[1][1]):
                if good('pal',*w) and len(bb)==len(b): best[l]=src(*w); break
        x=package(b); same=True; kind=1
        if not en:
            pen=package(next(iter(pb[1].values()))[0]) if 1 in pb else []
            if n!='MP60017.RTM': log.append(('picture differs',n)); continue
            kind=2
        if t==12 and not all([len(q[1]) for q in package(get('pal',best[l][0],(0,best[l][2],0,0,0,best[l][1],0,best[l][3],0)))]==[len(q[1]) for q in x] for l in best): log.append(('other sizes',n)); continue
        if best: it=(n,kind,src(lba,r),[Z,Z]+[best.get(l,Z) for l in range(3,7)],0,0)
    elif n=='SY0001.VTM' and r[8]==1:
        w=next(iter(C['pal'][('SY0001.VTM',15,2)].values()))[2]; it=(n,3,src(lba,r),[src(*w)]*6,0,0)
    if not it: continue
    stat[t]+=1; k=len(items); items.append(it)
    for lba,i,r,_ in L: recs.append((lba,i,k))
recs.sort()
for x in log: print(x)
print(stat,len(items),'files',len(recs),'places',len(runs),'runs')
s=lambda q:'{%du,%du,%du,%du}'%q
o=['// Where the texts and pictures of the European disc (SLES-53521) belong on the American one (SLUS-20983). Positions and','// numbers only, nothing of the game itself. Written by musashi/tools/languages/gen.py: do not edit.']
o.append('static const LangRun kLangRuns[] = {'); o+=['    '+' '.join('{%d,%d,%d},'%tuple(q) for q in runs[i:i+12]) for i in range(0,len(runs),12)]; o.append('};')
o.append('static const LangText kLangTexts[] = {'); o+=['    {%d, %d, %d, %d, {%s}},'%(i,pi,a,b,', '.join(map(s,P))) for i,P,pi,a,b in subs]; o.append('};')
o.append('static const LangItem kLangItems[] = {'); o+=['    {"%s", %d, %s, {%s}, %d, %d},'%(n,k,s(u),', '.join(map(s,P)),a,b) for n,k,u,P,a,b in items]; o.append('};')
o.append('static const LangPlace kLangPlaces[] = {'); o+=['    '+' '.join('{%du,%d,%d},'%q for q in recs[i:i+8]) for i in range(0,len(recs),8)]; o.append('};')
open('musashi_languages.inl','w').write('\n'.join(o)+'\n')
