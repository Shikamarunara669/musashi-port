from asm import *; import struct, texture2ddecoder as X
f=open('/home/claude/tex/bridge.pak','rb'); _,_,n,_=struct.unpack('<4I',f.read(16)); E=[struct.unpack('<QQIHHBBBBI',f.read(32)) for _ in range(n)]; W=[]
for e in E:
    t='%016x'%e[0]; f.seek(e[1]); b=X.decode_bc7(f.read(e[3]*e[4]),e[3],e[4]); b=cv2.cvtColor(np.frombuffer(b,np.uint8).reshape(e[4],e[3],4),cv2.COLOR_BGRA2RGBA)
    c=src(t); p=O+t+'.png'; new=cv2.cvtColor(cv2.imread(p if os.path.exists(p) else O+t+'.raw.png',-1),cv2.COLOR_BGRA2RGBA); q=[]
    for x in (np.dstack([c[...,:3],c[...,3]]),b,new):
        x=show(x); k=330/max(x.shape[:2]); x=cv2.resize(x,None,fx=k,fy=k,interpolation=cv2.INTER_AREA if k<1 else cv2.INTER_CUBIC); y=np.zeros((344,334,3),np.uint8); y[14:14+x.shape[0],:x.shape[1]]=x[:330,:330]; q.append(y)
    cv2.putText(q[0],f'{IDX.index(t)} orig | bridge | new',(0,11),0,.42,(255,255,0),1); W.append(np.hstack(q))
while len(W)%3: W.append(np.zeros_like(W[0]))
cv2.imwrite('bridge.png',cv2.cvtColor(np.vstack([np.hstack(W[r:r+3]) for r in range(0,len(W),3)]),cv2.COLOR_RGB2BGR))
