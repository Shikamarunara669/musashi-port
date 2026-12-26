#!/usr/bin/env python3
"""New textures from dumps: decode, 4x with an ESRGAN model, mip levels, BC7, one pack file for the port.
tex_pack.py <dump folder> <pack> [--scale 4]   finished images are kept in cache/ and reused."""
import sys, os, glob, struct
import numpy as np, cv2
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex_tool as T
import etcpak
BC7 = etcpak.BC7CompressBlockParams(); BC7.init_linear_weights()

NET = {}
def net(name):
    if name not in NET:
        import ncnn
        n = ncnn.Net(); n.opt.num_threads = int(os.environ.get("NT", 2)); n.opt.use_vulkan_compute = False
        d = os.environ.get('MODELS', 're/models')
        n.load_param(f'{d}/{name}.param'); n.load_model(f'{d}/{name}.bin'); NET[name] = n
    return NET[name]

def run4(rgb, name):
    import ncnn
    a = np.ascontiguousarray(rgb.astype(np.float32).transpose(2, 0, 1) / 255)
    ex = net(name).create_extractor(); ex.input('data', ncnn.Mat(a)); _, o = ex.extract('output')
    return np.clip(np.array(o).transpose(1, 2, 0) * 255, 0, 255)

def soft(a):
    """Light, smoke, water: many in-between values. Cut-outs are nearly all clear or solid."""
    v = a.astype(int); hi = v.max()
    return ((v < 10) | (v > hi - 10)).mean() < 0.88

KIND = ''
def green(rgba):
    c = rgba[rgba[..., 3] > rgba[..., 3].max() * .5][:, :3].astype(int)
    return len(c) and ((c[:, 1] > c[:, 0] * 1.05) & (c[:, 1] > c[:, 2] * 1.12)).mean() > .55

def kind(rgba):
    """'plant', 'cut' = clear and solid parts with a hard border: leaves; fences, hair, atlases. 'mask' = clear and solid parts, but with
    many values in between (rock blends, faces, glows). '' = the rest (one alpha everywhere, light, smoke)."""
    a = rgba[..., 3]; v = a.astype(int); hi = v.max()
    if hi <= 60 or (v < 4).mean() <= .01 or (v > hi * .75).mean() <= .01 or soft(a): return ''
    near = cv2.dilate((v > hi * .5).astype(np.uint8), np.ones((5, 5), np.uint8)) > 0
    far = ((v > 0) & (v < hi * .5) & ~near).mean()
    if green(rgba) and far < .06: return 'plant'
    return 'cut' if far < .01 else 'mask'

