#!/usr/bin/env python3
"""The player's own Android app: the empty app that comes with the launcher (no game code in it) + the game library built on this
computer from the player's disc image, signed with a key of the player's own. The launcher's page "Android" calls it; by hand:

  python3 make_apk.py "Musashi.iso" --app <app.apk> --recomp <ps2_recomp> --zig <zig> --sse2neon <sse2neon.h> --home <program's folder> --version <game library version>

Makes the folder <home>/Musashi for Android: the app, the disc image, the HD textures if there are any and a Read me. No Java, no
Android tools: the .apk (a .zip with "APK Signature Scheme v2") is written here. The app holds the game: it is for its owner alone."""
import argparse, hashlib, json, os, secrets, shutil, struct, sys, zipfile, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import make_game
LIB = 'lib/arm64-v8a/libmusashi_game.so'

# ---- a key and its certificate
def prime(bits):
    small = [p for p in range(3, 2000, 2) if all(p % q for q in range(3, int(p ** 0.5) + 1, 2))]
    while True:
        n = secrets.randbits(bits) | (3 << (bits - 2)) | 1
        if any(n % p == 0 for p in small) or n % 65537 == 1: continue
        d = n - 1; s = 0
        while d % 2 == 0: d //= 2; s += 1
        for _ in range(12):
            x = pow(secrets.randbelow(n - 3) + 2, d, n)
            if x in (1, n - 1): continue
            for _ in range(s - 1):
                x = x * x % n
                if x == n - 1: break
            else: break
        else: return n

