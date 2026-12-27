import cv2,numpy as np,refs,json,zipfile
from jobs import WHO,BASE
J=[]; z=zipfile.ZipFile('/mnt/user-data/outputs/ai/jobs/faces2.zip','w',zipfile.ZIP_STORED)
for n in sorted(WHO):
    c=refs.base(n); r=refs.v3(c) ; r=np.clip(cv2.resize(r,(1024,1024),interpolation=cv2.INTER_CUBIC),0,255); cv2.imwrite(f'v3_{n}.png',r.astype(np.uint8))
    h=cv2.GaussianBlur(cv2.resize(r,(640,640),interpolation=cv2.INTER_AREA),(0,0),1.); z.writestr(f'{n}.png',cv2.imencode('.png',h.astype(np.uint8))[1].tobytes())
    p=BASE.format('portrait of '+WHO[n]).replace('low-resolution anime','soft anime'); p=p if n<2129 else p.replace('one plain flat even grey','plain white')
    J.append(dict(id=f'f{n}_s21',input=f'{n}.png',prompt=p,seed=21,steps=16,mode='ref',w=1024,h=1024))
z.writestr('jobs.json',json.dumps(J)); z.close(); print(len(J))
