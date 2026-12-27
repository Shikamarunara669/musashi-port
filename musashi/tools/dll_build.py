#!/usr/bin/env python3
"""All of Musashi's DLLs (console/dlls/*.snr1, from extract_dlls.py) -> recompiled C++ at fixed addresses.
  dll_build.py prep   console_dir            writes disc/SLUS_209.83.run<k> + SLUS-20983.run<k>.toml, prints the number of runs
  dll_build.py gather console_dir k out_dir  after ps2_recomp of run k: out_dir/dll_<name>.cpp for the modules of that run
  dll_build.py select console_dir out.cpp    the dispatcher (ps2xDllSelect)
Areas share one slot, bosses another (one of each is loaded at a time); game_overrides.cpp has the same addresses."""
import os, re, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from link_dll import exports, link
WORLD, BOSS, AREA, RIDE, MENU = 0x1E30000, 0x1E40000, 0x1E70000, 0x1EB0000, 0x1EE0000
SLOT = {'FlyingMachine': BOSS, 'MenuDLL': MENU, 'RideAndSlash': RIDE, 'WorldMapDLL': WORLD}
SLOT.update({'Area%dDLL' % i: AREA for i in range(2, 7)})
BOSSES = ['FogRoid', 'Arakulia', 'Asura', 'Dukas', 'Gandrake', 'Gorger', 'Kraken', 'Scorpion', 'Shadow', 'Shiraz', 'Alveil',
          'GranDrake', 'Rothchild', 'WindMaiden', 'VolcanicMaster']
SLOT.update({'Boss' + b: BOSS for b in BOSSES})
RUNS = [['BossFogRoid', 'Area2DLL', 'MenuDLL', 'RideAndSlash', 'WorldMapDLL'], ['BossArakulia', 'Area3DLL'], ['BossGorger', 'Area4DLL'],
        ['BossAsura', 'Area5DLL'], ['BossDukas', 'Area6DLL']] + [['Boss' + b] for b in ('Gandrake', 'Kraken', 'Scorpion', 'Shadow', 'Shiraz', 'Alveil', 'GranDrake', 'Rothchild', 'WindMaiden', 'VolcanicMaster')] + [['FlyingMachine']]
LIMITS = {WORLD: BOSS, BOSS: AREA, AREA: RIDE, RIDE: MENU, MENU: 0x1F00000}
def unpack(path):   # ps2_recomp's PS2X_RECOMP_PACK: name, text
    if not os.path.exists(path): return
    with open(path, 'rb') as f:
        for head in iter(f.readline, b''):
            _, name, size = head.split(); yield name.decode(), f.read(int(size)).decode('utf-8')
def raw(C, n): return open(os.path.join(C, 'dlls', n + '.snr1'), 'rb').read()
def hdr(d): return struct.unpack_from('<12I', d, 0)
def code_end(d):
    f = hdr(d)
    return max(a for a in range(0x100, f[1] & ~3, 4) if struct.unpack_from('<I', d, a)[0] == 0x03e00008) + 8
def delay(x):   # is x a branch / jump (the next word is its delay slot)
    op = x >> 26
    return op in (1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23) or (op in (16, 17, 18) and (x >> 21) & 31 == 8) or (op == 0 and x & 63 in (8, 9))
def prep(C):
    ram0 = open(os.path.join(C, 'loading2/ramdump_fogroid.bin'), 'rb').read(); main = exports(ram0)
    base_toml = open(os.path.join(C, 'SLUS-20983.dllB.toml')).read()
    base_toml = re.sub(r'\n    "0x9[ef][0-9a-f]{4}",', '', base_toml); base_toml = re.sub(r'\n    "0xa0[0-9a-f]{4}",', '', base_toml)
    for k, mods in enumerate(RUNS):
        exp = dict(main)
        for n in mods:                       # exports of the other modules of the run (BossGorger uses Area4DLL)
            d = raw(C, n); f = hdr(d)
            for i in range(f[4]):
                a, v, _ = struct.unpack_from('<3I', d, f[3] + 12 * i)
                if v: exp.setdefault(d[a:d.index(b'\0', a)].decode('latin1'), v + SLOT[n])
        ram = bytearray(ram0); starts = set(); specs = []
        for n in mods:
            d = raw(C, n); f = hdr(d); H = SLOT[n]; m, miss = link(d, H, exp); ce = code_end(d)
            assert not miss, (n, sorted(miss)[:5]); assert H + len(d) <= LIMITS[H], n
            ram[H:H + len(m)] = m; lo, hi = H + 0x100, H + ce; w = lambda a: struct.unpack_from('<I', m, a - H)[0]
            for a in range(lo, hi, 4):
                x = w(a)
                if (x >> 16) == 0x27bd and (x & 0x8000) and not delay(w(a - 4)): starts.add(a)   # not when it sits in a delay slot
                if x >> 26 == 3 and lo <= ((x & 0x3ffffff) << 2) < hi: starts.add((x & 0x3ffffff) << 2)
            for a in range(lo, H + (f[1] & ~3), 4):     # pointers to functions in code and data
                x = w(a)
                if lo < x < hi and x % 4 == 0 and (x == lo or w(x - 8) == 0x03e00008): starts.add(x)
            for i in range(f[4]):
                v = struct.unpack_from('<I', d, f[3] + 12 * i + 4)[0]
                if 0x100 <= v < ce and v % 4 == 0: starts.add(v + H)
            starts.add(f[6] + H); starts.add(lo); starts.add(hi)   # hi: closes the last function; what follows is data
            specs.append('%s:%x:%x' % (n, lo, H + (f[8] & ~3)))
        dump = os.path.join(C, 'disc/run.ram'); open(dump, 'wb').write(ram)
        out = os.path.join(C, 'disc/SLUS_209.83.run%d' % k)
        subprocess.check_call([sys.executable, os.path.join(C, 'tools/add_overlay.py'), os.path.join(C, 'disc/SLUS_209.83'), out, dump] + specs, stdout=subprocess.DEVNULL)
        t = base_toml.replace('SLUS_209.83.dllB', 'SLUS_209.83.run%d' % k).replace('/outputB"', '/outputF"')
        j = t.index('entry_points = [') + len('entry_points = [')
        open(os.path.join(C, 'SLUS-20983.run%d.toml' % k), 'w').write(t[:j] + ''.join('\n    "0x%x",' % a for a in sorted(starts)) + t[j:])
        sys.stderr.write('run %d %s entry points %d\n' % (k, mods, len(starts)))
    print(len(RUNS))
