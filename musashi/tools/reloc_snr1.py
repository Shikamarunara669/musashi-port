#!/usr/bin/env python3
"""Re-relocate an SN Systems DLL (SNR1 module, as Musashi's loader leaves it in RAM) from the header address it was
loaded at to another one, using its own relocation table (entries: address, type | symbol << 8, target offset).
Local entries (symbol 0) move with the module; imports (symbol != 0) point into the main ELF and stay.
Types: 2 R_MIPS_32, 4 R_MIPS_26, 5 R_MIPS_HI16, 6 R_MIPS_LO16.
usage: reloc_snr1.py ramdump.bin old_hdr new_hdr out_ramdump.bin   (writes a copy of the dump with the module moved)"""
import struct, sys
src, old, new, dst = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16), sys.argv[4]
ram = bytearray(open(src, 'rb').read())
assert ram[old:old + 4] == b'SNR1'
f = list(struct.unpack_from('<12I', ram, old))
end = f[8]
size = end - old
delta = (new - old) & 0xffffffff
mod = bytearray(ram[old:end])
rd = lambda a: struct.unpack_from('<I', mod, a - old)[0]
def wr(a, v): struct.pack_into('<I', mod, a - old, v & 0xffffffff)
rel, n = f[1], f[2]
counts = {}
for i in range(n):
    a, t, v = struct.unpack_from('<3I', ram, rel + 12 * i)
    typ, sym = t & 0xff, t >> 8
    if sym != 0:
        continue
    counts[typ] = counts.get(typ, 0) + 1
    w = rd(a)
    if typ == 2:
        wr(a, w + delta)
    elif typ == 4:
        tgt = ((w & 0x3ffffff) << 2) + delta
        wr(a, (w & 0xfc000000) | ((tgt >> 2) & 0x3ffffff))
    elif typ == 5:
        tgt = (new + v) & 0xffffffff
        wr(a, (w & 0xffff0000) | (((tgt + 0x8000) >> 16) & 0xffff))
    elif typ == 6:
        tgt = (new + v) & 0xffffffff
        wr(a, (w & 0xffff0000) | (tgt & 0xffff))
    else:
        raise SystemExit('unknown local relocation type %d at %x' % (typ, a))
# header pointers (relocated by the loader): table, symtab, name, entry, base, end
for k in (1, 3, 5, 6, 7, 8):
    if f[k]:
        struct.pack_into('<I', mod, 4 * k, (f[k] + delta) & 0xffffffff)
# symbol table (12-byte entries: name, value, info): pointers into the module move with it
st, ns = f[3], f[4]
for i in range(ns):
    for off in (st - old + 12 * i, st - old + 12 * i + 4):
        v = struct.unpack_from('<I', mod, off)[0]
        if old <= v < end:
            struct.pack_into('<I', mod, off, (v + delta) & 0xffffffff)
# relocation entry addresses
for i in range(n):
    off = rel - old + 12 * i
    a = struct.unpack_from('<I', mod, off)[0]
    struct.pack_into('<I', mod, off, (a + delta) & 0xffffffff)
out = bytearray(ram)
out[new:new + size] = mod
open(dst, 'wb').write(out)
print('moved %x..%x -> %x..%x, local relocations %s' % (old, end, new, new + size, counts))
