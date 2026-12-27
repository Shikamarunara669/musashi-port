# all versions of the second round beside the original and the present picture: pick.py <round> <out> [cell]
import sys; from asm import *; from concurrent.futures import ProcessPoolExecutor
V='/home/claude/ai/redo/'; os.makedirs(V,exist_ok=True)
def do(j):
    z,n=j; o=V+n
    if not os.path.exists(o): new,old,rgb,i=finish(n[:16],zipfile.ZipFile(z).read(n)); cv2.imwrite(o,cv2.cvtColor(new,cv2.COLOR_RGBA2BGRA))
def board(ids,rnd,out,cell):
    R=[]
    for t in ids:
        c=src(t); old=cv2.cvtColor(cv2.imread(C+t+'.png',-1),cv2.COLOR_BGRA2RGBA); L=[('orig',np.dstack([cv2.resize(c[...,:3],(old.shape[1],old.shape[0]),interpolation=cv2.INTER_CUBIC),old[...,3]])),('now',old)]
        for f in sorted(glob.glob(V+t+'_'+rnd+'*.png')): L.append((f[-6:-4],cv2.cvtColor(cv2.imread(f,-1),cv2.COLOR_BGRA2RGBA)))
        r=[]
        for n,x in L:
            x=show(x); k=cell/max(x.shape[:2]); x=cv2.resize(x,None,fx=k,fy=k,interpolation=cv2.INTER_AREA if k<1 else cv2.INTER_CUBIC); y=np.zeros((x.shape[0]+16,cell+3,3),np.uint8); y[14:14+x.shape[0],:x.shape[1]]=x; cv2.putText(y,f'{IDX.index(t)} {n}',(0,11),0,.42,(255,255,0),1); r.append(y)
        R.append(np.hstack(r))
    m=max(x.shape[1] for x in R); cv2.imwrite(out,cv2.cvtColor(np.vstack([np.pad(x,((0,0),(0,m-x.shape[1]),(0,0))) for x in R]),cv2.COLOR_RGB2BGR))
if __name__=='__main__':
    rnd=sys.argv[1]; J=[(z,n) for z in sorted(glob.glob(UP+rnd+'_*.zip')) for n in zipfile.ZipFile(z).namelist()]
    new=[t for t in dict.fromkeys(n[:16] for _,n in J) if len([1 for _,n in J if n[:16]==t])>=2 and not os.path.exists(V+t+'.seen'+rnd)]
    with ProcessPoolExecutor(2) as ex: list(ex.map(do,J))
    for i in range(0,len(new),7): board(new[i:i+7],rnd,f'pick{i//7}.png',330)
    print(len(new),[IDX.index(t) for t in new])