def clean(rgba):
    """Sets KIND. The colour of the visible part continues under the clear part: the game's files have a flat dark
    background there; the model would draw it as an outline and filtering would mix it into the border. Clear parts that
    hold a picture of their own stay."""
    global KIND
    KIND = kind(rgba)
    if not KIND: return rgba
    a = rgba[..., 3]; hi = float(a.max()); rgb = rgba[..., :3].astype(np.float32)
    solid = a > (hi * .75 if KIND == 'plant' else 0); hold = solid if KIND == 'plant' else a > 0
    clear = (a < (hi * .1 if KIND == 'plant' else 1)).astype(np.uint8)
    mean = cv2.blur(rgb, (3, 3)); std = np.sqrt(np.maximum(cv2.blur(rgb * rgb, (3, 3)) - mean * mean, 0)).max(2)
    inner = cv2.erode(clear, np.ones((3, 3), np.uint8)) > 0
    n, lab = cv2.connectedComponents(clear, connectivity=8); pic = np.zeros(a.shape, bool)
    for k in range(1, n):
        m = (lab == k) & inner
        if m.sum() > 40 and (std[m] > 4).mean() > .35: pic |= lab == k
    # colour spreads from the solid pixels, near ones first
    P = 16; pad = lambda x: np.pad(x, ((P, P), (P, P)) + ((0, 0),) * (x.ndim - 2), mode='wrap')
    w = pad(solid.astype(np.float32)); c = pad(rgb * solid[..., None]); out = np.zeros_like(c); have = np.zeros_like(w)
    for sg in (.7, 1.5, 3, 6, 12, 30, 80):
        ww = cv2.GaussianBlur(w, (0, 0), sg); cc = cv2.GaussianBlur(c, (0, 0), sg)
        k = np.clip(ww / .08, 0, 1) if sg < 80 else np.ones_like(ww)
        k = k * (1 - have); out += (cc / np.maximum(ww, 1e-6)[..., None]) * k[..., None]; have += k
    out = out[P:-P, P:-P]; keep = hold | (cv2.dilate(pic.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0)
    res = rgba.copy(); res[..., :3] = np.where(keep[..., None], rgb, np.clip(out, 0, 255)).round(); return res

def crisp(A, top, gain):
    """The border of a cut-out: exactly 0 outside (the game shows everything above 0)."""
    return np.clip((A / top - .38) * gain + .5, 0, 1) * top

def big_alpha(a, wrap):
    P = 8; lo, hi = int(a.min()), int(a.max())
    if soft(a) or KIND == 'mask':  # the model would draw outlines into it
        w = wrap(a[..., None].astype(np.float32))[..., 0]
        A = cv2.resize(w, None, fx=4, fy=4, interpolation=cv2.INTER_CUBIC)[P*4:-P*4, P*4:-P*4]
        return np.clip(A, lo, hi)
    top = 128.0 if hi <= 128 else 255.0
    g = np.repeat((a.astype(np.float32) / top * 255)[..., None], 3, 2)
    A = run4(wrap(g), 'realesr-animevideov3-x4')[P*4:-P*4, P*4:-P*4].mean(2) * top / 255
    # flat areas stay exactly flat (alpha tests)
    near = cv2.resize(a, (A.shape[1], A.shape[0]), interpolation=cv2.INTER_NEAREST)
    mn = cv2.erode(a, np.ones((3, 3), np.uint8)); mx = cv2.dilate(a, np.ones((3, 3), np.uint8))
    flat = cv2.resize((mn == mx).astype(np.uint8), (A.shape[1], A.shape[0]), interpolation=cv2.INTER_NEAREST) > 0
    A = np.where(flat, near, np.clip(A, lo, hi))
    if KIND == 'plant': return crisp(A, float(hi), 2.6)
    if KIND != 'cut': return A
    # only borders between clear and solid; half clear parts (glass, light) as they are
    k = np.ones((3, 3), np.uint8); size = (A.shape[1], A.shape[0])
    edge = cv2.resize(((cv2.erode(a, k) < hi * .1) & (cv2.dilate(a, k) > hi * .9)).astype(np.uint8), size, interpolation=cv2.INTER_NEAREST) > 0
    w = wrap(a[..., None].astype(np.float32))[..., 0]
    C = np.clip(cv2.resize(w, None, fx=4, fy=4, interpolation=cv2.INTER_CUBIC)[P*4:-P*4, P*4:-P*4], lo, hi)
    return np.where(edge, crisp(A, float(hi), 2.6), C)

def wrapper(info, rgba):
    P = 8; src = rgba.astype(np.float32)
    def tiles(ax):  # opposite edges fit together: the texture is laid side by side
        if info['wms' if ax == 1 else 'wmt'] == 0: return True
        e = np.abs(np.take(src, 0, ax) - np.take(src, -1, ax)).mean()
        return e < 1.3 * np.abs(np.diff(src, axis=ax)).mean() + 1
    mx, my = 'wrap' if tiles(1) else 'edge', 'wrap' if tiles(0) else 'edge'
    return lambda im: np.pad(np.pad(im, ((P, P), (0, 0), (0, 0)), mode=my), ((0, 0), (P, P), (0, 0)), mode=mx)

def upscale(info, rgba, model):
    P = 8
    wrap = wrapper(info, rgba)
    a = rgba[..., 3]; rgb = rgba[..., :3].copy()  # colour under clear pixels is used by the game (faces)
    big = run4(wrap(rgb), model)[P*4:-P*4, P*4:-P*4]
    # Keep the colours of the original: only the detail comes from the model.
    low = cv2.resize(big.astype(np.float32), (rgb.shape[1], rgb.shape[0]), interpolation=cv2.INTER_AREA)
    diff = cv2.resize(rgb.astype(np.float32) - low, (big.shape[1], big.shape[0]), interpolation=cv2.INTER_LINEAR)
    big = np.clip(big + cv2.GaussianBlur(diff, (0, 0), 6), 0, 255)
    c = rgb.astype(int)
    if max(abs(c[..., 0] - c[..., 1]).max(), abs(c[..., 1] - c[..., 2]).max()) <= 2 and rgb.std() >= 6:
        # Pure grey patterns are light, water, steam: where the model redraws them, smooth scaling is better.
        flat = np.clip(cv2.resize(wrap(rgb.astype(np.float32)), None, fx=4, fy=4, interpolation=cv2.INTER_CUBIC)[P*4:-P*4, P*4:-P*4], 0, 255)
        if np.abs(flat - big).mean() / (rgb.std() + 8) > 0.1: big = flat
    lo, hi = int(a.min()), int(a.max())
    if lo == hi:
        A = np.full(big.shape[:2], lo, np.float32)
    else:
        A = big_alpha(a, wrap)
    return np.dstack([big, A]).round().astype(np.uint8)

def detail(i,a,im,s=0.8):
    """im: RGBA 4x. Fine structure of the original that the model took for noise comes back; edges stay the model's."""
    P = 8; rgb=a[...,:3].astype(np.float32); big=im[...,:3].astype(np.float32); w=wrapper(i,a)
    r=rgb-cv2.resize(big,(rgb.shape[1],rgb.shape[0]),interpolation=cv2.INTER_AREA)
    g=cv2.cvtColor(big,cv2.COLOR_RGB2GRAY); e=cv2.dilate(cv2.resize(cv2.morphologyEx(g,cv2.MORPH_GRADIENT,np.ones((3,3))),(rgb.shape[1],rgb.shape[0]),interpolation=cv2.INTER_AREA),np.ones((3,3)))
    k=np.clip(1.4-e/14,0,1)[...,None]*s
    up=cv2.resize(w(r*k),None,fx=4,fy=4,interpolation=cv2.INTER_CUBIC)[P*4:-P*4,P*4:-P*4]
    out=im.copy(); out[...,:3]=np.clip(big+up,0,255).round(); return out

def tame(i, a, im, m=14, keep=.2):
    """No specks the model made up: nowhere much darker or brighter than the original around that spot."""
    P = 8; w = wrapper(i, a); g = a[..., :3].astype(np.float32); k = np.ones((3, 3), np.uint8)
    size = lambda x: cv2.resize(x, None, fx=4, fy=4, interpolation=cv2.INTER_LINEAR)[P*4:-P*4, P*4:-P*4]
    lo = size(cv2.erode(w(g), k)) - m; hi = size(cv2.dilate(w(g), k)) + m
    b = im[..., :3].astype(np.float32); b = np.where(b < lo, lo + (b - lo) * keep, np.where(b > hi, hi + (b - hi) * keep, b))
    out = im.copy(); out[..., :3] = np.clip(b, 0, 255).round(); return out

def dust(a, im):
    """Traces of transparency where the original is clear."""
    if KIND != 'cut': return im
    A = im[..., 3]; near = cv2.resize(a, (A.shape[1], A.shape[0]), interpolation=cv2.INTER_NEAREST)
    im = im.copy(); im[..., 3][(near == 0) & (A < int(a.max()) * .3)] = 0; return im

def ink(im):
    """Plants: one thin even outline in their own darker colour (cel look). Thin blades and stems stay as they are."""
    A = im[..., 3].astype(np.float32); top = A.max()
    if KIND != 'plant': return im
    s = A > top * .5
    P = 24; d = cv2.distanceTransform(np.pad(s.astype(np.uint8), P, mode='wrap'), cv2.DIST_L2, 5)
    thick = cv2.GaussianBlur(cv2.dilate(d, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (17, 17))), (0, 0), 3)
    k = np.clip((3.6 - d) / 1.6, 0, 1) * np.clip((thick - 5) / 5, 0, 1) * .5
    k = cv2.GaussianBlur(k, (0, 0), .6)[P:-P, P:-P, None]
    rgb = im[..., :3].astype(np.float32); out = im.copy()
    out[..., :3] = np.clip(rgb * (1 - k * np.array([1.0, .85, 1.0], np.float32)), 0, 255).round(); return out

