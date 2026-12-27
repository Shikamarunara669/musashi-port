import cv2,numpy as np,sys,json,refs
from scipy.ndimage import distance_transform_edt as edt
from jobs import BG
Q=1024; OUT=512
def smoothmask(m,u):
    """a smooth outline without the pixel steps; real points (hair tips) stay. u = one game pixel"""
    p=int(6*u); M=np.pad(m.astype(np.float32),p,mode='edge'); s=M.copy()
    for k in range(3): s=np.clip((cv2.GaussianBlur(s,(0,0),.62*u)-.5)*(u*.55)+.5,0,1)
    res=((M>.5)&(s<.5)).astype(np.uint8); d=edt(s<.5); n,l=cv2.connectedComponents(res)
    keep=np.zeros_like(M)
    for i in range(1,n):
        c=l==i
        if d[c].max()>1.35*u: keep[c]=1
    if keep.any():
        t=cv2.GaussianBlur(np.maximum(keep,(s>.5).astype(np.float32)),(0,0),.3*u); s=np.maximum(s,np.clip((t-.5)*3+.5,0,1)*(cv2.dilate(keep,np.ones((int(u)|1,)*2))>0))
    s=cv2.GaussianBlur(s,(0,0),1.); return s[p:-p,p:-p]
def fin(n,pic):
    raw=cv2.imread(f'ME{n}.png',-1); h=raw.shape[0]; u=Q/h; f=pic.astype(np.float32)
    o=cv2.resize(refs.base(n),(Q,Q),interpolation=cv2.INTER_CUBIC); A=raw[...,3]/255.
    if n<2129:
        a0=cv2.resize(A.astype(np.float32),(Q,Q),interpolation=cv2.INTER_CUBIC); bg=np.array(BG,np.float32)
        bgv=np.median(f[a0<.02],0) if (a0<.02).any() else bg
        far=np.abs(f-bgv).max(2); g=((far<75)&(cv2.erode((a0>.5).astype(np.uint8),np.ones((3,3),np.uint8),iterations=int(1.6*u/1))==0)).astype(np.uint8); g[a0<.05]=1
        cn,l=cv2.connectedComponents(g); ids=np.unique(l[(a0<.02)]); m=~np.isin(l,ids[ids>0])
        a=smoothmask(m,u)
        # outline: whatever is left of the grey beside it becomes ink
        d=edt(m); dark=cv2.erode(f.max(2),np.ones((3,3),np.uint8),iterations=int(.9*u)); t=np.clip(1-(d-.55*u)/(.35*u),0,1)*np.clip((120-dark)/50,0,1)
        ink=np.array([14,4,3],np.float32); f=f*(1-t[...,None])+ink*t[...,None]; f[~m]=ink; w=(d>1.5*u).astype(np.float32)
    else: a=np.ones((Q,Q),np.float32); w=(o.min(2)<235).astype(np.float32); wh=np.clip((f.min(2)-228)/18,0,1)*(cv2.GaussianBlur((o.min(2)>246).astype(np.float32),(0,0),u)>.35)
    if n==2000: f=np.where((f.max(2)>45)[...,None],f*0+np.clip((f.max(2)-45)/25,0,1)[...,None]*78+(1-np.clip((f.max(2)-45)/25,0,1))[...,None]*ink,f) if False else f
    # the original's own colours at large scale
    s=5*u; B=lambda x: cv2.GaussianBlur(x,(0,0),s); W=B(w)+1e-3; mean=lambda x: B(x*w[...,None])/W[...,None]
    f=f+(mean(o)-mean(f))*w[...,None]*.85
    if n>=2129: f=f*(1-wh[...,None])+255*wh[...,None]
    im=np.dstack([np.clip(f,0,255),a*255]); im=cv2.resize(im.astype(np.float32),(OUT,OUT),interpolation=cv2.INTER_AREA)
    # a touch of crispness
    b=cv2.GaussianBlur(im[...,:3],(0,0),1.); im[...,:3]=np.clip(im[...,:3]+(im[...,:3]-b)*.35,0,255); return np.clip(im+.5,0,255).astype(np.uint8)
def show(im,bg=(190,150,200)):
    a=im[...,3:]/255.; return (im[...,:3]*a+np.array(bg)*(1-a)).astype(np.uint8)
if __name__=='__main__':
    import os; os.makedirs('out',exist_ok=True); T=[]
    for n in [2000]+list(range(2101,2131)):
        r=fin(n,cv2.imread(f'v3_{n}.png')); cv2.imwrite(f'out/{n}.png',r)
        if n in (2000,2101,2102,2106,2109,2112,2113,2116): T.append(show(r))
    cv2.imwrite('z.png',np.vstack([np.hstack(T[:4]),np.hstack(T[4:])]))
