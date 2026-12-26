# for every texture: an earlier one with large identical parts at the same place (blinking faces, atlases with small changes)
from prep import *; import json,collections
A={}
for t in IDX:
    i,a=T.load(D+t+'.tex'); A[t]=P.clean(a)[...,:3].astype(np.int16)
by=collections.defaultdict(list); par={}
for t in IDX:
    a=A[t]; best=(0,None); st=(cv2.blur(a.astype(np.float32)**2,(3,3))-cv2.blur(a.astype(np.float32),(3,3))**2).max(2)>4
    n=max(1,st.sum())
    for q in by[a.shape]:
        s=np.abs(a-A[q]).max(2)<=2; v=(s&st).sum()/n
        if v>best[0]: best=(v,q)
    if best[0]>.2: par[t]=(best[1],round(float(best[0]),2))
    else: pass
    by[a.shape].append(t)
json.dump(par,open('parents.json','w')); print(len(par),collections.Counter(int(v[1]*10) for v in par.values()))
