#!/usr/bin/env python3
"""Every SN Systems DLL (.rel, SNR1 module) on the Musashi disc, unpacked: console/dlls/<name>.snr1.
Archives: table of 48-byte records at a sector boundary (name[16], size, id, parent id, type (0x1f = .rel), sectors, sector offset from
the table, compressed flag, 0). Compression (game: ExpandData__FPUcT0, 0x102b08), MSB-first bits: 1 = literal byte;
0 = 8-bit ring position (0 = end) + 4-bit length - 2, 256-byte ring starting at 1. Every 4096 compressed bytes are
a separate block.
usage: extract_dlls.py image.iso console_dir"""
import mmap, os, re, struct, sys, hashlib
def expand(src, limit):
    out = bytearray(); ring = bytearray(256); r = 1; pos = 0
    n = len(src) * 8
    data = src
    def bits(k):
        nonlocal pos
        b = pos >> 3
        v = int.from_bytes(data[b:b + 3].ljust(3, b'\0'), 'big') >> (24 - (pos & 7) - k) & ((1 << k) - 1)
        pos += k
        return v
    while pos + 9 <= n and len(out) <= limit + 32:
        if bits(1):
            c = bits(8); ring[r] = c; out.append(c); r = (r + 1) & 255
        else:
            o = bits(8)
            if o == 0: break
            for _ in range(bits(4) + 2):
                c = ring[o & 255]; ring[r] = c; out.append(c); r = (r + 1) & 255; o += 1
    return bytes(out)
if __name__ == '__main__':
    fh = open(sys.argv[1], 'rb'); m = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ)
    od = os.path.join(sys.argv[2], 'dlls'); os.makedirs(od, exist_ok=True)
    NAME = re.compile(rb'[\x20-\x7e]{1,16}\0*$'); seen = {}
    # names are cut at 16 characters: FlyingMachine.rel is stored as "FlyingMachine.re"
    for x in re.finditer(rb'[A-Za-z0-9_]{3,12}\.rel|(?<![A-Za-z0-9_])[A-Za-z0-9_]{13}\.re(?![A-Za-z])|(?<![A-Za-z0-9_])[A-Za-z0-9_]{14}\.r(?![A-Za-z])|(?<![A-Za-z0-9_])Boss[A-Za-z0-9_]{12}', m):
        p = x.start()
        if p % 16: continue
        size, _, _, typ, ns, off, flag, zero = struct.unpack_from('<8I', m, p + 16)
        if typ != 0x1f or not size or not ns: continue
        # table start: walk back over records to the sector boundary where they begin
        q = p
        while q >= 48 and NAME.match(m[q - 48:q - 32]) and struct.unpack_from('<I', m, q - 4)[0] == 0: q -= 48
        name = x.group().decode().rsplit('.', 1)[0].replace('BossVolcanicMast', 'BossVolcanicMaster')
        for base in dict.fromkeys([q, q & ~0x7ff]):
            if base % 0x800: continue
            a = base + off * 0x800
            raw = m[a:a + ns * 0x800]
            mod = b''.join(expand(raw[k:k + 0x1000], size) for k in range(0, len(raw), 0x1000)) if flag else raw[:size]
            if mod[:4] == b'SNR1' and len(mod) >= size:
                h = hashlib.md5(mod[:size]).hexdigest()
                seen.setdefault(name, {}).setdefault(h, [0, mod[:size]])[0] += 1
                break
        else:
            seen.setdefault(name, {}).setdefault('FAILED', [0, b''])[0] += 1
    for n, v in sorted(seen.items()):
        ok = [(h, c, d) for h, (c, d) in v.items() if h != 'FAILED']
        for i, (h, c, d) in enumerate(ok):
            open(os.path.join(od, n + ('' if i == 0 else '_v%d' % (i + 1)) + '.snr1'), 'wb').write(d)
        print('%-14s variants %d copies %s failed %d size %s' % (n, len(ok), [c for _, c, _ in ok], v.get('FAILED', [0])[0], [len(d) for *_, d in ok]))
