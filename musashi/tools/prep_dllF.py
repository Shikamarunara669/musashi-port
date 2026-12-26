#!/usr/bin/env python3
"""MenuDLL at the fixed address (game_overrides.cpp MenuDllFixHook): build the recompiler input and toml.
usage: prep_dllF.py console_dir"""
import struct, sys, os, re, subprocess
C = sys.argv[1]
HDR, BASE = 0x1E80000, 0x1E90650
ram = open(os.path.join(C, 'ramdump_fixed.bin'), 'rb').read()
assert ram[HDR:HDR+4] == b'SNR1', 'no SNR1 at the fixed address in ramdump_fixed.bin'
end = struct.unpack_from('<I', ram, HDR + 0x20)[0]
END = end if end > HDR else HDR + end
LO = HDR + 0x100
w = lambda a: struct.unpack_from('<I', ram, a)[0]
starts = set()
for a in range(LO, END, 4):
    x = w(a)
    if (x >> 16) == 0x27bd and (x & 0x8000):
        starts.add(a)
    if x >> 26 == 3:
        t = (x & 0x3ffffff) << 2
        if LO <= t < END:
            starts.add(t)
    if LO <= x < END and x % 4 == 0 and w(x - 8) == 0x03e00008:
        starts.add(x)
# exports (menudll_syms.txt holds New Game addresses, base 0x9fb0d0)
for line in open(os.path.join(C, 'menudll_syms.txt')):
    p = line.split()
    if p and re.fullmatch(r'[0-9a-f]+', p[0]):
        a = int(p[0], 16) - 0x9fb0d0 + BASE
        if LO <= a < END:
            starts.add(a)
entry = struct.unpack_from('<I', ram, HDR + 0x18)[0]
if LO <= entry < END:
    starts.add(entry)
subprocess.check_call([sys.executable, os.path.join(C, 'tools/add_overlay.py'), os.path.join(C, 'disc/SLUS_209.83'),
                       os.path.join(C, 'disc/SLUS_209.83.dllF'), os.path.join(C, 'ramdump_fixed.bin'),
                       'MenuDLLF:%x:%x' % (LO, END)])
t = open(os.path.join(C, 'SLUS-20983.dllB.toml')).read()
t = t.replace('SLUS_209.83.dllB', 'SLUS_209.83.dllF').replace('/outputB"', '/outputF"')
# drop the Continue-base entries, add the fixed ones
t = re.sub(r'\n    "0x9[ef][0-9a-f]{4}",', '', t)
t = re.sub(r'\n    "0xa0[0-9a-f]{4}",', '', t)
k = t.index('entry_points = [') + len('entry_points = [')
t = t[:k] + ''.join('\n    "0x%x",' % a for a in sorted(starts)) + t[k:]
open(os.path.join(C, 'SLUS-20983.dllF.toml'), 'w').write(t)
print('fixed MenuDLL %x..%x base %x entry %x, %d entry points' % (LO, END, BASE, entry, len(starts)))
print('RANGE %x %x %x' % (LO, END, BASE))
