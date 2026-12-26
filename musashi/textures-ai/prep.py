import sys,os,io,json,zipfile
sys.path.insert(0,'/home/claude/gh/musashi-port/musashi/tools')
import tex_tool as T, tex_pack as P, numpy as np, cv2
IDX=open('/home/claude/ai/index.txt').read().split()
D='/home/claude/tex/texdump/'
PROMPT=("Repaint this low-resolution video game texture as a crisp high-resolution version of exactly the same picture. Keep the same layout, every shape in the same position, "
"the same colors, the same light and shadow and the same hand-painted, lightly cel-shaded anime game art style. Replace blur and pixels with sharp clean edges and finely painted material detail. "
"It is a flat texture sheet: add no new objects, no text, no frame.")
PAD=16
def geom(w,h,big=1280,mid=1024):
    """padding on each side (source pixels), factor to the generator's size"""
    pw,ph=max(4,w//PAD),max(4,h//PAD); W,H=w+2*pw,h+2*ph
    f=(big if max(w,h)>=256 else mid)/max(W,H)
    return pw,ph,f,int(round(W*f/16))*16,int(round(H*f/16))*16
def wrapmodes(i,rgb):
    s=rgb.astype(np.float32)
    def tiles(ax):
        if i['wms' if ax==1 else 'wmt']==0: return True
        e=np.abs(np.take(s,0,ax)-np.take(s,-1,ax)).mean(); return e<1.3*np.abs(np.diff(s,axis=ax)).mean()+1
    return tiles(1),tiles(0)
PC=("Redraw this low-resolution anime video game character texture as a crisp high-resolution version of exactly the same picture. Keep the same layout, every shape in the same position, the same colors and the same light and shadow. "
"Clean cel-shaded anime painting: smooth even outlines, smooth clean skin and smooth clean color areas with soft shading, sharp eyes, tidy hair and neat cloth folds, straight seams and stitches. No pixel steps, no rough or jagged edges, no surface noise, no cracks, no grain. "
"It is a flat texture sheet: add no new objects, no text, no frame.")
def prepare(tid,big=1280,mid=1024,smooth=0):
    i,a=T.load(D+tid+'.tex'); c=P.clean(a); kind=P.KIND; rgb=c[...,:3].copy(); h,w=rgb.shape[:2]
    tx,ty=wrapmodes(i,rgb); pw,ph,f,W,H=geom(w,h,big,mid)
    p=np.pad(rgb,((0,0),(pw,pw),(0,0)),mode='wrap' if tx else 'reflect'); p=np.pad(p,((ph,ph),(0,0),(0,0)),mode='wrap' if ty else 'reflect')
    big=np.clip(cv2.resize(p.astype(np.float32),(W,H),interpolation=cv2.INTER_CUBIC),0,255).astype(np.uint8)
    if smooth: big=cv2.GaussianBlur(big,(0,0),smooth*W/p.shape[1])
    ok,png=cv2.imencode('.png',cv2.cvtColor(big,cv2.COLOR_RGB2BGR)); return png.tobytes(),W,H
def batch(name,ids,prompt,size,smooth=0,steps=8,tag=''):
    z=zipfile.ZipFile(f'/mnt/user-data/outputs/ai/jobs/{name}.zip','w',zipfile.ZIP_STORED); jobs=[]
    for t in ids:
        s=size(t); png,W,H=prepare(t,s//2,s//2,smooth); i,_=T.load(D+t+'.tex'); _,_,_,W,H=geom(i['w'],i['h'],s,s)
        z.writestr(t+'.png',png); jobs.append(dict(id=t+tag,input=t+'.png',prompt=prompt,seed=7,steps=steps,mode='ref',w=W,h=H))
    z.writestr('jobs.json',json.dumps(jobs)); z.close(); return os.path.getsize(z.filename)
def make(name,items):
    """items: (tid, tag, size, half-size reference?, extra job fields)"""
    z=zipfile.ZipFile(f'/mnt/user-data/outputs/ai/{name}.zip','w',zipfile.ZIP_STORED); jobs=[]; seen={}
    def pic(tid,s):
        sm=0
        if isinstance(s,tuple): s,sm=s
        k=f'{tid}_{s}_{sm}.png'
        if k not in seen: png,W,H=prepare(tid,s,min(s,1024),sm); z.writestr(k,png); seen[k]=(W,H)
        return k,seen[k]
    for tid,tag,size,half,ex in items:
        k,(W,H)=pic(tid,size); j=dict(dict(id=tid+tag,input=k,prompt=PROMPT,seed=7,steps=16,mode='ref',w=W,h=H),**ex)
        if half: j['ref']=pic(tid,size//2)[0]
        jobs.append(j)
    z.writestr('jobs.json',json.dumps(jobs)); z.close(); return len(jobs)
