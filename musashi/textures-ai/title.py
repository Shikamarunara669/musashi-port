import cv2,numpy as np
from post import firm
a=cv2.imread('title.png'); p=cv2.copyMakeBorder(a,32,32,32,32,cv2.BORDER_REFLECT).astype(np.float32)
def place(png,src):  # painted part -> 4x, back in place, colours of the original
    h,w=src.shape[:2]; r=cv2.resize(cv2.imread(png),(4*w,4*h),interpolation=cv2.INTER_LANCZOS4)
    o=np.clip(cv2.resize(src,(4*w,4*h),interpolation=cv2.INTER_CUBIC),0,255).astype(np.uint8)
    g=lambda x: cv2.GaussianBlur(cv2.cvtColor(x,cv2.COLOR_BGR2GRAY),(0,0),2.2)
    fl=cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM).calc(g(o),g(r),None); fl=np.clip(firm(cv2.medianBlur(fl,5),g(o)),-14,14)
    yy,xx=np.mgrid[0:4*h,0:4*w].astype(np.float32); r=cv2.remap(r,xx+fl[...,0],yy+fl[...,1],cv2.INTER_CUBIC,borderMode=cv2.BORDER_REFLECT).astype(np.float32)
    low=cv2.resize(r,(w,h),interpolation=cv2.INTER_AREA); df=cv2.GaussianBlur(src-low,(0,0),7)
    print(png,'drift',np.abs(fl).mean()/4); return np.clip(r+cv2.resize(df,(4*w,4*h),interpolation=cv2.INTER_CUBIC),0,255)
def whole(seed):
    H,W=p.shape[:2]; acc=np.zeros((4*H,4*W,3),np.float32); wt=np.zeros((4*H,4*W,1),np.float32)
    for j,y in enumerate((0,224)):
        for i,x in enumerate((0,256)):
            r=place(f'tt/t{j}{i}_{seed[j*2+i]}.png',p[y:y+288,x:x+320])
            ramp=lambda n,lo,hi:(np.minimum(np.clip((np.arange(n)-(20 if lo else -1e6))/(4*64-40),0,1),np.clip((n-1-np.arange(n)-(20 if hi else -1e6))/(4*64-40),0,1)) if (lo or hi) else np.ones(n))
            wy,wx=ramp(1152,j==1,j==0),ramp(1280,i==1,i==0); m=(wy[:,None]*wx[None,:])[...,None].astype(np.float32)+1e-6
            acc[4*y:4*y+1152,4*x:4*x+1280]+=r*m; wt[4*y:4*y+1152,4*x:4*x+1280]+=m
    return (acc/wt)[128:128+1792,128:128+2048]
if __name__=='__main__':
    for n,s in (('A',(7,7,7,7)),('B',(21,21,21,21))): cv2.imwrite(f'title{n}.png',whole(s))
    A,B=cv2.imread('titleA.png'),cv2.imread('titleB.png'); cv2.imwrite('z.png',np.hstack([cv2.resize(x,(1024,896),interpolation=cv2.INTER_AREA) for x in (A,B)]))