def mips(im):
    out = [im]; cut = KIND == 'plant'; top = float(im[..., 3].max())
    while min(out[-1].shape[:2]) > 4 and len(out) < 9 and out[-1].shape[0] % 8 == 0 and out[-1].shape[1] % 8 == 0:
        out.append(cv2.resize(out[-1], None, fx=.5, fy=.5, interpolation=cv2.INTER_AREA))
    for m in out[1:] if cut else []: m[..., 3] = crisp(m[..., 3].astype(np.float32), top, 1.6).round()
    return out

def fill_cache():
    files = sorted(glob.glob(sys.argv[2] + '/*.tex'), key=os.path.getmtime); os.makedirs('cache', exist_ok=True)
    for k, f in enumerate(files):
        c = 'cache/' + os.path.basename(f)[:-4] + '.png'
        if os.path.exists(c): continue
        info, rgba = T.load(f)
        if rgba is None: continue
        rgba = clean(rgba)
        im = upscale(info, rgba, os.environ.get('MODEL', 'realesrgan-x4plus-anime'))
        cv2.imwrite(f'cache/tmp{os.getpid()}.png', cv2.cvtColor(im, cv2.COLOR_RGBA2BGRA)); os.replace(f'cache/tmp{os.getpid()}.png', c)
        if k % 25 == 0: print(k, len(files), flush=True)
    print('cache done', flush=True)

