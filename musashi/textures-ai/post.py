import sys; sys.path.insert(0,'/home/claude/ai')
from prep import *
def pad(w,h): return max(4,w//PAD),max(4,h//PAD)
C='/home/claude/tex/cache/'
def firm(fl,g):
    # shifts of more than 1.6 source pixels are mismatches between look-alike lines
    x,y=cv2.Sobel(g,cv2.CV_32F,1,0),cv2.Sobel(g,cv2.CV_32F,0,1); out=np.zeros_like(fl); ok=(np.abs(fl).max(2)<6.5).astype(np.float32)
    for k,d in ((0,x),(1,y)):
        w=np.minimum(d*d,3000)*ok+1e-3; num=0; den=.02
        for sg,f in ((14,1),(40,.05),(110,.002)): num=num+f*cv2.GaussianBlur(fl[...,k]*ok*w,(0,0),sg); den=den+f*cv2.GaussianBlur(w,(0,0),sg)
        out[...,k]=num/den
    return cv2.GaussianBlur(out,(0,0),8)
def finish(tid,png,dbg=False):
    i,a=T.load(D+tid+'.tex'); c=P.clean(a); rgb=c[...,:3]; h,w=rgb.shape[:2]; tx,ty=wrapmodes(i,rgb); pw,ph=pad(w,h)
    r=cv2.cvtColor(cv2.imdecode(np.frombuffer(png,np.uint8),1),cv2.COLOR_BGR2RGB)
    r=cv2.resize(r,(4*(w+2*pw),4*(h+2*ph)),interpolation=cv2.INTER_AREA if r.shape[1]>4*(w+2*pw) else cv2.INTER_LANCZOS4)
    p=np.pad(rgb,((0,0),(pw,pw),(0,0)),mode='wrap' if tx else 'reflect'); p=np.pad(p,((ph,ph),(0,0),(0,0)),mode='wrap' if ty else 'reflect').astype(np.float32)
    o=np.clip(cv2.resize(p,(r.shape[1],r.shape[0]),interpolation=cv2.INTER_CUBIC),0,255).astype(np.uint8)
    # 1. everything back to its place: smooth, small shifts only
    g=lambda x: cv2.GaussianBlur(cv2.cvtColor(x,cv2.COLOR_RGB2GRAY),(0,0),2.2)
    dis=cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM); fl=dis.calc(g(o),g(r),None)
    fl=firm(cv2.medianBlur(fl,5),g(o)); drift=float(np.abs(fl).mean()/4); fl=np.clip(fl,-14,14)
    yy,xx=np.mgrid[0:r.shape[0],0:r.shape[1]].astype(np.float32); r=cv2.remap(r,xx+fl[...,0],yy+fl[...,1],cv2.INTER_CUBIC,borderMode=cv2.BORDER_REFLECT)
    # 2. colours of the original
    low=cv2.resize(r.astype(np.float32),(p.shape[1],p.shape[0]),interpolation=cv2.INTER_AREA); df=cv2.GaussianBlur(p-low,(0,0),1.6)
    r=np.clip(r.astype(np.float32)+cv2.resize(df,(r.shape[1],r.shape[0]),interpolation=cv2.INTER_CUBIC),0,255)
    # 3. where the new picture shows something else than the old one, the faithful version stays
    s=lambda x:cv2.GaussianBlur(x,(0,0),1.0)
    low=cv2.resize(r,(p.shape[1],p.shape[0]),interpolation=cv2.INTER_AREA); e=np.abs(s(low)-s(p)).mean(2); mu=cv2.blur(p,(7,7)); con=np.sqrt(np.maximum(cv2.blur(p*p,(7,7))-mu*mu,0)).mean(2)
    bad=cv2.blur(e,(5,5))/(cv2.blur(con,(5,5))+6); m=cv2.GaussianBlur(np.clip((bad-.42)/.2,0,1).astype(np.float32),(0,0),1.5)
    # nothing is painted into areas that are one flat colour
    k9=np.ones((9,9),np.uint8); flat=((cv2.dilate(p,k9)-cv2.erode(p,k9)).max(2)<=2.5).astype(np.float32)
    m=np.maximum(m,cv2.GaussianBlur(cv2.dilate(flat,np.ones((3,3),np.uint8)),(0,0),1))
    # 4. crop, opposite edges run into each other
    X,Y=4*pw,4*ph; k=12
    out=r[Y:Y+4*h,X:X+4*w].copy(); t=1-(np.arange(k)+.5)/k
    if tx: out[:,:k]=out[:,:k]*(1-t[None,:,None])+r[Y:Y+4*h,X+4*w:X+4*w+k]*t[None,:,None]
    if ty:
        z=r[Y+4*h:Y+4*h+k,X:X+4*w].copy()
        if tx: z[:,:k]=z[:,:k]*(1-t[None,:,None])+r[Y+4*h:Y+4*h+k,X+4*w:X+4*w+k]*t[None,:,None]
        out[:k]=out[:k]*(1-t[:,None,None])+z*t[:,None,None]
    old=cv2.cvtColor(cv2.imread(C+tid+'.png',-1),cv2.COLOR_BGRA2RGBA); old=P.tame(i,c,P.detail(i,c,P.dust(c[...,3],old)))
    M=cv2.resize(m[ph:ph+h,pw:pw+w],(4*w,4*h),interpolation=cv2.INTER_LINEAR)[...,None]
    out=out*(1-M)+old[...,:3]*M
    new=np.dstack([np.clip(out,0,255).round().astype(np.uint8),old[...,3]]); new=P.ink(new)
    return new,old,rgb,dict(drift=round(drift,2),kept=round(float(M.mean()),3))
def show(im): # on dark violet
    al=im[...,3:].astype(np.float32)/max(1,im[...,3].max()); return (im[...,:3]*al+np.array([70,0,90])*(1-al)).astype(np.uint8) if im.shape[2]==4 else im
