import cv2,numpy as np,cairo
from title import *
A=cv2.imread('titleA.png').astype(np.float32)
F=place('tt/full_7.png',p)[128:128+1792,128:128+2048].astype(np.float32)
def patch(dst,src,x0,y0,x1,y1,f=24):
    m=np.zeros(dst.shape[:2],np.float32); m[y0:y1,x0:x1]=1; m=cv2.GaussianBlur(cv2.erode(m,np.ones((f,f))),(0,0),f/3)[...,None]; return dst*(1-m)+src*m
g=a.min(2).astype(np.float32); y0,y1,x0,x1=382,410,94,420
bg=cv2.morphologyEx(g,cv2.MORPH_OPEN,np.ones((9,9),np.uint8)); bg=cv2.GaussianBlur(bg,(0,0),4)
t=np.clip((g-bg-25)/(225-bg-25),0,1)[y0:y1,x0:x1]
big=cv2.GaussianBlur(cv2.resize(t,None,fx=16,fy=16,interpolation=cv2.INTER_CUBIC),(0,0),16*.45); big=cv2.resize(np.clip((big-.42)*5+.5,0,1),None,fx=.25,fy=.25,interpolation=cv2.INTER_AREA)
A=patch(A,F,(x0-10)*4,(y0-6)*4,(x1+10)*4,(y1+4)*4)
def over(img,al,x,y,c=(255,255,255)):
    h,w=al.shape; sh=np.pad(al,8); sh=cv2.GaussianBlur(sh,(0,0),4)*.55; r=img[y-8:y+h+8,x-8:x+w+8]; r*=(1-sh[...,None]); r=img[y:y+h,x:x+w]; r[:]=r*(1-al[...,None])+np.array(c,np.float32)*al[...,None]
over(A,big,x0*4,y0*4)
# the small sign behind the title: a circle with an R
cx,cy,R=479*4,220*4,19
A=patch(A,F,cx-44,cy-44,cx+44,cy+44,12); m=np.zeros((80,80),np.float32)
A[cy-30:cy+30,cx-30:cx+30]=cv2.inpaint(np.clip(A[cy-30:cy+30,cx-30:cx+30],0,255).astype(np.uint8),255*np.pad(np.ones((50,50),np.uint8),5),5,cv2.INPAINT_TELEA)
s=cairo.ImageSurface(cairo.FORMAT_A8,80,80); c=cairo.Context(s); c.set_line_width(3.2); c.arc(40,40,R,0,6.2832); c.stroke(); c.select_font_face('DejaVu Sans',0,1); c.set_font_size(25); e=c.text_extents('R'); c.move_to(40-e.width/2-e.x_bearing,40-e.height/2-e.y_bearing); c.show_text('R'); s.flush()
al=np.frombuffer(s.get_data(),np.uint8).reshape(80,s.get_stride())[:,:80].astype(np.float32)/255; over(A,al*.92,cx-40,cy-40,(225,225,225))
cv2.imwrite('title4x.png',np.clip(A,0,255).round().astype(np.uint8))
o=cv2.resize(a,(2048,1792),interpolation=cv2.INTER_CUBIC); n=np.clip(A,0,255).astype(np.uint8)
def crop(x,y,w,h): return np.hstack([o[y:y+h,x:x+w],n[y:y+h,x:x+w]])
cv2.imwrite('z.png',np.vstack([crop(380,1500,1000,160),crop(1400,800,1000-352,300) if 0 else np.hstack([o[780:1080,1540:2040],n[780:1080,1540:2040],o[780:1080,380:880],n[780:1080,380:880]]),crop(0,1692,1000,100)]))
A=patch(A,o.astype(np.float32)*.0+cv2.GaussianBlur(o.astype(np.float32),(0,0),1),460,868,500,900,6) if 0 else A
hsv=A[874:894,464:486]; hsv[...]=np.where((hsv[...,2:]>hsv[...,1:2]*1.7),np.array([120,170,205],np.float32),hsv)
k=np.clip((np.arange(1792)-1770)/10,0,1).astype(np.float32)[:,None,None]; A=A*(1-k)+o*k
cv2.imwrite('title4x.png',np.clip(A,0,255).round().astype(np.uint8))
