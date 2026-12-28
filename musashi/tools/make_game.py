#!/usr/bin/env python3
"""Your own disc image -> the game library (musashi_game.dll / .so / .dylib) for the launcher without game code.
The launcher calls it during the setup; by hand:

  python3 make_game.py "Musashi.iso" --recomp <ps2_recomp> --zig <zig> --out <file> --work <folder> [--jobs N] [--target <zig target>]

The library is made from the game: it is for the owner of the disc alone. Lines "@ 0.421 text" tell how far it is."""
import argparse, concurrent.futures, os, re, shutil, subprocess, sys, threading, time
HERE = os.path.dirname(os.path.abspath(__file__)); REPO = os.path.dirname(os.path.dirname(HERE)); RT = os.path.join(REPO, 'ps2xRuntime')
sys.path.insert(0, HERE)
import from_disc
UNIT = 2500000   # bytes of source in one piece
ANDROID = 'aarch64-linux-musl'   # --target android: Zig has no Android system files; the game's code needs only a few plain C functions, which the phone's own libc and libm bring

def tell(part, text): sys.__stdout__.write('@ %.4f %s\n' % (part, text)); sys.__stdout__.flush()

def cut(text, start, end):
    i = text.index(start); return text[i:text.index(end, i)]

def headers(G):
    """The game library's own headers, and what it shares with the runtime."""
    shutil.copytree(os.path.join(RT, 'gamelib'), G, dirs_exist_ok=True); inc = os.path.join(RT, 'include')
    for a, b in (('ps2_runtime_macros.h', 'ps2_runtime_macros.h'), ('runtime/ps2_address.h', 'runtime/ps2_address.h')):
        shutil.copyfile(os.path.join(inc, a), os.path.join(G, b))
    for f in ('vu1_compiled_common.h', 'vu1_compiled_v2.h'): shutil.copyfile(os.path.join(RT, 'src', 'lib', 'vu', f), os.path.join(G, f))
    t = open(os.path.join(inc, 'ps2_runtime.h'), encoding='utf-8').read()
    c = cut(t, 'enum PS2Exception', 'inline constexpr uint32_t PS2_PATH_WATCH_ADDR'); d = cut(c, '    void dump() const', '    ~R5900Context()')
    c = c.replace(d, '') + '\ninline void ps2TraceGuestWrite(uint8_t *, uint32_t, uint32_t, uint64_t, uint64_t, const char *, const R5900Context *) {}\n'
    open(os.path.join(G, 'ps2x_context.inl'), 'w').write(c)
    t = open(os.path.join(inc, 'runtime', 'ps2_memory.h'), encoding='utf-8').read()
    open(os.path.join(G, 'runtime', 'ps2_memory.h'), 'w').write('#pragma once\n#include <cstdint>\n' + '\n'.join(re.findall(r'^constexpr uint32_t PS2_\w+ = [^;]+;', t, re.M)) + '\n')
    t = open(os.path.join(inc, 'runtime', 'ps2_vu1.h'), encoding='utf-8').read()
    open(os.path.join(G, 'ps2x_vustate.inl'), 'w').write(cut(t, 'struct VU1State', 'class VU1Interpreter'))

