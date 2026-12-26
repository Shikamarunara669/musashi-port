#!/usr/bin/env python3
"""Loads raw SNR1 modules (console/dlls/*.snr1) the way the game's SN Systems loader does: placed at a header address,
local relocations moved, imports resolved against the main program's export table (12-byte entries: name, value, info)."""
import struct
def exports(ram, probe=b'ExpandData__FPUcT0'):
    """name -> value of the main program, found from one known symbol in a RAM image."""
    p = ram.index(probe + b'\0'); q = ram.index(struct.pack('<I', p))
    ok = lambda a: 0x100000 <= struct.unpack_from('<I', ram, a)[0] < 0x500000
    s = q
    while ok(s - 12): s -= 12
    out = {}
    while ok(s):
        n, v, i = struct.unpack_from('<3I', ram, s)
        z = ram.index(b'\0', n)
        out[ram[n:z].decode('latin1')] = v
        s += 12
    return out
def link(raw, hdr, exp):
    m = bytearray(raw); f = list(struct.unpack_from('<12I', m, 0)); assert m[:4] == b'SNR1'
    rd = lambda a: struct.unpack_from('<I', m, a)[0]
    def wr(a, v): struct.pack_into('<I', m, a, v & 0xffffffff)
    st, ns = f[3], f[4]; missing = set()
    def sym(i):
        n, v, inf = struct.unpack_from('<3I', m, st + 12 * i)
        nm = m[n:m.index(b'\0', n)].decode('latin1')
        if v == 0:
            if nm not in exp: missing.add(nm); return 0
            return exp[nm]
        return v + hdr
    jal0 = []
    raws = [struct.unpack_from('<3I', raw, f[1] + 12 * k) for k in range(f[2])]
    for a, t, v in raws:
        typ, s = t & 255, t >> 8
        S = hdr if s == 0 else sym(s)
        w = rd(a)
        if s == 0:
            if typ == 2: wr(a, hdr + v)
            elif typ == 4: wr(a, (w & 0xfc000000) | (((hdr + v) >> 2) & 0x3ffffff))
            elif typ == 5: wr(a, (w & 0xffff0000) | (((hdr + v + 0x8000) >> 16) & 0xffff))
            elif typ == 6: wr(a, (w & 0xffff0000) | ((hdr + v) & 0xffff))
            else: raise SystemExit('type %d' % typ)
        else:
            if typ == 2: wr(a, S + v)
            elif typ == 4: wr(a, (w & 0xfc000000) | (((S + v) >> 2) & 0x3ffffff))
            elif typ == 5: wr(a, (w & 0xffff0000) | (((S + v + 0x8000) >> 16) & 0xffff))
            elif typ == 6: wr(a, (w & 0xffff0000) | ((S + v) & 0xffff))
            else: raise SystemExit('type %d' % typ)
    for k in (1, 3, 5, 6, 7, 8):
        if f[k]: wr(4 * k, f[k] + hdr)
    return bytes(m), missing
