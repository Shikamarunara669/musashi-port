"""Repaints surfaces with drawn strokes: colours and layout come from the original, detail is drawn (leaves, blades, bark)."""
import sys,os,math; sys.path.insert(0,'tools'); os.environ.setdefault('NT','2')
import numpy as np,cv2,tex_tool as T,tex_pack as K
import cairocffi as cairo
M='realesrgan-x4plus-anime'
def tiled4(rgb,t=160,p=16):
    """4x with the model in tiles; the image wraps."""
    h,w=rgb.shape[:2]; a=np.pad(rgb.astype(np.float32),((p,p),(p,p),(0,0)),mode='wrap'); out=np.zeros((h*4,w*4,3),np.float32)
    for y in range(0,h,t):
        for x in range(0,w,t):
            hh,ww=min(t,h-y),min(t,w-x); r=K.run4(a[y:y+hh+2*p,x:x+ww+2*p],M); out[y*4:(y+hh)*4,x*4:(x+ww)*4]=r[p*4:(p+hh)*4,p*4:(p+ww)*4]
    return out
def base(n,size=1024):
    """The original's drawing with clean lines at the new size: the model twice."""
    c=f'cacheb/{n}.png'; os.makedirs('cacheb',exist_ok=True)
    i,a=T.load(f'texdump/{n}.tex'); q=K.clean(a)
    if not os.path.exists(c):
        from bs import final
        im=final(n)[3][...,:3]
        if max(im.shape[:2])<size: im=tiled4(im)
        s=size/max(im.shape[:2]); im=cv2.resize(im,None,fx=s,fy=s,interpolation=cv2.INTER_AREA) if s!=1 else im
        cv2.imwrite(c,cv2.cvtColor(np.clip(im,0,255).astype(np.uint8),cv2.COLOR_RGB2BGR))
    return i,a,cv2.cvtColor(cv2.imread(c),cv2.COLOR_BGR2RGB).astype(np.float32)
def wblur(x,s):
    p=int(min(s*3+2,min(x.shape[:2]))); y=np.pad(x,((p,p),(p,p))+((0,0),)*(x.ndim-2),mode='wrap'); return cv2.GaussianBlur(y,(0,0),s)[p:-p,p:-p]
def lum(x): return x@np.array([.3,.59,.11],np.float32)
def green(x,lo=.02,hi=.10):
    v=np.maximum(x.max(2),1); g=(x[...,1]-np.maximum(x[...,0],x[...,2]))/v; return np.clip((g-lo)/(hi-lo),0,1)
class Canvas:
    def __init__(s,rgb):
        h,w=rgb.shape[:2]; s.w,s.h=w,h; b=np.zeros((h,w,4),np.uint8); b[...,:3]=np.clip(rgb[...,::-1],0,255); b[...,3]=255; s.b=b.copy()
        s.s=cairo.ImageSurface(cairo.FORMAT_ARGB32,w,h,memoryview(s.b).cast('B'),w*4) if False else cairo.ImageSurface.create_for_data(bytearray(b.tobytes()),cairo.FORMAT_ARGB32,w,h,w*4)
        s.c=cairo.Context(s.s); s.c.set_line_cap(1); s.c.set_line_join(1)
    def at(s,x,y,r):
        """positions so that the drawing wraps around the edges"""
        for dx in ([0]+([s.w] if x<r else [])+([-s.w] if x>s.w-r else [])):
            for dy in ([0]+([s.h] if y<r else [])+([-s.h] if y>s.h-r else [])): yield x+dx,y+dy
    def rgb(s): return np.frombuffer(bytes(s.s.get_data()),np.uint8).reshape(s.h,s.w,4)[...,2::-1].astype(np.float32)