def der(tag, *parts):
    b = b''.join(parts); n = len(b)
    return bytes([tag]) + (bytes([n]) if n < 128 else (lambda l: bytes([128 | len(l)]) + l)(n.to_bytes((n.bit_length() + 7) // 8, 'big'))) + b
def num(n): return der(2, n.to_bytes(n.bit_length() // 8 + 1, 'big'))
RSA = der(0x30, bytes.fromhex('06092a864886f70d010101'), b'\x05\x00'); RSA_SHA256 = der(0x30, bytes.fromhex('06092a864886f70d01010b'), b'\x05\x00')

def sign(k, data):
    size = (k['n'].bit_length() + 7) // 8; t = bytes.fromhex('3031300d060960864801650304020105000420') + hashlib.sha256(data).digest()
    m = int.from_bytes(b'\x00\x01' + b'\xff' * (size - 3 - len(t)) + b'\x00' + t, 'big')
    a = pow(m, k['d'] % (k['p'] - 1), k['p']); b = pow(m, k['d'] % (k['q'] - 1), k['q'])
    return (b + (a - b) * pow(k['q'], -1, k['p']) % k['p'] * k['q']).to_bytes(size, 'big')

def key(path):
    """Kept: Android takes a newer app over an older one only if both have the same key."""
    if os.path.isfile(path):
        k = {a: int(b, 16) for a, b in json.load(open(path)).items()}
    else:
        p, q = prime(1024), prime(1024); k = {'n': p * q, 'p': p, 'q': q, 'd': pow(65537, -1, (p - 1) * (q - 1)), 'serial': secrets.randbits(63) | 1}
        with open(path + '.part', 'w') as f: json.dump({a: '%x' % b for a, b in k.items()}, f)
        os.replace(path + '.part', path)
    spki = der(0x30, RSA, der(3, b'\x00', der(0x30, num(k['n']), num(65537))))
    name = der(0x30, der(0x31, der(0x30, bytes.fromhex('0603550403'), der(12, b'player'))))
    tbs = der(0x30, der(0xa0, num(2)), num(k['serial']), RSA_SHA256, name, der(0x30, der(0x17, b'250101000000Z'), der(0x18, b'20800101000000Z')), name, spki)
    return k, der(0x30, tbs, RSA_SHA256, der(3, b'\x00', sign(k, tbs))), spki

# ---- the .apk
def write_apk(app, lib, extra, out, k, cert, spki, tell):
    """Everything of the empty app as it is, the library (packed), extra files for the app's folder; then the signature."""
    src = zipfile.ZipFile(app); names = [i for i in src.infolist() if not i.filename.endswith('/') and not i.filename.startswith('META-INF/') and i.filename != 'assets/files.txt' and i.filename not in [LIB] + ['assets/' + n for n, _ in extra]]; table = []
    with open(out + '.part', 'w+b') as f:
        def add(name, method, crc, size, packed, blocks, align=1):
            at = f.tell(); n = name.encode(); pad = -(at + 30 + len(n)) % align
            while 0 < pad < 6: pad += align   # an extra field has a head of its own
            x = struct.pack('<HHH', 0xd935, pad - 4, align) + bytes(pad - 6) if pad else b''
            f.write(struct.pack('<IHHHHHIIIHH', 0x04034b50, 20, 0x800, method, 0, 0x5a21, 0, 0, 0, len(n), len(x)) + n + x); size0 = f.tell()
            c = 0; raw = 0
            for b, plain in blocks:
                f.write(b)
                if crc is None: c = zlib.crc32(plain, c); raw += len(plain)
            if crc is None: crc, size, packed = c, raw, f.tell() - size0
            end = f.tell(); f.seek(at + 14); f.write(struct.pack('<III', crc, packed, size)); f.seek(end)
            table.append(struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 20, 20, 0x800, method, 0, 0x5a21, crc, packed, size, len(n), 0, 0, 0, 0, 0, at) + n)
        def fresh(path, lo, hi):
            z = zlib.compressobj(6, zlib.DEFLATED, -15); total = os.path.getsize(path); got = 0
            with open(path, 'rb') as g:
                while True:
                    b = g.read(4 << 20)
                    if not b: break
                    got += len(b); tell(lo + (hi - lo) * got / total, 'Packing the app'); yield z.compress(b), b
            yield z.flush(), b''
        raw = open(app, 'rb')
        for i in names:
            raw.seek(i.header_offset); h = raw.read(30); raw.seek(sum(struct.unpack_from('<HH', h, 26)), 1)
            data = raw.read(i.compress_size); add(i.filename, i.compress_type, i.CRC, i.file_size, i.compress_size, [(data, b'')], 4 if i.compress_type == 0 else 1)
        raw.close(); add(LIB, 8, None, 0, 0, fresh(lib, 0.95, 0.985))
        files = src.read('assets/files.txt').decode() if 'assets/files.txt' in src.namelist() else ''
        for name, path in extra:
            files = ''.join(l + '\n' for l in files.splitlines() if l.split(' ', 1)[1:] != [name]) + '%d %s\n' % (os.path.getsize(path), name); add('assets/' + name, 8, None, 0, 0, fresh(path, 0.985, 0.985))
        add('assets/files.txt', 0, None, 0, 0, [(files.encode(), files.encode())], 4); src.close()
        # APK Signature Scheme v2: digests over pieces of 1 MB of the files, the list and the end record
        cd = f.tell(); lst = b''.join(table); eocd = struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(table), len(table), len(lst), cd, 0); digests = []
        def chunk(b): digests.append(hashlib.sha256(b'\xa5' + struct.pack('<I', len(b)) + b).digest())
        f.seek(0); left = cd
        while left: b = f.read(min(left, 1 << 20)); left -= len(b); chunk(b)
        for part in (lst, eocd):
            for j in range(0, len(part), 1 << 20): chunk(part[j:j + (1 << 20)])
        top = hashlib.sha256(b'\x5a' + struct.pack('<I', len(digests)) + b''.join(digests)).digest(); lp = lambda b: struct.pack('<I', len(b)) + b
        ALG = struct.pack('<I', 0x0103); signed = lp(lp(ALG + lp(top))) + lp(lp(cert)) + lp(b'')
        v2 = lp(lp(lp(signed) + lp(lp(ALG + lp(sign(k, signed)))) + lp(spki))); pair = struct.pack('<QI', len(v2) + 4, 0x7109871a) + v2; n = len(pair) + 24
        f.seek(cd); f.write(struct.pack('<Q', n) + pair + struct.pack('<Q', n) + b'APK Sig Block 42' + lst + eocd[:16] + struct.pack('<I', cd + n + 8) + eocd[20:])
    os.replace(out + '.part', out)

def put(src, to):
    """A second name for the same file (no space, no time), or a copy."""
    if os.path.exists(to):
        if os.path.getsize(to) == os.path.getsize(src): return
        os.remove(to)
    try: os.link(src, to)
    except OSError: shutil.copyfile(src, to + '.part'); os.replace(to + '.part', to)

README = """MUSASHI ON YOUR ANDROID PHONE OR TABLET

1. Connect the phone to this computer with a USB cable. On the phone, answer "File transfer".
2. Copy this whole folder into the phone's folder "Download". (No cable? A USB stick or a memory card does it too.)
3. On the phone, open Files > Download > Musashi for Android and tap "Musashi.apk".
   Android asks whether that may be installed: allow it. If Play Protect warns: "Install anyway". The app does not come from the store.
4. Open Musashi, tap "Find it for me" and allow access to the files. It finds the disc image by itself.%s
5. When the game runs, the folder in Download can be deleted.

You need: Android 10 or newer, a 64 bit phone with Vulkan 1.1, %.0f GB free while installing. A controller is best; without one there
are buttons on the screen. Slow? Page Video: Internal resolution at its lowest, Upscaling "FSR 3", Frame generation "30 to 60".

If it closes by itself: Android/data/com.ps2x.runner/files/musashi.log says why (visible from the computer).

This app was made from your own disc. It holds the game: it is for you alone, please do not share it.
"""

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); ap.add_argument('iso')
    for a in ('--app', '--recomp', '--zig', '--sse2neon', '--home', '--version'): ap.add_argument(a, required=True)
    ap.add_argument('--jobs', default='0'); o = ap.parse_args(); home = os.path.abspath(o.home); game = os.path.join(home, 'game'); os.makedirs(game, exist_ok=True)
    lib = os.path.join(game, 'android', 'libmusashi_game_%s.so' % o.version); real = make_game.tell
    if not os.path.isfile(lib):
        shutil.rmtree(os.path.dirname(lib), True); make_game.tell = lambda p, t: real(p * 0.95, t); argv = sys.argv
        sys.argv = ['make_game.py', o.iso, '--recomp', o.recomp, '--zig', o.zig, '--sse2neon', o.sse2neon, '--out', lib, '--work', os.path.join(game, 'work-android'), '--target', 'android', '--jobs', o.jobs]
        try: make_game.main()
        finally: sys.argv = argv
    real(0.95, 'Packing the app'); out = os.path.join(home, 'Musashi for Android'); os.makedirs(out, exist_ok=True); k, cert, spki = key(os.path.join(game, 'android.key'))
    pal = os.path.join(home, 'languages.pak'); write_apk(o.app, lib, [('languages.pak', pal)] if os.path.isfile(pal) else [], os.path.join(out, 'Musashi.apk'), k, cert, spki, real)
    real(0.99, 'Putting the disc image beside it'); put(o.iso, os.path.join(out, 'Musashi - Samurai Legend (USA).iso')); hd = False
    for n in ('new.pak.more', 'new.pak'):
        p = os.path.join(home, 'textures', n)
        if os.path.isfile(p): put(p, os.path.join(out, n)); hd = True
    with open(os.path.join(out, 'Read me.txt'), 'w', encoding='utf-8', newline='\r\n' if sys.platform == 'win32' else '\n') as f:
        f.write(README % ('\n   HD textures: press "HD textures" in the app; it finds them in the same folder.' if hd else '', 8 if hd else 5))
    real(1, 'The Android app is ready')
if __name__ == '__main__': main()
