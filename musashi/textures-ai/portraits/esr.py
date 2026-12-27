import torch,torch.nn as nn,torch.nn.functional as F,numpy as np
class RDB(nn.Module):
    def __init__(s,n=64,g=32):
        super().__init__()
        for i in range(5): setattr(s,f'conv{i+1}',nn.Conv2d(n+i*g,g if i<4 else n,3,1,1))
    def forward(s,x):
        L=[x]
        for i in range(4): L.append(F.leaky_relu(getattr(s,f'conv{i+1}')(torch.cat(L,1)),.2))
        return s.conv5(torch.cat(L,1))*.2+x
class RR(nn.Module):
    def __init__(s): super().__init__(); s.rdb1=RDB();s.rdb2=RDB();s.rdb3=RDB()
    def forward(s,x): return s.rdb3(s.rdb2(s.rdb1(x)))*.2+x
class Net(nn.Module):
    def __init__(s,nb):
        super().__init__(); c=lambda a,b: nn.Conv2d(a,b,3,1,1)
        s.conv_first=c(3,64); s.body=nn.Sequential(*[RR() for _ in range(nb)]); s.conv_body=c(64,64); s.conv_up1=c(64,64); s.conv_up2=c(64,64); s.conv_hr=c(64,64); s.conv_last=c(64,3)
    def forward(s,x):
        f=s.conv_first(x); f=f+s.conv_body(s.body(f)); L=lambda t: F.leaky_relu(t,.2)
        f=L(s.conv_up1(F.interpolate(f,scale_factor=2))); f=L(s.conv_up2(F.interpolate(f,scale_factor=2))); return s.conv_last(L(s.conv_hr(f)))
def load(p,nb):
    d=torch.load(p,map_location='cpu',weights_only=True); d=d.get('params_ema',d.get('params',d)); m=Net(nb); m.load_state_dict(d); return m.eval()
A=load('/home/claude/tex/RealESRGAN_x4plus_anime_6B.pth',6)
def up(bgr):
    with torch.no_grad(): t=torch.from_numpy(bgr[...,::-1].copy()).float().permute(2,0,1)[None]/255; o=A(t)[0].permute(1,2,0).numpy()[...,::-1]
    return np.clip(o*255,0,255).astype(np.float32)
