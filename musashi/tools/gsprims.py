#!/usr/bin/env python3
"""Primitive coverage statistics for a range of vsyncs in a PS2X_PGS_RECORD stream.
usage: gsprims.py stream.bin first_vsync count"""
import struct, sys, collections

path, first, count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
d = open(path, 'rb').read()
regs = {}
st = {p: dict(left=0, flg=0, nreg=0, regs=0, reg=0) for p in range(4)}
vs = 0
verts = []
by_type = collections.Counter()
area_type = collections.Counter()
area_tex = collections.Counter()
cnt_tex = collections.Counter()
area_state = collections.Counter()
cnt_state = collections.Counter()
sizes = collections.Counter()
total_area = 0

def clip_area(pts):
    def clip(poly, inside, inter):
        out = []
        for i in range(len(poly)):
            a, b = poly[i - 1], poly[i]
            ia, ib = inside(a), inside(b)
            if ib:
                if not ia:
                    out.append(inter(a, b))
                out.append(b)
            elif ia:
                out.append(inter(a, b))
        return out
    def ix(x0):
        return lambda a, b: (x0, a[1] + (b[1] - a[1]) * (x0 - a[0]) / (b[0] - a[0]))
    def iy(y0):
        return lambda a, b: (a[0] + (b[0] - a[0]) * (y0 - a[1]) / (b[1] - a[1]), y0)
    p = pts
    p = clip(p, lambda q: q[0] >= 0, ix(0.0))
    if p: p = clip(p, lambda q: q[0] <= 512, ix(512.0))
    if p: p = clip(p, lambda q: q[1] >= 0, iy(0.0))
    if p: p = clip(p, lambda q: q[1] <= 448, iy(448.0))
    if len(p) < 3:
        return 0.0
    a = 0.0
    for i in range(len(p)):
        a += p[i - 1][0] * p[i][1] - p[i][0] * p[i - 1][1]
    return abs(a) * 0.5

def live():
    return first <= vs < first + count

def kick(xyz_lo, packed, draw=True):
    global total_area
    prim = regs.get(0, 0)
    ctx = (prim >> 9) & 1
    t = prim & 7
    if packed:
        x = xyz_lo & 0xffff
        y = (xyz_lo >> 32) & 0xffff
    else:
        x = xyz_lo & 0xffff
        y = (xyz_lo >> 16) & 0xffff
    off = regs.get(0x18 + ctx, 0)
    x = (x - (off & 0xffff)) / 16.0
    y = (y - ((off >> 32) & 0xffff)) / 16.0
    verts.append((x, y))
    need = {6: 2, 3: 3, 4: 3, 5: 3, 0: 1, 1: 2, 2: 2}.get(t, 3)
    if len(verts) < need or not draw:
        if t == 6 and not draw and len(verts) >= 2:
            verts.clear()
        return
    if t == 6:
        (x0, y0), (x1, y1) = verts[-2], verts[-1]
        bw = max(0.0, min(512.0, max(x0, x1)) - max(0.0, min(x0, x1)))
        bh = max(0.0, min(448.0, max(y0, y1)) - max(0.0, min(y0, y1)))
        a = bw * bh
        verts.clear()
    elif t in (3, 4, 5):
        (x0, y0), (x1, y1), (x2, y2) = verts[-3], verts[-2], verts[-1]
        a = clip_area([(x0, y0), (x1, y1), (x2, y2)])
        if t == 3:
            verts.clear()
        elif t == 5:
            verts[:] = [verts[0], verts[-1]] if len(verts) > 2 else verts
    else:
        a = 0
        verts.clear()
    tex0 = regs.get(0x06 + ctx, 0)
    alpha = regs.get(0x42 + ctx, 0)
    key = 'prim=%x tbp=%x tw=%d th=%d psm=%x cbp=%x alpha=%x frame=%x tex1=%x' % (prim & 0x7ff, tex0 & 0x3fff, 1 << ((tex0 >> 26) & 15),
            1 << ((tex0 >> 30) & 15), (tex0 >> 20) & 0x3f, (tex0 >> 37) & 0x3fff, alpha, regs.get(0x4c + ctx, 0), regs.get(0x14 + ctx, 0))
    if live():
        by_type[t] += 1
        area_type[t] += a
        total_area += a
        area_tex[tex0 & 0x3fff] += a
        cnt_tex[tex0 & 0x3fff] += 1
        area_state[key] += a
        cnt_state[key] += 1
        b = 0 if a < 1 else (1 if a < 64 else (2 if a < 1024 else (3 if a < 16384 else 4)))
        sizes[b] += 1

off = 0
while off + 16 <= len(d):
    kind, p = d[off], d[off + 1]
    size = struct.unpack_from('<I', d, off + 4)[0]
    value = struct.unpack_from('<Q', d, off + 8)[0]
    reg = d[off + 2]
    pl = d[off + 16: off + 16 + size]
    off += 16 + size
    if kind == 3:
        vs += 1
        if vs >= first + count:
            break
        continue
    if kind == 1:
        regs[reg] = value
        if reg == 0:
            verts.clear()
        if reg in (4, 5, 0xc, 0xd):
            kick(value, False, reg in (4, 5))
        continue
    if kind != 0:
        continue
    s = st[p]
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
                regs[0] = (lo >> 47) & 0x7ff
                verts.clear()
            s['left'] = nloop * s['nreg'] if s['flg'] == 0 else ((nloop * s['nreg'] + 1) // 2 if s['flg'] == 1 else nloop)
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
            if r == 0xe:
                a = hi & 0xff
                regs[a] = lo
                if a == 0:
                    verts.clear()
                if a in (4, 5, 0xc, 0xd):
                    kick(lo, False, a in (4, 5))
            elif r == 0:
                regs[0] = lo
                verts.clear()
            elif r in (4, 5, 0xc, 0xd):
                kick(lo, True, r in (4, 5) and not ((hi >> 47) & 1))
            elif r == 0xf:
                pass
            else:
                regs[r] = lo
        else:
            for v in (lo, hi):
                r = (s['regs'] >> (4 * s['reg'])) & 0xf
                s['reg'] = (s['reg'] + 1) % s['nreg']
                regs[r] = v
                if r in (4, 5, 0xc, 0xd):
                    kick(v, False, r in (4, 5))
print('vsyncs %d..%d: prims by type %s' % (first, first + count, dict(by_type)))
print('area by type (pixels/frame):', {k: int(v / count) for k, v in area_type.items()}, ' total/frame %d = %.1f screens' % (total_area / count, total_area / count / (512 * 448)))
print('size buckets (<1,<64,<1k,<16k,>=16k px):', [sizes[i] // count for i in range(5)])
print('top states by area/frame:')
for k, v in area_state.most_common(15):
    print('  %8d px %5d prims  %s' % (v / count, cnt_state[k] / count, k))
print('distinct tbp', len(cnt_tex))
