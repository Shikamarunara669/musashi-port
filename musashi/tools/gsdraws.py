#!/usr/bin/env python3
"""Lists the draw states used in the last frames of a PS2X_PGS_RECORD stream.
usage: gsdraws.py stream.bin [frames_from_end=2]"""
import struct, sys, collections

path = sys.argv[1]
nlast = int(sys.argv[2]) if len(sys.argv) > 2 else 2
d = open(path, 'rb').read()
# vsync record offsets
recs = []
off = 0
while off + 16 <= len(d):
    size = struct.unpack_from('<I', d, off + 4)[0]
    recs.append((off, d[off], d[off + 1], d[off + 2], size, struct.unpack_from('<Q', d, off + 8)[0]))
    off += 16 + size
vs = [i for i, r in enumerate(recs) if r[1] == 3]
start = vs[-1 - nlast]
end = vs[-1]
regs = {}
st = {p: dict(left=0, flg=0, nreg=0, regs=0, reg=0, img=0) for p in range(4)}
draws = collections.Counter()
NAMES = {0: 'PRIM', 1: 'RGBAQ', 2: 'ST', 3: 'UV', 4: 'XYZF2', 5: 'XYZ2', 6: 'TEX0_1', 7: 'TEX0_2', 8: 'CLAMP_1', 9: 'CLAMP_2',
         0xa: 'FOG', 0xc: 'XYZF3', 0xd: 'XYZ3'}

def kick(src):
    prim = regs.get(0, 0)
    ctx = (prim >> 9) & 1
    key = ('ctx%d' % ctx, 'prim=%x' % (prim & 0x7ff), 'frame=%x' % regs.get(0x4c + ctx, 0), 'tex0=%x' % regs.get(0x06 + ctx, 0),
           'alpha=%x' % regs.get(0x42 + ctx, 0), 'test=%x' % regs.get(0x47 + ctx, 0), 'zbuf=%x' % regs.get(0x4e + ctx, 0),
           'fba=%x' % regs.get(0x4a + ctx, 0), 'texa=%x' % regs.get(0x3b, 0), 'scis=%x' % regs.get(0x40 + ctx, 0),
           'pabe=%x' % regs.get(0x49, 0), 'dthe=%x' % regs.get(0x45, 0), 'colclamp=%x' % regs.get(0x46, 0), src)
    draws[key] += 1

def write(addr, val, src, live):
    regs[addr] = val
    if live and addr in (0x04, 0x05):
        kick(src)

for i in range(len(recs)):
    off, kind, p, reg, size, value = recs[i]
    live = start <= i < end
    if kind == 1:
        write(reg, value, 'reg', live)
        continue
    if kind != 0:
        continue
    s = st[p]
    pl = d[off + 16: off + 16 + size]
    q = 0
    n = len(pl) // 16
    while q < n:
        if s['left'] == 0:
            lo, hi = struct.unpack_from('<QQ', pl, q * 16)
            q += 1
            nloop = lo & 0x7fff
            s['flg'] = (lo >> 58) & 3
            s['nreg'] = ((lo >> 60) & 0xf) or 16
            s['regs'] = hi
            s['reg'] = 0
            if (lo >> 46) & 1:
                write(0, (lo >> 47) & 0x7ff, 'path%d' % p, False)
            if s['flg'] == 0:
                s['left'] = nloop * s['nreg']
            elif s['flg'] == 1:
                s['left'] = (nloop * s['nreg'] + 1) // 2
            else:
                s['left'] = nloop
            continue
        if s['flg'] >= 2:
            take = min(s['left'], n - q)
            q += take
            s['left'] -= take
            continue
        lo, hi = struct.unpack_from('<QQ', pl, q * 16)
        q += 1
        s['left'] -= 1
        if s['flg'] == 0:
            r = (s['regs'] >> (4 * s['reg'])) & 0xf
            s['reg'] = (s['reg'] + 1) % s['nreg']
            src = 'path%d' % p
            if r == 0xe:
                write(hi & 0xff, lo, src, live)
            elif r == 0:
                write(0, lo, src, live)
            elif r in (4, 5, 0xc, 0xd):
                write(4 if r in (4, 0xc) else 5, lo, src, live and r in (4, 5))
            elif r == 0xf:
                pass
            else:
                regs[r] = lo
        else:
            # REGLIST: two registers per qword
            for v in (lo, hi):
                r = (s['regs'] >> (4 * s['reg'])) & 0xf
                s['reg'] = (s['reg'] + 1) % s['nreg']
                write(r, v, 'path%d' % p, live)
print('frames', nlast, 'draw vertex kicks by state:')
for k, c in draws.most_common(60):
    print('%6d %s' % (c, ' '.join(k)))
