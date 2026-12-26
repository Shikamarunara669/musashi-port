import re,sys,collections
fn,key=sys.argv[1],sys.argv[2]; t=open(fn,errors='ignore').read(); cg=t.split('Call graph:')[1].split('Total number in stack')[0]
for th in re.split(r'\n    (?=\d+ Thread_)',cg):
    if key not in th: continue
    ls=th.strip('\n').split('\n'); tot=int(re.match(r'\s*(\d+)',ls[0])[1]); st=[];inc=collections.Counter();self_=collections.Counter();wait=collections.Counter()
    for l in ls[1:]:
        k=re.match(r'^([ +!:|]*)(\d+) (.*?)  \(in (.*?)\)',l)
        if not k: continue
        d,c,n=len(k[1]),int(k[2]),re.sub(r'(?<=\w)\(.*','',k[3])[:90] or k[3][:90]
        while st and st[-1][0]>=d: st.pop()
        if n not in [s[1] for s in st]: inc[n]+=c
        if n=='__psynch_cvwait': wait[' < '.join(s[1][:50] for s in st[::-1] if 'std::' not in s[1] and '_pthread' not in s[1])[:330]]+=c
        st.append((d,n))
    print('=====',ls[0][:80])
    for n,c in inc.most_common(70):
        if c>tot*.02: print('%5.1f %s'%(100*c/tot,n))
    for w,c in wait.most_common(4): print('  WAIT %5.1f %s'%(100*c/tot,w))