def pieces(S, G):
    """The recompiler's 45,000 small files as some hundred pieces. Returns the files to compile."""
    head = '#include "ps2_runtime_macros.h"\n#include <ps2_recompiled_functions.h>\n#include <ps2_recompiled_stubs.h>\n#include "ps2_stubs.h"\n'
    fail = re.compile(r'throw std::runtime_error\((".*?")\);'); todo = []; used = set()
    def body(t):
        used.update(re.findall(r'\b(ps2_stubs|ps2_syscalls)::(\w+)', t))
        i = t.find('// Function:'); i = i if i >= 0 else t.find('\nvoid ') + 1
        return fail.sub(r'{ runtime->unhandled(ctx, \1); return; }', t[i:])
    def put(name, text):
        p = os.path.join(G, name)
        with open(p, 'w', encoding='utf-8') as f: f.write(text)
        todo.append((len(text), p))
    run = os.path.join(S, 'src', 'runner'); buf = []; size = 0; n = 0
    for f, t in from_disc.unpack(os.path.join(run, 'functions.pack')):
        t = body(t)
        buf.append(t); size += len(t)
        if size > UNIT: put('part_%03d.cpp' % n, head + '\n'.join(buf)); buf = []; size = 0; n += 1
    if buf: put('part_%03d.cpp' % n, head + '\n'.join(buf))
    with open(os.path.join(G, 'ps2x_handlers.inl'), 'w') as f:
        for i, k in enumerate(('ps2_stubs', 'ps2_syscalls')): f.write('namespace %s {\n' % k + ''.join('PS2X_HANDLER(%s, %d)\n' % (x, i) for a, x in sorted(used) if a == k) + '}\n')
    dll = os.path.join(S, 'src', 'dlls')
    for f in sorted(os.listdir(dll)):
        with open(os.path.join(dll, f), encoding='utf-8') as h: t = h.read()
        put(f, '#include <cstring>\n' + fail.sub(r'{ runtime->unhandled(ctx, \1); return; }', t.replace('#include <stdexcept>\n', '')))
    for f in ('register_functions.cpp', 'menudll_b.cpp'):
        with open(os.path.join(run, f), encoding='utf-8') as h: put(f, h.read())
    vu = os.path.join(S, 'src', 'lib', 'vu'); t = ''; look = ''
    for f in sorted(os.listdir(vu)):
        m = re.match(r'(vu([01])c_([0-9a-f]{16}))\.inc$', f)
        if m: shutil.copyfile(os.path.join(vu, f), os.path.join(G, f)); t += '#include "%s"\n' % f; look += '    if (unit == %s && hash == 0x%sull) return &%s::run;\n' % (m[2], m[3], m[1])
    with open(os.path.join(G, 'ps2x_vu_programs.inl'), 'w') as f: f.write(t + 'static Ps2xVuFn ps2xVuFind(uint64_t hash, int32_t unit)\n{\n' + look + '    return nullptr;\n}\n')
    for f in ('ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h'): shutil.copyfile(os.path.join(S, 'include', f), os.path.join(G, f))
    todo.append((1500000, os.path.join(G, 'game_module.cpp')))
    return todo

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('iso')
    for a in ('--recomp', '--zig', '--out', '--work'): ap.add_argument(a, required=True)
    ap.add_argument('--jobs', type=int, default=0); ap.add_argument('--target', default=''); ap.add_argument('--keep', action='store_true'); ap.add_argument('--sse2neon', default='')
    o = ap.parse_args(); W = os.path.abspath(o.work); S = os.path.join(W, 'source'); G = os.path.join(W, 'pieces'); O = os.path.join(W, 'objects')
    arm = os.uname().machine in ('arm64', 'aarch64') if hasattr(os, 'uname') else False
    android = o.target == 'android'
    target = ANDROID if android else o.target or ('x86_64-windows-gnu' if sys.platform == 'win32' else 'aarch64-macos.13.0' if sys.platform == 'darwin' else 'aarch64-linux-gnu.2.28' if arm else 'x86_64-linux-gnu.2.28')
    done = os.path.join(W, 'source.done')
    if not os.path.exists(done):   # an interrupted build goes on where it was
        shutil.rmtree(W, True); os.makedirs(W); steps = [0]; real = sys.stdout
        class Tell:   # from_disc's own lines -> how far it is (0 .. 0.2)
            def write(self, t):
                if t.strip(): steps[0] += 1; tell(min(0.2, 0.0095 * steps[0]), 'Step 1 of 2: turning your disc into code, part %d of 21' % min(21, steps[0]))
            def flush(self): real.flush()
        sys.stdout = Tell()
        try: from_disc.main([o.iso, '--recomp', o.recomp, '--work', os.path.join(W, 'disc'), '--to', S])
        finally: sys.stdout = real
        open(done, 'w').write('ok')
    tell(0.2, 'Sorting the code'); shutil.rmtree(G, True); os.makedirs(G); os.makedirs(O, exist_ok=True); headers(G); todo = pieces(S, G)
    if o.sse2neon: shutil.copyfile(o.sse2neon, os.path.join(G, 'sse2neon.h'))
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=os.path.join(W, 'zig'), ZIG_LOCAL_CACHE_DIR=os.path.join(W, 'zig'), NO_COLOR='1')
    flags = ['-target', target, '-O2', '-std=c++20', '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fasynchronous-unwind-tables', '-fno-sanitize=all', '-fno-strict-aliasing',
             '-ffp-contract=off', '-fvisibility=hidden', '-w', '-g0', '-I' + G] + (['-DUSE_SSE2NEON'] if target.startswith('aarch64') else ['-mcpu=x86_64_v2']) + ([] if 'windows' in target else ['-fPIC'])
    if android: flags += ['-mcpu=generic+reserve_x18']   # x18 belongs to Android
    total = sum(n for n, _ in todo); got = [0]; lock = threading.Lock(); t0 = time.time(); stop = threading.Event(); objs = []
    def one(job):
        n, src = job; obj = os.path.join(O, os.path.basename(src)[:-4] + '.o'); objs.append(obj)
        if stop.is_set(): return
        if not os.path.exists(obj):
            r = subprocess.run([o.zig, 'c++'] + flags + ['-c', src, '-o', obj + '.part'], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, errors='replace')
            if r.returncode: stop.set(); raise SystemExit('The compiler stopped at %s:\n%s' % (os.path.basename(src), r.stdout[:3000]))
            os.replace(obj + '.part', obj)
        with lock:
            got[0] += n; p = got[0] / total; left = (time.time() - t0) * (1 - p) / p
            tell(0.22 + 0.74 * p, 'Step 2 of 2: building the game, %d of %d MB%s' % (got[0] / 1e6, total / 1e6, ', about %d min left' % (left / 60 + 1) if left > 45 else ''))
    jobs = o.jobs or max(1, min(os.cpu_count() or 2, int(memory_gb() / 0.9)))
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
        for f in [ex.submit(one, j) for j in sorted(todo, reverse=True)]: f.result()
    tell(0.965, 'Putting the game together'); rsp = os.path.join(W, 'objects.txt'); out = os.path.abspath(o.out); os.makedirs(os.path.dirname(out), exist_ok=True)
    open(rsp, 'w').write('\n'.join('"%s"' % x.replace('\\', '/') for x in sorted(objs)))
    how = android_link(o.zig, W, env) if android else ['-nostdlib++']
    r = subprocess.run([o.zig, 'c++', '-target', target, '-shared', '-s'] + how + ['-o', out + '.part', '@' + rsp], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, errors='replace')
    if r.returncode: raise SystemExit('The linker stopped:\n' + r.stdout[:3000])
    os.replace(out + '.part', out)
    for f in os.listdir(os.path.dirname(out)):   # Windows: the linker's import library
        if f.endswith(('.lib', '.pdb')): os.remove(os.path.join(os.path.dirname(out), f))
    if not o.keep: shutil.rmtree(W, True)
    tell(1, 'The game is built')