col=lambda c,k=1.,a=1.: (*[min(1,max(0,float(v)*k/255)) for v in c],a)
def leaf(C,x,y,r,ang,c,kind,rng,line=.5):
    g=C.c
    for px,py in C.at(x,y,r*1.6):
        g.save(); g.translate(px,py); g.rotate(ang); g.scale(r,r)
        def half(s):
            g.move_to(-.9,0)
            if kind==0:   # pointed
                g.curve_to(-.6,.62*s,.25,.62*s,1.15,0)
            elif kind==1: # heart
                g.curve_to(-1.15,.55*s,-.45,1.0*s,.15,.62*s); g.curve_to(.55,.4*s,.85,.18*s,1.15,0)
            else:         # ivy, with a lobe
                g.curve_to(-1.0,.4*s,-.75,.8*s,-.3,.95*s); g.curve_to(-.2,.7*s,-.05,.5*s,.12,.46*s); g.curve_to(.45,.42*s,.8,.2*s,1.2,0)
            g.close_path()
        half(1); half(-1); g.set_source_rgba(*col(c,line)); g.set_line_width(.16+1.1/r); g.stroke()
        half(1); g.set_source_rgba(*col(c,.86)); g.fill()
        half(-1); g.set_source_rgba(*col([c[0]*1.1+6,c[1]*1.1+8,c[2]*1.02],1.04)); g.fill()
        g.set_line_width(max(.05,.9/r)); g.set_source_rgba(*col([c[0]*1.25+14,c[1]*1.22+16,c[2]*1.1+8],1,.9)); g.move_to(-.95,0); g.line_to(1.0,0); g.stroke()
        if r>9:
            g.set_line_width(max(.03,.6/r)); g.set_source_rgba(*col(c,.72,.7))
            for t in (-.45,-.05,.35):
                for s in (1,-1): g.move_to(t,0); g.curve_to(t+.12,.14*s,t+.2,.24*s,t+.34,.34*s*(1-.4*max(t,0)))
            g.stroke()
        g.restore()
def greens(src,mask,s):
    """Colour of the green parts only, so that nothing brown gets into a leaf."""
    m=(np.clip(mask,0,1)**2)[...,None]+1e-3; c=wblur(src*m,s)/wblur(m[...,0],s)[...,None]
    top=c[...,1]; c[...,0]=np.minimum(c[...,0],top*.86); c[...,2]=np.minimum(c[...,2],top*.62); return c
def paint_leaves(rgb,src,mask,rng,r=(8,21),dens=1.,kinds=(0,2,1),down=.35,shade=.55):
    """Covers the green parts with leaves in clumps: the dark ones lie behind, the light ones in front."""
    H,W=mask.shape; small=greens(src,mask,3.); L=lum(small); big=wblur(L,40); g=np.clip(mask,0,1)
    # under the leaves: deep shade of the same green
    C=Canvas(rgb*(1-g[...,None]*.8)+small*shade*(g[...,None]*.8)); n=int(H*W/(np.mean(r)**2*1.15)*dens*2.6)
    clump=norm(wblur(rng.standard_normal((H,W)).astype(np.float32),26)); turn=norm(wblur(rng.standard_normal((H,W)).astype(np.float32),45))
    fine=lum(wblur(src,1.5)); hole=np.clip((L-fine)/12-.5,0,1)*.8; P=[]
    for _ in range(n):
        x,y=rng.random()*W,rng.random()*H; q=(int(y),int(x))
        if rng.random()<g[q]*(1-hole[q]): P.append((L[q]/max(big[q],1)+.06*clump[q]+rng.normal(0,.10),x,y))
    P.sort(); m=max(len(P),1)
    for k,(l,x,y) in enumerate(P):
        q=(int(y),int(x)); t=k/m; c=small[q]*(shade+.16+(1.10-shade-.16)*t**.8)*(1+rng.normal(0,.045))
        c=c*np.array([1+rng.normal(0,.05)+.05*(t-.5),1,1+rng.normal(0,.06)-.08*(t-.5)])
        rr=r[0]+(r[1]-r[0])*min(1,max(0,rng.beta(1.6,3.2)+.25*(t-.4))); 
        leaf(C,x,y,rr,math.pi*down+turn[q]*.55+rng.normal(0,.55),c,kinds[rng.integers(len(kinds))],rng,.62)
    return C.rgb()
def not_green(b,g):
    """Stones, flowers, roots lying on the green: strength 0..1."""
    return wblur(np.clip((.55-g)*4,0,1).astype(np.float32),1.)
