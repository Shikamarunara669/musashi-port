#!/usr/bin/env python3
"""Decodes texture dumps (<id>.tex, written with PGS_TEX_DUMP) to RGBA. Alpha stays as the PS2 has it (128 = opaque)."""
import struct, sys, os, glob
import numpy as np

def load(path):
    d = open(path, 'rb').read()
    h = struct.unpack('<16I', d[:64])
    psm, w, hh, tw, th, levels, csa, wms, wmt = h[1:10]
    n, pn = h[12], h[13]
    px = np.frombuffer(d, np.uint8, n, 64)
    pal = np.frombuffer(d, np.uint8, pn, 64 + n).reshape(-1, 4) if pn else None
    info = dict(psm=psm, w=w, h=hh, tw=tw, th=th, levels=levels, wms=wms, wmt=wmt)
    if psm in (0x13, 0x14):
        stride = 16 if len(pal) >= 256 else 8
        if psm == 0x13:
            idx = px[:w * hh].reshape(hh, w).astype(np.int32)
            x = (idx & 7) + np.where(idx & 16, 8, 0); y = ((idx & 0xE0) >> 4) + np.where(idx & 8, 1, 0)
        else:
            b = px[:w * hh // 2]
            idx = np.stack([b & 15, b >> 4], 1).reshape(hh, w).astype(np.int32)
            x = idx & 7; y = idx >> 3
        rgba = pal[np.minimum(y * stride + x, len(pal) - 1)]
    elif psm == 0:
        rgba = px[:w * hh * 4].reshape(hh, w, 4)
    else:
        return info, None
    return info, rgba.copy()

if __name__ == '__main__':
    from PIL import Image
    src, dst = sys.argv[1:3]; os.makedirs(dst, exist_ok=True)
    for f in sorted(glob.glob(src + '/*.tex')):
        info, a = load(f)
        if a is None: print('skip', f, info); continue
        Image.fromarray(a, 'RGBA').save(f"{dst}/{os.path.basename(f)[:-4]}.png")