def android_link(zig, W, env):
    """Stand-ins for the phone's libc.so and libm.so: the names to link against, nothing in them."""
    L = os.path.join(W, 'android'); os.makedirs(L, exist_ok=True)
    for lib, names in (('c', 'memcpy memmove memset memcmp strcmp strlen strstr abort'), ('m', 'sinf cosf tanf sqrtf fabsf fmodf floorf ceilf roundf truncf atan2f atanf asinf acosf expf powf logf nearbyintf rintf fmaf fminf fmaxf ldexpf frexpf sqrt fabs floor ceil fmod sin cos')):
        c = os.path.join(L, lib + '.c'); open(c, 'w').write(''.join('void %s(void) {}\n' % n for n in names.split()))
        subprocess.run([zig, 'cc', '-target', ANDROID, '-shared', '-nostdlib', '-fno-builtin', '-w', '-Wl,-soname,lib%s.so' % lib, '-o', os.path.join(L, 'lib%s.so' % lib), c], env=env, check=True)
    return ['-nostdlib', '-lcompiler_rt', os.path.join(L, 'libm.so'), os.path.join(L, 'libc.so'), '-Wl,-z,defs', '-Wl,--eh-frame-hdr', '-Wl,-soname,libmusashi_game.so', '-Wl,-z,max-page-size=16384']

def memory_gb():
    try:
        if sys.platform == 'win32':
            import ctypes
            class M(ctypes.Structure): _fields_ = [('n', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [(x, ctypes.c_ulonglong) for x in 'abcdefg']
            m = M(); m.n = ctypes.sizeof(m); ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)); return m.a / 2 ** 30
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / 2 ** 30
    except Exception: return 8
if __name__ == '__main__': main()
