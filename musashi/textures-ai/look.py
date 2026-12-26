import sys,zipfile
from post import *
import prep
R={}
def sheet(zips,ids,out,crop=None,cell=512,geo=None):
    rows=[]
    have={}
    for z in zips:
        z=zipfile.ZipFile(z)
        for n in z.namelist(): have[n[:-4]]=z.read(n)
    for tid,tags in ids:
        cells=[]
        for t in tags:
            png=have.get(tid+t)
            if png is None: continue
            im=cv2.imdecode(np.frombuffer(png,np.uint8),1); H,W=im.shape[:2]
            prep.FORCE=None
            new,old,rgb,info=finish(tid,png); 
            if not cells: cells=[('orig',np.dstack([cv2.resize(rgb,(new.shape[1],new.shape[0]),interpolation=cv2.INTER_CUBIC),new[...,3]])),('now',old)]
            cells.append((t+str(info),new))
        def cut(x):
            x=show(x); h,w=x.shape[:2]
            if crop: s=min(h,w)//crop; y0,x0=(h-s)//2,(w-s)//2; x=x[y0:y0+s,x0:x0+s]
            k=cell/max(x.shape[:2]); x=cv2.resize(x,None,fx=k,fy=k,interpolation=cv2.INTER_AREA if k<1 else cv2.INTER_CUBIC); c=np.zeros((cell+18,cell+4,3),np.uint8); c[18:18+x.shape[0],:x.shape[1]]=x; return c
        row=[]
        for t,x in cells: c=cut(x); cv2.putText(c,tid[:6]+' '+t,(2,13),0,.42,(255,255,0),1); row.append(c)
        rows.append(np.hstack(row))
    m=max(r.shape[1] for r in rows); rows=[np.pad(r,((0,0),(0,m-r.shape[1]),(0,0))) for r in rows]
    cv2.imwrite(out,cv2.cvtColor(np.vstack(rows),cv2.COLOR_RGB2BGR))
