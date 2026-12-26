import re,sys,collections
sys.argv,files=[sys.argv[0]],sys.argv[1:]
exec(open(__file__.replace('selfm','incl')).read().split('for fn in sys.argv')[0])
S=collections.Counter();T=0
for fn in files:
    ls=parse(fn);T+=int(re.match(r'\s*(\d+)',ls[0])[1]);N=[]
    for l in ls[1:]:
        k=re.match(r'^([ +!:|]*)(\d+) (.*?)  \(in (.*?)\)',l)
        if k:N.append((len(k[1]),int(k[2]),re.sub(r'\(.*','',k[3])[:70]))
    st=[]
    for d,c,n in N:
        while st and st[-1][0]>=d: st.pop()
        S[n]+=c
        if st:S[st[-1][1]]-=c
        st.append((d,n))
for n,c in S.most_common(45):print('%5.2f %s'%(100*c/T,n))
print('FUN total %.1f'%(100*sum(c for n,c in S.items() if n.startswith('FUN_'))/T))
