import re,sys,collections
def parse(fn):
    t=open(fn,errors='ignore').read(); cg=t.split('Call graph:')[1].split('Total number in stack')[0]
    for th in re.split(r'\n    (?=\d+ Thread_)',cg):
        if 'GameThread' in th[:120]: return th.split('\n')
for fn in sys.argv[1:]:
    ls=parse(fn); tot=int(re.match(r'\s*(\d+)',ls[0])[1]); st=[]; inc=collections.Counter(); callers=collections.defaultdict(collections.Counter)
    nodes=[]
    for l in ls[1:]:
        k=re.match(r'^([ +!:|]*)(\d+) (.*?)  \(in (.*?)\)',l)
        if k: nodes.append((len(k[1]),int(k[2]),re.sub(r'\(.*','',k[3])[:70]))
    for d,c,n in nodes:
        while st and st[-1][0]>=d: st.pop()
        if n not in [s[1] for s in st]: inc[n]+=c
        if n in('mach_continuous_time','__psynch_cvwait','mach_absolute_time','__open_nocancel','pthread_mutex_lock'):
            callers[n][' < '.join(s[1][:38] for s in st[::-1] if not s[1].startswith('std::') and 'pthread' not in s[1])[:150]]+=c
        st.append((d,n))
    print('=====',fn[-10:],tot)
    for n,c in inc.most_common(75):
        if c>tot*.02 : print('%5.1f %s'%(100*c/tot,n))
    for n,cc in callers.items():
        print('--',n)
        for k,c in cc.most_common(4): print('   %5.1f %s'%(100*c/tot,k))
