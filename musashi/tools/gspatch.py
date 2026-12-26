#!/usr/bin/env python3
"""Copy of a PS2X_PGS_RECORD stream with selected GS register writes rewritten (A+D and PACKED PRIM).
usage: gspatch.py in.bin out.bin addr:old:new [...]   (hex; addr 0 = PRIM)"""
import struct, sys

src, dst = sys.argv[1], sys.argv[2]
rules = {}
for r in sys.argv[3:]:
    a, o, n = (int(x, 16) for x in r.split(':'))
    rules[(a, o)] = n
d = bytearray(open(src, 'rb').read())
st = {p: dict(left=0, flg=0, nreg=0, regs=0, reg=0) for p in range(4)}
hits = {}
off = 0
while off + 16 <= len(d):
    kind, p = d[off], d[off + 1]
    size = struct.unpack_from('<I', d, off + 4)[0]
    base = off + 16
    off += 16 + size
    if off > len(d):
        del d[base - 16:]
        break
    if kind != 0:
        continue
    s = st[p]
    n = size // 16
    q = 0
    while q < n:
        at = base + q * 16
        if s['left'] == 0:
            lo, hi = struct.unpack_from('<QQ', d, at)
            q += 1
            nloop = lo & 0x7fff
            s['flg'] = (lo >> 58) & 3
            s['nreg'] = ((lo >> 60) & 0xf) or 16
            s['regs'] = hi
            s['reg'] = 0
            if (lo >> 46) & 1:
                pr = (lo >> 47) & 0x7ff
                if (0, pr) in rules:
                    lo = (lo & ~(0x7ff << 47)) | (rules[(0, pr)] << 47)
                    struct.pack_into('<Q', d, at, lo)
                    hits[(0, pr)] = hits.get((0, pr), 0) + 1
            s['left'] = nloop * s['nreg'] if s['flg'] == 0 else ((nloop * s['nreg'] + 1) // 2 if s['flg'] == 1 else nloop)
            continue
        if s['flg'] >= 2:
            take = min(s['left'], n - q)
            q += take
            s['left'] -= take
            continue
        lo, hi = struct.unpack_from('<QQ', d, at)
        q += 1
        s['left'] -= 1
        if s['flg'] == 0:
            r = (s['regs'] >> (4 * s['reg'])) & 0xf
            s['reg'] = (s['reg'] + 1) % s['nreg']
            key = None
            if r == 0xe:
                key = (hi & 0xff, lo)
            elif r == 0:
                key = (0, lo & 0x7ff)
            if key in rules:
                if r == 0xe:
                    struct.pack_into('<Q', d, at, rules[key])
                else:
                    struct.pack_into('<Q', d, at, (lo & ~0x7ff) | rules[key])
                hits[key] = hits.get(key, 0) + 1
        else:
            s['reg'] = (s['reg'] + 2) % s['nreg']
open(dst, 'wb').write(d)
print({('%x:%x' % k): v for k, v in hits.items()})