def paint_grass(rgb,src,mask,rng,l=(20,46),dens=1.,up=-math.pi/2):
    """Tufts of thin blades; back to front."""
    H,W=mask.shape; g=np.clip(mask,0,1); small=greens(src,mask,3.); C=Canvas(rgb*(1-g[...,None]*.6)+small*.74*(g[...,None]*.6)); c_=C.c; n=int(H*W/190*dens); P=[]
    for _ in range(n):
        x,y=rng.random()*W,rng.random()*H
        if rng.random()<g[int(y),int(x)]: P.append((y,x))
    P.sort()
    for y,x in P:
        c0=small[int(y),int(x)]*(1+rng.normal(0,.05)); lean=rng.normal(0,.28); size=rng.uniform(.65,1.1); nb=rng.integers(5,9)
        for b in range(nb):
            t=(b+rng.random())/nb-.5; ln=rng.uniform(*l)*size*(1-.5*abs(t)); a=up+lean+t*1.25; bend=t*.75+rng.normal(0,.12); w=1.15+ln*.028
            k=.80+.34*(b/nb)+rng.normal(0,.05); c=c0*np.array([k*(1+.05*(k>1)),k,k*.96]); X,Y=x+t*9+rng.normal(0,2),y+rng.normal(0,3)
            for px,py in C.at(X,Y,ln*1.3):
                e=a+bend*.6; ex,ey=px+math.cos(e)*ln,py+math.sin(e)*ln; mx,my=px+math.cos(a-bend*.3)*ln*.55,py+math.sin(a-bend*.3)*ln*.55; nx,ny=-math.sin(a)*w,math.cos(a)*w
                c_.move_to(px-nx,py-ny); c_.curve_to(mx-nx,my-ny,mx-nx*.5,my-ny*.5,ex,ey); c_.curve_to(mx+nx*.5,my+ny*.5,mx+nx,my+ny,px+nx,py+ny); c_.close_path()
                c_.set_source_rgba(*col(c,.66,.5)); c_.set_line_width(.9); c_.stroke_preserve(); c_.set_source_rgba(*col(c)); c_.fill()
    return C.rgb()
def flow(L,s=14,prior=None,w=.0):
    gx=cv2.Sobel(np.pad(L,8,mode='wrap'),cv2.CV_32F,1,0,ksize=5)[8:-8,8:-8]; gy=cv2.Sobel(np.pad(L,8,mode='wrap'),cv2.CV_32F,0,1,ksize=5)[8:-8,8:-8]
    a,b,c=wblur(gx*gx,s),wblur(gx*gy,s),wblur(gy*gy,s)
    if prior is not None: # 'v' or 'h': the grain where the picture says nothing
        e=(a+c).mean()*w; a=a+(e if prior=='v' else 0); c=c+(e if prior=='h' else 0)
    th=.5*np.arctan2(2*b,a-c)+math.pi/2; return np.cos(th),np.sin(th)
def lic(noise,vx,vy,n):
    H,W=noise.shape; yy,xx=np.mgrid[0:H,0:W].astype(np.float32); acc=noise.copy(); tot=1.
    for sg in (1,-1):
        x,y=xx.copy(),yy.copy(); px,py=vx*sg,vy*sg
        for k in range(n):
            ix,iy=np.round(x).astype(int)%W,np.round(y).astype(int)%H; dx,dy=vx[iy,ix],vy[iy,ix]; s=np.sign(dx*px+dy*py); s[s==0]=1; px,py=dx*s,dy*s; x+=px;y+=py
            w=1-k/n; acc+=w*noise[np.round(y).astype(int)%H,np.round(x).astype(int)%W]; tot+=w/2 if sg>0 else w/2
    return acc
def norm(x): return (x-x.mean())/(x.std()+1e-6)
def relief(h,g=1.5):
    gy=np.roll(h,-1,0)-np.roll(h,1,0); gx=np.roll(h,-1,1)-np.roll(h,1,1); return np.clip((gx*.7+gy*.9)*g,-1,1)
