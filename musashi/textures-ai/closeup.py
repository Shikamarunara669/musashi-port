from asm import *
def close(l,out,s=112,cell=560):
    W=[]
    for k,y,x in l:
        t=IDX[k]; a=cv2.cvtColor(cv2.imread(O+t+'.png',-1),cv2.COLOR_BGRA2RGBA); c=src(t); o=np.dstack([cv2.resize(c[...,:3],(a.shape[1],a.shape[0]),interpolation=cv2.INTER_CUBIC),a[...,3]])
        q=[]
        for im in (o,a):
            z=show(im); h,w=z.shape[:2]; n=min(4*s,h,w); Y=int((h-n)*y); X=int((w-n)*x); z=cv2.resize(z[Y:Y+n,X:X+n],(cell,cell),interpolation=cv2.INTER_AREA if n>cell else cv2.INTER_CUBIC); q.append(np.pad(z,((0,6),(0,4),(0,0))))
        W.append(np.hstack(q)); W[-1]=np.pad(W[-1],((0,8),(0,14),(0,0)))
    cv2.imwrite(out,cv2.cvtColor(np.vstack([np.hstack(W[r:r+2]) for r in range(0,len(W),2)]),cv2.COLOR_RGB2BGR))
close([(403,.1,.9),(461,.5,.2),(404,.6,.1),(412,.7,1),(17,0,0),(101,.3,.3),(455,0,.9),(485,.3,.3)],'samples_closeup.png')
f=lambda l,o:contact([IDX[k] for k in l],o,cell=400,n=4)
f([17,9,101,145,8,112,455,488,474,476,485,33],'samples_buildings.png')
