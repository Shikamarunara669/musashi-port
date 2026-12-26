import re,sys,collections
pat=re.compile(sys.argv[1]);files=sys.argv[2:]
exec(open(__file__.replace('callers','incl')).read().split('for fn in sys.argv')[0])
C=collections.defaultdict(collections.Counter);T=0
for fn in files:
    ls=parse(fn);T+=int(re.match(r'\s*(\d+)',ls[0])[1]);st=[]
    for l in ls[1:]:
        k=re.match(r'^([ +!:|]*)(\d+) (.*?)  \(in (.*?)\)',l)
        if not k: continue
        d,c,n=len(k[1]),int(k[2]),re.sub(r'\(.*','',k[3])[:60]
        while st and st[-1][0]>=d: st.pop()
        if pat.search(n) and not any(pat.search(s[1]) for s in st): C[n][' < '.join(s[1][:44] for s in st[::-1][:6])]+=c
        st.append((d,n))
for n,cc in sorted(C.items(),key=lambda x:-sum(x[1].values())):
    print('--%5.2f %s'%(100*sum(cc.values())/T,n))
    for k,c in cc.most_common(3): print('     %5.2f %s'%(100*c/T,k))
