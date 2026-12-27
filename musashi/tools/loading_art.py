#!/usr/bin/env python3
"""The game's "Now Loading" (nine running poses and the brushed words) for the setup page: loading_art.py <replay frames> <out.png>
Frames: r_<n>.ppm of pgs-replay (PGS_HI=1) from a recording of the loading screen. Out: distance fields in the alpha channel,
like the menu's letters (spread 16): cells of 576 x 352 in three rows of three, the words below (1728 x 224).
The result is game art: it goes into textures/menu on the player's computer, not into the repo."""
import sys, os, cv2, numpy as np
src, out = sys.argv[1:3]; FR = [int(x) for x in (sys.argv[3] if len(sys.argv) > 3 else "26,29,32,35,38,41,44,47,50").split(',')]
S = 16
def load(n):
    a = cv2.imread(f'{src}/r_{n + 1}.ppm').astype(np.float32)
    return a.max(2)
def field(m, w, h):            # m: 0..1 coverage, big; -> distance field w x h
    m = cv2.GaussianBlur(m, (0, 0), 2.2); b = (m > .5).astype(np.uint8)
    d = cv2.distanceTransform(b, cv2.DIST_L2, 5) - cv2.distanceTransform(1 - b, cv2.DIST_L2, 5)
    k = m.shape[1] / w
    d = cv2.resize(d, (w, h), interpolation=cv2.INTER_AREA) / k
    return np.clip(.5 + d / S, 0, 1)
fr = [load(n) for n in FR]; H, W = fr[0].shape
al = np.max(fr, 0); ys, xs = np.where(al > 60); print('all', xs.min(), xs.max(), ys.min(), ys.max())
same = np.min(fr, 0) > 60; rows = same.any(1)
y1 = ys.max(); y = y1
while rows[y] or rows[y - 1] or rows[y - 2] or rows[y - 3]: y -= 1
split = y; print('words from row', split)
row = np.array([max(1., al[y].max()) for y in range(H)]); row = np.maximum(cv2.blur(row[:, None], (1, 9))[:, 0], 120)   # the color runs from top to bottom
def cell(a, x0, y0, x1, y1, w, h, up=6):
    c = np.clip(a[y0:y1, x0:x1] / row[y0:y1, None], 0, 1); c = cv2.resize(c, None, fx=up, fy=up, interpolation=cv2.INTER_CUBIC)
    return field(c, w, h)
def box(x0, x1, y0, y1, ratio):  # screen shape: a frame of 1024 x 896 is shown 4:3
    px = (4 / 3) / (W / H); w, h = (x1 - x0) * px, y1 - y0
    if w / h < ratio: g = (h * ratio - w) / px / 2; x0 -= g; x1 += g
    else: g = (w / ratio - h) / 2; y0 -= g; y1 += g
    return [int(round(v)) for v in (x0, y0, x1, y1)]
ry, rx = np.where(al[:split] > 60); r = box(rx.min() - 6, rx.max() + 6, ry.min() - 6, ry.max() + 6, 576 / 352)
wy, wx = np.where(al[split:] > 60); t = box(wx.min() - 4, wx.max() + 4, split + wy.min() - 4, split + wy.max() + 4, 1728 / 224); print(r, t)
pad = 200; P = lambda a: np.pad(a, pad); row = np.pad(row, pad, mode='edge')
o = np.zeros((352 * 3 + 224, 1728), np.float32); q = lambda b: [v + pad for v in b]
for i, a in enumerate(fr):
    a = a.copy(); a[split:] = 0
    o[(i // 3) * 352:(i // 3 + 1) * 352, (i % 3) * 576:(i % 3 + 1) * 576] = cell(P(a), *q(r), 576, 352)
a = fr[0].copy(); a[:split] = 0; o[1056:] = cell(P(a), *q(t), 1728, 224)
im = np.full((*o.shape, 4), 255, np.uint8); im[..., 3] = (o * 255).round(); cv2.imwrite(out, im)
