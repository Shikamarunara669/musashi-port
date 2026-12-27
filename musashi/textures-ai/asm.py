# finishes every returned picture that is not done yet: asm.py  -> done/<id>.png
import glob,os,json; from look import *; from concurrent.futures import ProcessPoolExecutor
UP='/mnt/user-data/uploads/Musashi Windows/textures-ai/results/'; O='/home/claude/ai/done/'; os.makedirs(O,exist_ok=True)
par=json.load(open('parents.json'))
# every texture in REJECT or SOFT is also listed with its reason in failed.json: these are painted again, each with a prompt of its own
REJECT={IDX[k] for k in (2,3,4,578,1296,1326,62,375,169,304,372,551,571,1199,869,769,904,909,910,972,971,682,1023,1034,1035,1026,1042,1045,1057,1235,1246)}
SOFT={IDX[k]:.45 for k in (121,142,561,883,937,995)}  # plain surfaces: only half of the new detail
def src(t): i,a=T.load(D+t+'.tex'); return P.clean(a)
def one(job):
    z,t=job; png=zipfile.ZipFile(z).read(t+'.png'); new,old,rgb,info=finish(t,png)
    cv2.imwrite(O+t+'.raw.png',cv2.cvtColor(new,cv2.COLOR_RGBA2BGRA)); return t,info
def same(t):  # parts identical to an earlier texture take its new picture: blinking faces, variants
    q=par[t][0]; f=O+q+'.png'
    if not os.path.exists(f): return None
    a,b=src(t)[...,:3].astype(int),src(q)[...,:3].astype(int); eq=(np.abs(a-b).max(2)<=2).astype(np.uint8)
    eq=cv2.erode(cv2.morphologyEx(eq,cv2.MORPH_OPEN,np.ones((5,5),np.uint8)),np.ones((3,3),np.uint8),borderValue=1).astype(np.float32)
    m=cv2.GaussianBlur(cv2.resize(eq,None,fx=4,fy=4,interpolation=cv2.INTER_LINEAR),(0,0),2)[...,None]
    g=O+t+'.raw.png'; 
    n=cv2.imread(g if os.path.exists(g) else C+t+'.png',-1); p=cv2.imread(f,-1).astype(np.float32)
    n[...,:3]=(n[...,:3]*(1-m)+p[...,:3]*m).round(); return n
if __name__=='__main__':
    log=json.load(open('done.json')) if os.path.exists('done.json') else {}
    jobs=[]
    for z in sorted(glob.glob(UP+'[abc][0-9][0-9]_*.zip')):
        for n in zipfile.ZipFile(z).namelist():
            t=n[:-4]
            if t not in log or z[-10]=='c': jobs.append((z,t))
    cv2.setNumThreads(1)
    with ProcessPoolExecutor(2) as ex:
        for t,i in ex.map(one,jobs): log[t]=i
    json.dump(log,open('done.json','w'))
    for t in IDX:
        if t in REJECT: continue
        r=O+t+'.raw.png'; twin=t in par and par[t][1]>=.97
        if not os.path.exists(r) and not twin: continue
        im=same(t) if t in par else None
        if im is None:
            if not os.path.exists(r): continue
            im=cv2.imread(r,-1)
        if t in SOFT:
            i,a=T.load(D+t+'.tex'); c=P.clean(a); o=cv2.cvtColor(cv2.imread(C+t+'.png',-1),cv2.COLOR_BGRA2RGBA); o=P.tame(i,c,P.detail(i,c,P.dust(c[...,3],o)))
            im[...,:3]=(im[...,:3]*SOFT[t]+cv2.cvtColor(o[...,:3],cv2.COLOR_RGB2BGR)*(1-SOFT[t])).round()
        cv2.imwrite(O+t+'.png',im)
    for t in REJECT:
        if os.path.exists(O+t+'.png'): os.remove(O+t+'.png')
    print(len(jobs),'new;',len(log),'total')
def contact(ids,out,cell=300,n=6):
    W=[]
    for t in ids:
        a=cv2.cvtColor(cv2.imread(O+t+'.png',-1),cv2.COLOR_BGRA2RGBA); c=src(t); o=np.dstack([cv2.resize(c[...,:3],(a.shape[1],a.shape[0]),interpolation=cv2.INTER_CUBIC),a[...,3]])
        q=[]
        for x in (o,a):
            x=show(x); k=cell/max(x.shape[:2]); x=cv2.resize(x,None,fx=k,fy=k,interpolation=cv2.INTER_AREA if k<1 else cv2.INTER_LINEAR); y=np.zeros((cell+14,cell+2,3),np.uint8); y[14:14+x.shape[0],:x.shape[1]]=x; q.append(y)
        cv2.putText(q[0],f'{IDX.index(t)} {t[:8]}',(0,11),0,.4,(255,255,0),1); W.append(np.hstack(q))
    while len(W)%(n//2): W.append(np.zeros_like(W[0]))
    cv2.imwrite(out,cv2.cvtColor(np.vstack([np.hstack(W[r:r+n//2]) for r in range(0,len(W),n//2)]),cv2.COLOR_RGB2BGR))
