from data import *
import collections,pickle
C={}
for k in A:
    M=collections.defaultdict(dict)
    for lba,T in A[k]:
        names={r[0] for r in T if r[8]>0}
        for r in T:
            if r[0] in names and r[4]!=37:
                b=get(k,lba,r); h=hashlib.md5(b).hexdigest()[:10]
                M[(r[0],r[4],r[8])].setdefault(h,[0,b,(lba,r)])[0]+=1
    C[k]=dict(M)
pickle.dump(C,open('c.pkl','wb'))
nm=sorted({(n,t) for k in C for n,t,l in C[k]},key=lambda x:(x[1],x[0]))
for n,t in nm:
    print(t,n,'|US',{l:[(h[:4],v[0],len(v[1])) for h,v in C['usa'].get((n,t,l),{}).items()] for l in(0,1) if (n,t,l) in C['usa']},'|PAL',{l:[(h[:4],v[0],len(v[1])) for h,v in C['pal'].get((n,t,l),{}).items()] for l in range(7) if (n,t,l) in C['pal']})
print(BAD)
