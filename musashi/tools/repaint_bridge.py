from rp import *
import time
from bs import final
def alpha(n,a,size):
    im=final(n)[3][...,3].astype(np.float32); hi=float(im.max())
    if im.min()==im.max(): return im.max()+np.zeros(size,np.float32),K.KIND
    A=cv2.resize(im,(size[1],size[0]),interpolation=cv2.INTER_CUBIC)
    if K.KIND=='plant' and im.shape!=size: A=K.crisp(A,hi,2.)
    return np.clip(A,0,hi),K.KIND
def go(n,kind,**o):
    h=o.pop('size',None); src=T.load(f'texdump/{n}.tex')[1]; size=h or min(1024,8*max(src.shape[:2]))
    i,a,b=base(n,size); rng=np.random.default_rng(int(n[:8],16)); g=green(wblur(b,2.)); H,W=b.shape[:2]; out=b
    only=np.ones((H,W),np.float32)
    for x0,y0,x1,y1 in o.pop('skip',()): only[int(y0*H):int(y1*H),int(x0*W):int(x1*W)]=0
    if 'bark' in kind: out=paint_bark(b,rng,o.get('grain','v'),o.get('amount',1.),(1-g*o.get('greenkeep',1.))*only,o.get('plate',34))
    if 'wood' in kind: out=paint_wood(b,rng,o.get('grain','v'),o.get('amount',1.),(1-g*o.get('greenkeep',1.))*only,o.get('split',1.))
    if 'ivy' in kind:
        m=np.clip(g*1.3-.15,0,1)*only; out=paint_leaves(out,b,m,rng,o.get('r',(8,21)),o.get('dens',1.),down=o.get('down',.35))
    if 'grass' in kind:
        m=np.clip(cv2.erode(g,np.ones((3,3)))*1.3-.2,0,1)*only; p=paint_grass(out,b,m,rng,o.get('l',(20,46)),o.get('dens',1.))
        k=(not_green(b,g)*only)[...,None]; out=p*(1-k)+out*k if o.get('top',1) else p
    out=keep_mood(out,b)*only[...,None]+b*(1-only[...,None]); A,KD=alpha(n,a,(H,W))
    if n[:8]=='c6ed4d03': # yellow leaves: without their grey rim
        A[int(.17*H):]=cv2.GaussianBlur(cv2.erode(A,cv2.getStructuringElement(cv2.MORPH_ELLIPSE,(17,17))),(0,0),1.2)[int(.17*H):]; A=K.crisp(A,float(A.max()),2.); KD=K.KIND='plant'
    if KD=='plant': out=K.ink(np.dstack([out,A]).round().astype(np.uint8))[...,:3].astype(np.float32)
    im=np.dstack([out,A]).round().clip(0,255).astype(np.uint8); os.makedirs('repaint',exist_ok=True); cv2.imwrite(f'repaint/{n}.png',cv2.cvtColor(im,cv2.COLOR_RGBA2BGRA)); return im
J={
'30853ab14da9f1a1':('ivy bark',{}),'ec5e3c8f7812f9b9':('ivy bark',{}),
'f80876fe951915cb':('bark grass',dict(l=(12,26),plate=26)),'cf2575c789e0c2dd':('bark',{}),
'495f562142c9d333':('wood',dict(grain='h',greenkeep=.4)),'8cb99e03639fc43a':('wood',dict(grain='h',greenkeep=.4)),
'085019a63f3c7de0':('wood',dict(grain='h',greenkeep=.4,amount=.8)),'357c2c8a72852a02':('wood',dict(grain='v',greenkeep=.3)),
'dce1831fbcfa2651':('wood',dict(grain='v',greenkeep=.3,skip=((.5,.5,1,1),))),'6c2e998a50012f5c':('wood',dict(grain='h',amount=.8)),
'af160e711344cc9d':('wood',dict(grain='h',amount=.9)),'578233938e7673b8':('wood',dict(grain='h',amount=1.)),
'a44a8e807d3614ab':('wood grass',dict(grain='c',amount=.7,split=.4,l=(12,26))),
'8dd7a05a136b8107':('grass',{}),'c1752018af196b1b':('grass',dict(l=(14,32))),
'b78bd7ee77e774ce':('ivy',dict(r=(7,15),dens=1.3,down=.5)),
'4e724fb7314fb532':('',{}),'cae80c3666f04089':('',{}),'c6ed4d035af27b72':('',{}),'1d76ced97853f960':('',{}),'fdfff36d2fd87ea0':('',{}),'b032b8593b18ab14':('',{}),
}
if __name__=='__main__':
    want=sys.argv[1:]; cells=[]
    for n,(k,o) in J.items():
        if want and n[:8] not in want: continue
        t=time.time(); im=go(n,k,**dict(o)); old=final(n)[3]; KD=K.KIND
        def sh(x):
            v=x[...,:3].astype(np.float32); 
            if KD: v=np.where(x[...,3:]>36,v,np.array([120,150,230.]))
            v=cv2.resize(v.astype(np.uint8),(int(x.shape[1]*480/max(x.shape[:2])),int(x.shape[0]*480/max(x.shape[:2]))),interpolation=cv2.INTER_AREA if max(x.shape[:2])>480 else cv2.INTER_CUBIC); q=np.zeros((480,480,3),np.uint8); q[:v.shape[0],:v.shape[1]]=v; return q
        c=np.hstack([sh(old),sh(im)]); cv2.putText(c,n[:8],(4,474),0,.5,(255,255,0),1); cells.append(c); print(n[:8],im.shape,'%.0fs'%(time.time()-t),flush=True)
    while len(cells)%2: cells.append(np.zeros_like(cells[0]))
    r=[np.hstack(cells[k:k+2]) for k in range(0,len(cells),2)]
    for p in range(0,len(r),4): cv2.imwrite(f'rp2_{p//4}.png',cv2.cvtColor(np.vstack(r[p:p+4]),cv2.COLOR_RGB2BGR))
