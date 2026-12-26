#!/usr/bin/env python3
"""pack_merge.py <old.pak> <out.pak> <changed.pak>... : textures of the later packs replace those of the first."""
import sys, struct
old, out, *new = sys.argv[1:]; E = {}
for p in [old] + new:
    f = open(p, 'rb'); mg, v, n, ns = struct.unpack('<4I', f.read(16)); assert mg == 0x4b505854 and v == 1
    ix = [struct.unpack('<QQIHHBBBBI', f.read(32)) for _ in range(n)]; sg = f.read(4 * ns); rep = 0
    st = sorted(e[9] for e in ix) + [ns]; nxt = dict(zip(st, st[1:]))
    for e in ix:
        k = nxt[e[9]] - e[9]; rep += e[0] in E; E[e[0]] = (e, p, sg[4 * e[9]:4 * (e[9] + k)]); assert len(E[e[0]][2]) == 4 * k
    print(p, n, 'textures, replaces', rep)
L = [E[k] for k in sorted(E)]; ns = sum(len(x[2]) // 4 for x in L); off = 16 + 32 * len(L) + 4 * ns; so = 0; F = {}
with open(out, 'wb') as o:
    o.write(struct.pack('<4I', 0x4b505854, 1, len(L), ns))
    for e, p, s in L: o.write(struct.pack('<QQIHHBBBBI', e[0], off, *e[2:9], so)); off += e[2]; so += len(s) // 4
    for e, p, s in L: o.write(s)
    for e, p, s in L:
        f = F.setdefault(p, open(p, 'rb') if p not in F else None); f.seek(e[1]); d = f.read(e[2]); assert len(d) == e[2]; o.write(d)
    assert o.tell() == off
print(out, len(L), off)