def main():
    if sys.argv[1] == 'cache': return fill_cache()
    src, pack = sys.argv[1:3]; model = os.environ.get('MODEL', 'realesrgan-x4plus-anime')
    os.makedirs('cache', exist_ok=True); ents, sigs, blobs = [], [], []; off = nsig = 0
    files = sorted(glob.glob(src + '/*.tex'))
    for k, f in enumerate(files):
        tid = int(os.path.basename(f)[:-4], 16); info, rgba = T.load(f)
        if rgba is None: continue
        rgba = clean(rgba)
        w, h = info['w'], info['h']
        c = f'cache/{tid:016x}.png'
        if os.path.exists(c): im = cv2.cvtColor(cv2.imread(c, -1), cv2.COLOR_BGRA2RGBA)
        elif os.environ.get('ONLY_CACHED'): continue
        else:
            im = upscale(info, rgba, model); cv2.imwrite(c, cv2.cvtColor(im, cv2.COLOR_RGBA2BGRA))
            if k % 50 == 0: print(k, len(files), flush=True)
        im = ink(tame(info, rgba, detail(info, rgba, dust(rgba[..., 3], im))))
        a = im[..., 3]; lo, hi = int(a.min()), int(a.max())
        mode, val = (2, lo) if lo == hi else (1, 0) if hi <= 128 else (0, 0)
        data = b''; ms = mips(im)
        for m in ms:
            m = m.copy()
            if mode == 2: m[..., 3] = 255
            elif mode == 1: m[..., 3] = np.minimum(255, np.round(m[..., 3].astype(np.float32) * 255 / 128)).astype(np.uint8)
            data += etcpak.compress_bc7(np.ascontiguousarray(m).tobytes(), m.shape[1], m.shape[0], BC7)
        d = open(f, 'rb').read(); sig = d[-4 * (w + h):]
        ents.append((tid, off, len(data), im.shape[1], im.shape[0], len(ms), 1, mode | (4 if KIND == 'plant' else 0), val, nsig)); sigs.append(sig); nsig += w + h
        blobs.append(data); off += len(data)
    base = 16 + 32 * len(ents) + 4 * nsig
    with open(pack, 'wb') as o:
        o.write(struct.pack('<4I', 0x4b505854, 1, len(ents), nsig))
        for e in ents: o.write(struct.pack('<QQIHHBBBBI', e[0], e[1] + base, *e[2:]))
        for s in sigs: o.write(s)
        for b in blobs: o.write(b)
    print('pack', len(ents), 'textures', os.path.getsize(pack) >> 20, 'MB')
if __name__ == '__main__': main()
