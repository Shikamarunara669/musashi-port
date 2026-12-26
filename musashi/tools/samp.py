import re,sys,collections
t=open(sys.argv[1],errors='ignore').read()
cg=t.split('Call graph:')[1].split('Total number in stack')[0]
thr=re.split(r'\n    (?=\d+ Thread_)',cg)
for th in thr:
    ls=th.strip('\n').split('\n'); m=re.match(r'\s*(\d+) (Thread_.*)',ls[0])
    if not m: continue
    tot=int(m[1]); nodes=[]
    for l in ls[1:]:
        k=re.match(r'^([ +!:|]*)(\d+) (.*?)  \(in (.*?)\)',l)
        if k: nodes.append((len(k[1]),int(k[2]),k[3][:80]))
    selfc=collections.Counter()
    for i,(d,c,n) in enumerate(nodes):
        ch=0;j=i+1
        cd=None
        while j<len(nodes) and nodes[j][0]>d:
            if cd is None: cd=nodes[j][0]
            if nodes[j][0]==cd: ch+=nodes[j][1]
            j+=1
        selfc[n]+=c-ch
    idle=sum(v for n,v in selfc.items() if re.search(r'psynch|semaphore_|mach_msg|kevent|workq|select|nanosleep|semwait',n))
    if tot-idle<tot*0.03: continue
    print('==',m[2][:70],'busy %d%%'%(100*(tot-idle)/tot)); 
    for n,v in selfc.most_common(9): print('   %5.1f%% %s'%(100*v/tot,n))
