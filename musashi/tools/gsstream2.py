#!/usr/bin/env python3
"""Reads a PS2X_PGS_RECORD stream and walks the GIF data like the GS would, reporting transfers and the
first signs of a desynchronised stream (invalid PSMs, absurd tags)."""
import struct, sys

VALID_PSM = {0, 1, 2, 10, 19, 20, 27, 36, 44, 48, 49, 50, 58}
KIND = {0: 'Gif', 1: 'Reg', 2: 'Fifo', 3: 'Vsync', 4: 'Stop'}

def main(path, limit=40):
    data = open(path, 'rb').read()
    off = 0
    paths = {p: dict(nloop=0, loop=0, reg=0, flg=0, nreg=0, regs=0) for p in range(4)}
    regs = {}
    n = 0
    bad = 0
    vsyncs = 0
    image_left = {p: 0 for p in range(4)}
    trx = []
    hist={}; fr={}; prims={}; flg={}
    def write_reg(src, addr, val):
        nonlocal bad
        regs[addr] = val
        if addr in (0x4c,0x4d,0x18,0x19): fr[(addr,val)]=fr.get((addr,val),0)+1
        if addr==0: prims[val&7]=prims.get(val&7,0)+1
        if addr == 0x53:
            bb = regs.get(0x50, 0); pos = regs.get(0x51, 0); rg = regs.get(0x52, 0)
            dbp = bb >> 32 & 0x3FFF; dbw = bb >> 48 & 0x3F; dpsm = bb >> 56 & 0x3F
            sbp = bb & 0x3FFF; sbw = bb >> 16 & 0x3F; spsm = bb >> 24 & 0x3F
            rrw = rg & 0xFFF; rrh = rg >> 32 & 0xFFF; xdir = val & 3
            ok = (dpsm in VALID_PSM) and (spsm in VALID_PSM or xdir == 0)
            trx.append((n, src, xdir, dbp, dbw, dpsm, sbp, sbw, spsm, rrw, rrh, ok))
            if not ok:
                bad += 1
    while off + 16 <= len(data):
        kind, path, reg, _ = data[off:off + 4]
        size, = struct.unpack_from('<I', data, off + 4)
        value, = struct.unpack_from('<Q', data, off + 8)
        payload = data[off + 16: off + 16 + size]
        off += 16 + size
        n += 1
        if kind == 3:
            vsyncs += 1
            continue
        if kind == 1:
            write_reg('reg', reg, value)
            continue
        if kind != 0:
            continue
        st = paths[path]
        q = [payload[i:i + 16] for i in range(0, len(payload) - len(payload) % 16, 16)]
        i = 0
        while i < len(q):
            if st['loop'] >= st['nloop'] and image_left[path] == 0:
                lo, hi = struct.unpack('<QQ', q[i])
                st['nloop'] = lo & 0x7FFF
                st['flg'] = lo >> 58 & 3
                k=(path,st['flg'],lo>>46&1, (lo>>47)&0x7ff if lo>>46&1 else -1); flg[k]=flg.get(k,0)+1
                st['nreg'] = (lo >> 60 & 0xF) or 16
                st['regs'] = hi
                st['loop'] = 0
                st['reg'] = 0
                i += 1
                if st['flg'] >= 2:
                    image_left[path] = st['nloop']
                    st['loop'] = st['nloop']
                continue
            if image_left[path]:
                take = min(image_left[path], len(q) - i)
                image_left[path] -= take
                i += take
                continue
            if st['flg'] == 0:
                r = st['regs'] >> (4 * st['reg']) & 0xF
                hist[r]=hist.get(r,0)+1
                if r == 0xE:
                    v, a = struct.unpack('<QQ', q[i])
                    write_reg('gif%d' % path, a & 0xFF, v)
                st['reg'] += 1
                if st['reg'] == st['nreg']:
                    st['reg'] = 0
                    st['loop'] += 1
                i += 1
            else:  # REGLIST: two 64-bit registers per qword (data registers, no A+D)
                for _ in range(2):
                    st['reg'] += 1
                    if st['reg'] == st['nreg']:
                        st['reg'] = 0
                        st['loop'] += 1
                        if st['loop'] == st['nloop']:
                            break
                i += 1
    print('records', n, 'vsyncs', vsyncs, 'transfers', len(trx), 'bad transfers', bad)
    print('packed reg hist',hist); print('prims',prims); print('tags',sorted(flg.items(),key=lambda x:-x[1])[:15])
    for k,v in sorted(fr.items(),key=lambda x:-x[1])[:20]: print(hex(k[0]),hex(k[1]),v)
    shown = 0
    for t in trx:
        if not t[-1] or shown < 5:
            print('rec#%d %s dir=%d dbp=%x dbw=%d dpsm=%d sbp=%x sbw=%d spsm=%d %dx%d ok=%s' % t)
            shown += 1
            if shown > limit:
                break

if __name__ == '__main__':
    main(sys.argv[1])
