#!/usr/bin/env python3
"""All fixed-address DLLs (game_overrides.cpp kFixedDllSlots) -> recompiler input (disc/SLUS_209.83.dllF) + toml.
usage: prep_dlls.py console_dir     prints one 'RANGE lo hi' line per DLL"""
import struct, sys, os, re, subprocess
C = sys.argv[1]
DLLS = [('MenuDLLF', 'ramdump_fixed.bin', 0x1E80000), ('RideF', 'ramdump_ride.bin', 0x1D00000)]
elf_in = os.path.join(C, 'disc/SLUS_209.83')
elf_out = os.path.join(C, 'disc/SLUS_209.83.dllF')
starts = set(); ranges = []
for k, (name, dump, hdr) in enumerate(DLLS):
    ram = open(os.path.join(C, dump), 'rb').read()
    assert ram[hdr:hdr + 4] == b'SNR1', name
    f = struct.unpack_from('<12I', ram, hdr)
    lo, end = hdr + 0x100, f[8]
    w = lambda a: struct.unpack_from('<I', ram, a)[0]
    for a in range(lo, end, 4):
        x = w(a)
        if (x >> 16) == 0x27bd and (x & 0x8000):
            starts.add(a)
        if x >> 26 == 3:
            t = (x & 0x3ffffff) << 2
            if lo <= t < end:
                starts.add(t)
        if lo <= x < end and x % 4 == 0 and w(x - 8) == 0x03e00008:
            starts.add(x)
    # exported symbols (12-byte entries: name, value, info) that point into the module
    st, ns = f[3], f[4]
    for i in range(ns):
        v = w(st + 12 * i + 4)
        if lo <= v < end and v % 4 == 0:
            starts.add(v)
    if lo <= f[6] < end:
        starts.add(f[6])
    subprocess.check_call([sys.executable, os.path.join(C, 'tools/add_overlay.py'), elf_in if k == 0 else elf_out + '.tmp',
                           elf_out + ('.tmp2' if k else '.tmp'), os.path.join(C, dump), '%s:%x:%x' % (name, lo, end)])
    if k:
        os.replace(elf_out + '.tmp2', elf_out + '.tmp')
    ranges.append((lo, end))
os.replace(elf_out + '.tmp', elf_out)
t = open(os.path.join(C, 'SLUS-20983.dllB.toml')).read()
t = t.replace('SLUS_209.83.dllB', 'SLUS_209.83.dllF').replace('/outputB"', '/outputF"')
t = re.sub(r'\n    "0x9[ef][0-9a-f]{4}",', '', t)
t = re.sub(r'\n    "0xa0[0-9a-f]{4}",', '', t)
k = t.index('entry_points = [') + len('entry_points = [')
t = t[:k] + ''.join('\n    "0x%x",' % a for a in sorted(starts)) + t[k:]
open(os.path.join(C, 'SLUS-20983.dllF.toml'), 'w').write(t)
print('%d entry points' % len(starts))
for lo, hi in ranges:
    print('RANGE %x %x' % (lo, hi))
