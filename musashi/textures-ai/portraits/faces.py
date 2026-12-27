"""Copies the 96 x 96 portraits out of the player's own disc image into textures-ai\\faces (faces.zip + list.txt). Reads only; sends nothing."""
import mmap, os, re, struct, sys, hashlib, zipfile, time
here = os.path.dirname(os.path.abspath(__file__)); game = os.path.join(here, '..', '..', 'game')
def expand(src, limit):
    out = bytearray(); ring = bytearray(256); r = 1; pos = 0; n = len(src) * 8
    def bits(k):
        nonlocal pos
        b = pos >> 3; v = int.from_bytes(src[b:b + 3].ljust(3, b'\0'), 'big') >> (24 - (pos & 7) - k) & ((1 << k) - 1); pos += k; return v
    while pos + 9 <= n and len(out) < limit:
        if bits(1): c = bits(8); ring[r] = c; out.append(c); r = (r + 1) & 255
        else:
            o = bits(8)
            if o == 0: break
            for _ in range(bits(4) + 2): c = ring[o & 255]; ring[r] = c; out.append(c); r = (r + 1) & 255; o += 1
    return bytes(out)
def main(log):
    iso = [f for f in os.listdir(game) if f.lower().endswith('.iso')][0]; t0 = time.time()
    fh = open(os.path.join(game, iso), 'rb'); m = mmap.mmap(fh.fileno(), 0, access=mmap.ACCESS_READ); N = len(m)
    NAME = re.compile(rb'[\x21-\x7e][\x20-\x7e]{0,15}\0*$'); seen = {}; done = set(); z = zipfile.ZipFile(os.path.join(here, 'faces.zip'), 'w', zipfile.ZIP_DEFLATED); tables = 0; allp = []
    for base in range(0, N - 2048, 2048):
        p = base; k = 0
        while p + 48 <= N:
            name = m[p:p + 16]
            if not name[0] or not NAME.match(name): break
            size, i, par, typ, ns, off, flag, zero = struct.unpack_from('<8I', m, p + 16)
            if zero or flag > 1 or typ > 0xff or ns > 0x8000 or size > 0x4000000 or base + (off + ns) * 2048 > N: break
            k += 1; p += 48
            if not ns or not size: continue
            key = (name, size, typ)
            if key in seen: seen[key][0] += 1; continue
            a = base + off * 2048; head = expand(m[a:a + 256], 64) if flag else m[a:a + 64]
            seen[key] = [1, i, par, flag, head[:32].hex(), base, off]
            if typ in (12, 15) and name[:2] == b'ME':
                raw = m[a:a + ns * 2048]; d = b''.join(expand(raw[q:q + 4096], 1 << 20) for q in range(0, len(raw), 4096))[:size] if flag else raw[:size]
                q = d.find(b'TIM2'); nr = 0
                while q >= 0:
                    if q + 64 < len(d):
                        tot, clut, img = struct.unpack_from('<3I', d, q + 16); w, hh = struct.unpack_from('<HH', d, q + 36); fmt = d[q + 35]
                        allp.append((name.rstrip(b'\0').decode(), nr, w, hh, fmt, tot))
                        if (w, hh) == (96, 96) or name[:4] == b'ME21':
                            t = d[q:q + 16 + tot]; h = hashlib.md5(t).hexdigest()
                            if h not in done: done.add(h); z.writestr('%s_%03d_%s.tm2' % (name.rstrip(b'\0').decode(), nr, h[:6]), t)
                    nr += 1; q = d.find(b'TIM2', q + 4)
        tables += k > 0
    z.close()
    with open(os.path.join(here, 'list.txt'), 'w') as f:
        for (n, s, t), v in seen.items(): f.write('\t'.join(map(str, [n.rstrip(b'\0').decode(), s, t] + v)) + '\n')
    with open(os.path.join(here, 'pictures.txt'), 'w') as f:
        for t in allp: f.write('\t'.join(map(str, t)) + '\n')
    log('done', tables, 'tables', len(seen), 'files', len(done), 'portraits', round(time.time() - t0), 's')
def log(*a):
    s = ' '.join(map(str, a)); print(s); open(os.path.join(here, 'faces.log'), 'a').write(s + '\n')
try: main(log)
except BaseException as e:
    import traceback; log(traceback.format_exc())