def gather(C, k, dst, out='outputF'):
    src = os.path.join(C, out); reg = open(os.path.join(src, 'register_functions.cpp')).read()
    rng = [(SLOT[n] + 0x100, SLOT[n] + code_end(raw(C, n)), n) for n in RUNS[k]]
    slots = {n: [] for n in RUNS[k]}; owner = {}
    for m in re.finditer(r'g_ps2RecompiledFunctionTable\[\d+\] = (\w+); // 0x([0-9a-f]+)', reg):
        a = int(m.group(2), 16)
        for lo, hi, n in rng:
            if lo <= a < hi: slots[n].append((a, m.group(1))); owner[m.group(1)] = n
    ren = {f: f + '_' + n for f, n in owner.items()}
    pat = re.compile(r'\b(' + '|'.join(sorted(map(re.escape, ren), key=len, reverse=True)) + r')\b')
    pack = dict(unpack(os.path.join(src, 'functions.pack')))
    for n in RUNS[k]:
        names = sorted(set(f for _, f in slots[n])); assert names, n
        bodies = []
        for f in names:
            t = pack[f + '.cpp'] if pack else open(os.path.join(src, f + '.cpp')).read(); j = t.find('// Function:'); j = j if j >= 0 else t.find('void ' + f)
            bodies.append(pat.sub(lambda m: ren[m.group(1)], t[j:]))
        used = set(re.findall(r'\b\w+_(?:%s)\b' % '|'.join(RUNS[k]), '\n'.join(bodies))) | {ren[f] for f in names}
        o = ['// Generated by console/tools/dll_build.py (%s.elf at 0x%x) - do not edit.' % (n, SLOT[n]),
             '#include <stdexcept>\n#include "ps2_runtime_macros.h"\n#include "ps2_runtime.h"\n#include <ps2_recompiled_functions.h>\n#include <ps2_recompiled_stubs.h>',
             '#include "ps2_syscalls.h"\n#include "ps2_stubs.h"\n#include <cstdint>\n#include <utility>']
        o += ['void %s(uint8_t* rdram, R5900Context* ctx, PS2Runtime *runtime);' % f for f in sorted(used)] + bodies
        o.append('void ps2xDllRegister_%s(PS2Runtime &rt)\n{\n    static const std::pair<uint32_t, PS2Runtime::RecompiledFunction> kSlots[] = {' % n)
        o.append(',\n'.join('        {0x%xu, &%s}' % (a, ren[f]) for a, f in slots[n]))
        o.append('    };\n    for (const auto &s : kSlots)\n        rt.replaceFunction(s.first, s.second);\n}')
        t = '\n'.join(o) + '\n'; p = os.path.join(dst, 'dll_%s.cpp' % n)
        if not os.path.exists(p) or open(p).read() != t: open(p, 'w').write(t)
        print('  %s: %d functions, %d slots, %.1f MB' % (n, len(names), len(slots[n]), len(t) / 1e6))
def select(C, out):
    ns = [n for r in RUNS for n in r]
    t = '// Generated by console/tools/dll_build.py - do not edit. Registers the recompiled code of the DLL that was just loaded.\n#include "ps2_runtime.h"\n#include <cstring>\n'
    t += ''.join('void ps2xDllRegister_%s(PS2Runtime &rt);\n' % n for n in ns)
    t += 'bool ps2xDllSelect(PS2Runtime &rt, const char *path)\n{\n' + ''.join('    if (std::strstr(path, "%s.elf")) { ps2xDllRegister_%s(rt); return true; }\n' % (n, n) for n in ns) + '    return false;\n}\n'
    open(out, 'w').write(t)
if __name__ == '__main__':
    C = sys.argv[2]
    if sys.argv[1] == 'prep': prep(C)
    elif sys.argv[1] == 'gather': gather(C, int(sys.argv[3]), sys.argv[4], *sys.argv[5:6])
    else: select(C, sys.argv[3])