def paint_wood(rgb,rng,prior='v',amount=1.,mask=None,split=1.):
    """Planed or weathered wood: long straight fibres in a few tones, short splits along them."""
    H,W=rgb.shape[:2]; L=lum(rgb); rn=lambda s:wblur(rng.standard_normal((H,W)).astype(np.float32),s)
    if prior in('v','h'): vx,vy=np.full((H,W),float(prior=='h')),np.full((H,W),float(prior=='v'))
    elif prior=='c': # year rings around the lower right corner
        yy,xx=np.mgrid[0:H,0:W].astype(np.float32); dx,dy=xx-W*1.02,yy-H*1.02; d=np.hypot(dx,dy)+1; vx,vy=-dy/d,dx/d
    else: vx,vy=flow(L,36)
    wob=norm(rn(60))*.045; c,q=np.cos(wob),np.sin(wob); vx,vy=vx*c-vy*q,vx*q+vy*c
    f1=norm(lic(rn(.7),vx,vy,60)); f2=norm(lic(rn(1.8),vx,vy,130)); f3=norm(lic(rn(5.),vx,vy,150))
    # flat tones like brush strokes
    tone=np.round((.8*f2+.5*f3)*1.6)/1.6; tone=wblur(tone.astype(np.float32),.7)
    dark=np.clip(norm(wblur(L,12)-L),-2,2.5); sp=norm(lic(rn(1.25),vx,vy,34))
    cr=np.clip((sp-2.05+.25*np.clip(dark,0,2))*2.2,0,1)*split; cr=wblur(cr.astype(np.float32),.6); lip=np.clip(np.roll(cr,(2,1) if prior=='h' else (1,2),(0,1))-cr,0,1)
    k=1+amount*(.055*tone+.035*f1+.07*relief(wblur((f2*.5).astype(np.float32),.8))); k=k*(1-.6*amount*cr)+.2*amount*lip
    if mask is not None: k=1+(k-1)*mask
    return rgb*k[...,None]+np.clip(k-1,0,1)[...,None]*np.array([16,12,2])
def paint_bark(rgb,rng,prior='v',amount=1.,mask=None,plate=34,st=6.):
    """Rough bark: long plates along the trunk with fibres, dark furrows with a lit edge."""
    H,W=rgb.shape[:2]; L=lum(rgb); v=prior=='v'; rn=lambda s:wblur(rng.standard_normal((H,W)).astype(np.float32),s)
    vx,vy=np.full((H,W),float(not v)),np.full((H,W),float(v)); wob=norm(rn(40))*.07; c,q=np.cos(wob),np.sin(wob); vx,vy=vx*c-vy*q,vx*q+vy*c
    f1=norm(lic(rn(.8),vx,vy,24)); f2=norm(lic(rn(2.),vx,vy,60)); slow=norm(lic(rn(16),vx,vy,60)); jag=norm(lic(rn(3.),vx,vy,8))
    n=int(H*W/(plate*plate*st*.8)); px,py=rng.random(n)*W,rng.random(n)*H; yy,xx=np.mgrid[0:H,0:W].astype(np.float32)
    cross=slow*7+jag*1.6; along=norm(rn(9))*16
    if v: xx=xx+cross; yy=yy+along
    else: yy=yy+cross; xx=xx+along
    a=np.full((H,W),1e9,np.float32); b=a.copy(); own=np.zeros((H,W),np.int32); sx,sy=(1,1/st) if v else (1/st,1)
    for k in range(n):
        dx=np.abs(xx-px[k])%W; dx=np.minimum(dx,W-dx)*sx; dy=np.abs(yy-py[k])%H; dy=np.minimum(dy,H-dy)*sy; d=np.maximum(dx+dy*.35,dy+dx*.2)
        near=d<a; b=np.where(near,a,np.minimum(b,d)); own=np.where(near,k,own); a=np.minimum(a,d)
    gap=b-a; tone=rng.normal(0,1,n)[own].astype(np.float32); dark=np.clip(norm(wblur(L,14)-L),-2,2.5)
    edge=np.clip(1-gap/(2.+3.5*np.clip(.6+norm(rn(20))*.5,.1,1.8)),0,1)*np.clip(.72+.3*dark+.2*norm(rn(30)),.1,1)
    h=wblur((np.clip(gap/8,0,1)+.2*f2+.1*f1).astype(np.float32),.8); cr=wblur(edge.astype(np.float32),.6); lip=np.clip(np.roll(cr,(1,2) if v else (2,1),(0,1))-cr,0,1)
    k=1+amount*(.12*relief(h)+.035*f1+.05*np.round(f2*1.3)/1.3+.055*tone); k=k*(1-.58*amount*cr)+.2*amount*lip
    if mask is not None: k=1+(k-1)*mask
    return rgb*k[...,None]+np.clip(k-1,0,1)[...,None]*np.array([16,12,2])
def keep_mood(out,src,s=26,k=.9):
    """Large scale colours and light stay the original's."""
    d=wblur(src.astype(np.float32),s)-wblur(out.astype(np.float32),s); return np.clip(out+d*k,0,255)
