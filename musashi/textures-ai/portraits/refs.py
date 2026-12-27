import cv2,numpy as np,sys
from jobs import dedither,BG
import esr
def base(n):
    im=cv2.imread(f'ME{n}.png',-1); a=im[...,3:]/255.; c=im[...,:3]*a+np.array(BG)*(1-a) if n<2129 else im[...,:3].astype(float)
    return dedither(dedither(c)).astype(np.float32)
def pad(c,p): return np.pad(c,((p,p),(p,p),(0,0)),mode='edge')
def v1(c): return esr.up(pad(c,8))[32:-32,32:-32]
def v2(c): # steps smoothed first: up 4x, rounded off, back to 1.0x size, then the upscaler
    h=c.shape[0]; b=cv2.resize(pad(c,8),None,fx=4,fy=4,interpolation=cv2.INTER_CUBIC); b=cv2.GaussianBlur(b,(0,0),3.4); return esr.up(cv2.resize(b,None,fx=.25,fy=.25,interpolation=cv2.INTER_AREA))[32:-32,32:-32]
def v3(c): # twice: 4x, down to 2x smoothed, 4x again
    a=esr.up(pad(c,8)); a=cv2.GaussianBlur(a,(0,0),2.2); a=cv2.resize(a,None,fx=.375,fy=.375,interpolation=cv2.INTER_AREA); o=esr.up(a); m=o.shape[0]*8//112; return o[m:-m,m:-m]
if __name__=='__main__':
    R=[]
    for n in (2101,2103,2105,2109):
        c=base(n); R.append(np.hstack([cv2.resize(x,(500,500),interpolation=cv2.INTER_AREA if x.shape[0]>500 else cv2.INTER_CUBIC) for x in(v1(c),v2(c),v3(c))]))
    cv2.imwrite('z.png',np.vstack([np.hstack(R[:2]),np.hstack(R[2:])]))
