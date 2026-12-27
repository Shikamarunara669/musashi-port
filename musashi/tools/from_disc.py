#!/usr/bin/env python3
"""Your own disc image -> all the game code the port is built from. Nothing of it may be shared: it is made from the game.

  python3 musashi/tools/from_disc.py "Musashi.iso" --recomp <ps2_recomp> [--work DIR] [--keep]

Takes the USA disc (SLUS-20983) only. Writes
  ps2xRuntime/src/runner/*.cpp, ps2xRuntime/include/ps2_recompiled_*.h   the main program
  ps2xRuntime/src/dlls/dll_*.cpp                                         the 24 modules (areas, bosses, menu ...)
  ps2xRuntime/src/lib/vu/vu0c_*.inc, vu1c_*.inc                          the vector unit programs
Needs Python 3.8 or newer, nothing else. About 5 GB free in the work folder; it is removed at the end (not with --keep)."""
import argparse, concurrent.futures, filecmp, gzip, os, re, shutil, struct, subprocess, sys, time, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); REPO = os.path.dirname(os.path.dirname(HERE))
from dll_build import unpack
CRC = 0xA89BA77C   # SLUS_209.83

def iso_file(path, name):
    """One file of the image's root folder (ISO 9660)."""
    with open(path, 'rb') as f:
        f.seek(16 * 2048); d = f.read(2048)
        if d[1:6] != b'CD001': sys.exit('This is not a disc image (.iso with 2048 bytes per sector): ' + path)
        lba, size = struct.unpack_from('<I', d, 158)[0], struct.unpack_from('<I', d, 166)[0]
        f.seek(lba * 2048); d = f.read(size); p = 0
        while p < size:
            n = d[p]
            if not n: p = (p // 2048 + 1) * 2048; continue
            if d[p + 33:p + 33 + d[p + 32]].split(b';')[0] == name.encode():
                f.seek(struct.unpack_from('<I', d, p + 2)[0] * 2048); return f.read(struct.unpack_from('<I', d, p + 10)[0])
            p += n
    return None

def ram_image(elf):
    """The program as it lies in the console's memory."""
    ram = bytearray(32 << 20); off = struct.unpack_from('<I', elf, 28)[0]
    for i in range(struct.unpack_from('<H', elf, 44)[0]):
        t, o, v, _, n = struct.unpack_from('<5I', elf, off + 32 * i)
        if t == 1: ram[v:v + n] = elf[o:o + n]
    return bytes(ram)

def vu_images(elf):
    """The three vector unit programs, from the packets that load them (VIF code MPG = 0x4A, count, address; NOPs between)."""
    def load(p, img):
        while True:
            w = struct.unpack_from('<I', elf, p)[0]; p += 4
            if w == 0: continue
            if w >> 24 != 0x4a: return bytes(img)
            n = ((w >> 16 & 255) or 256) * 8; a = (w & 0xffff) * 8; img[a:a + n] = elf[p:p + n]; p += n
    a = load(0x1e753c, bytearray(4096)); b = load(0x1e7f7c, bytearray(16384))
    return a, b, load(0x1ebadc, bytearray(b))   # the third is loaded over the second

def fnv(d):
    h = 1469598103934665603
    for c in d: h = ((h ^ c) * 1099511628211) & 0xffffffffffffffff
    return '%016x' % h

def put_file(src, dst):   # an unchanged file keeps its date: nothing is compiled twice
    if not (os.path.exists(dst) and filecmp.cmp(src, dst, False)): shutil.copyfile(src, dst)

def put_text(t, dst):
    try:
        with open(dst, encoding='utf-8', newline='') as f:
            if f.read() == t: return
    except OSError: pass
    with open(dst, 'w', encoding='utf-8', newline='') as f: f.write(t)

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('iso'); ap.add_argument('--recomp', required=True); ap.add_argument('--work', default=os.path.join(REPO, 'out', 'from_disc')); ap.add_argument('--keep', action='store_true'); ap.add_argument('--to', help='write the code into this folder instead of ps2xRuntime')
    o = ap.parse_args(argv); t0 = time.time(); W = os.path.abspath(o.work); recomp = os.path.abspath(o.recomp)
    if not os.path.isfile(recomp) and os.path.isfile(recomp + '.exe'): recomp += '.exe'
    if not os.path.isfile(recomp): sys.exit('ps2_recomp not found: ' + recomp)
    say = lambda s: print('[%4d s] %s' % (time.time() - t0, s), flush=True)
    elf = iso_file(o.iso, 'SLUS_209.83')
    if elf is None: sys.exit('SLUS_209.83 is not on this disc: the American version (SLUS-20983) is needed.')
    if zlib.crc32(elf) != CRC: sys.exit('SLUS_209.83 on this disc is damaged or changed (CRC %08X, expected %08X).' % (zlib.crc32(elf), CRC))
    say('disc is right')
    os.environ['PYTHONUTF8'] = '1'; os.environ['PYTHONDONTWRITEBYTECODE'] = '1'
    # The table of functions is in the repository as an empty stand-in: git must not offer the real one for a commit.
    if not o.to and shutil.which('git'): subprocess.call(['git', '-C', REPO, 'update-index', '--skip-worktree', 'ps2xRuntime/src/runner/register_functions.cpp'], stderr=subprocess.DEVNULL)
    shutil.rmtree(W, True)
    for d in ('disc', 'tools', 'output', 'loading2'): os.makedirs(os.path.join(W, d))
    P = lambda *a: os.path.join(W, *a); cfg = os.path.join(REPO, 'musashi', 'config'); fwd = W.replace('\\', '/')
    open(P('disc', 'SLUS_209.83'), 'wb').write(elf); open(P('loading2', 'ramdump_fogroid.bin'), 'wb').write(ram_image(elf))
    open(P('functions.csv'), 'wb').write(gzip.open(os.path.join(cfg, 'functions.csv.gz')).read())
    shutil.copyfile(os.path.join(HERE, 'add_overlay.py'), P('tools', 'add_overlay.py'))
    for n in ('SLUS-20983.toml', 'SLUS-20983.dllB.toml'):
        t = open(os.path.join(cfg, n), encoding='utf-8').read().replace('/Users/you/Musashi Port/console', fwd); open(P(n), 'w', encoding='utf-8').write(t)
    def run(toml, log, out, first=0):   # the functions come in one file, functions.pack
        env = dict(os.environ, PS2X_RECOMP_PACK=P(out, 'functions.pack'), PS2X_RECOMP_FROM='%x' % first)
        with open(P(log), 'w') as f: rc = subprocess.call([recomp, P(toml)], stdout=f, stderr=subprocess.STDOUT, env=env)
        if rc: sys.exit('ps2_recomp failed (%d), see %s' % (rc, P(log)))
    R = os.path.abspath(o.to) if o.to else os.path.join(REPO, 'ps2xRuntime'); runner, dlls, vu = (os.path.join(R, 'src', *x) for x in (('runner',), ('dlls',), ('lib', 'vu')))
    [os.makedirs(d, exist_ok=True) for d in (runner, dlls, vu, os.path.join(R, 'include'))]
    say('main program'); run('SLUS-20983.toml', 'main.log', 'output')
    new = set()
    for f, t in unpack(P('output', 'functions.pack')):
        new.add(f)
        if not o.to: put_text(t, os.path.join(runner, f))
    if len(new) < 40000: sys.exit('Only %d files came out, see %s' % (len(new), P('main.log')))
    for f in os.listdir(runner):   # leftovers of an earlier run
        if re.search(r'_0x[0-9a-f]+\.cpp$', f) and f not in new: os.remove(os.path.join(runner, f))
    put_file(P('output', 'register_functions.cpp'), os.path.join(runner, 'register_functions.cpp'))
    if o.to: shutil.move(P('output', 'functions.pack'), os.path.join(runner, 'functions.pack'))
    for f in ('ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h'): put_file(P('output', f), os.path.join(R, 'include', f))
    say('main program done: %d files' % len(new))
    log = open(P('tools.log'), 'w')
    py = lambda *a: subprocess.run([sys.executable, os.path.join(HERE, a[0])] + list(a[1:]), check=True, stdout=subprocess.PIPE, stderr=log, universal_newlines=True).stdout
    py('extract_dlls.py', o.iso, W); runs = int(py('dll_build.py', 'prep', W).split()[-1])
    done = [0]
    def module(k):   # each run has a folder of its own, so several go at the same time
        out = 'outputF%d' % k; toml = 'SLUS-20983.run%d.toml' % k; os.makedirs(P(out)); t = open(P(toml), encoding='utf-8').read().replace('/outputF"', '/%s"' % out); open(P(toml), 'w', encoding='utf-8').write(t)
        run(toml, 'run%d.log' % k, out, 0x1D00000); py('dll_build.py', 'gather', W, str(k), dlls, out); shutil.rmtree(P(out), True); done[0] += 1; say('modules: %d of %d' % (done[0], runs))
    with concurrent.futures.ThreadPoolExecutor(max(1, min(8, (os.cpu_count() or 2)))) as ex: list(ex.map(module, range(runs)))
    py('dll_build.py', 'select', W, os.path.join(runner, 'menudll_b.cpp'))
    say('vector unit programs')
    E1 = {'b28250a155671b4f': '0,240,348,368,708,9d8,e98,ea8,13b0,1688,1ba0,1c38,20a8,2448,2810,2d90,30e8,33e8,3770,3b00',
          'e2b76fbd360e40ff': '0,80,298,818,d88,f68,1300,14a0,1830,1cb8,20a8,2448,2810,2d90,30e8,33e8,3770,3b00'}
    a, b, c = vu_images(elf)
    for img, unit in ((a, 0), (b, 1), (c, 1)):
        h = fnv(img)
        if h != '4738154ad3eccb4e' if not unit else h not in E1: sys.exit('unexpected vector unit program ' + h)
        open(P(h), 'wb').write(img); n = 'vu%dc_%s.inc' % (unit, h)
        py('vu1gen.py', P(h), h, E1[h] if unit else ','.join('%x' % x for x in range(0, 4096, 8)), P(n), *([] if unit else ['--vu0'])); put_file(P(n), os.path.join(vu, n))
    open(P('reg'), 'w').write('''// Compiled VU0 microprograms (musashi/tools/from_disc.py).
#include "vu0c_4738154ad3eccb4e.inc"
#define VU0_COMPILED_TABLE \\
    if (hash == 0x4738154ad3eccb4eull) \\
        return &vu0c_4738154ad3eccb4e::run;
'''); put_file(P('reg'), os.path.join(vu, 'vu0c_registry.inc'))
    log.close()
    if not o.keep: shutil.rmtree(W, True)
    say('done. Now build the program (INSTALL.md).')
if __name__ == '__main__': main()
