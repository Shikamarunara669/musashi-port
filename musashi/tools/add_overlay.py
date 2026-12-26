#!/usr/bin/env python3
"""Append code overlays (SN Systems DLLs cut from an EE RAM dump) to the boot ELF as extra loadable, executable
segments + sections, so ps2_recomp recompiles them at the address the game loads them to.
Usage: add_overlay.py <in.elf> <out.elf> <ramdump.bin> <name>:<start_hex>:<end_hex> [...]
The game still boots from the original ELF; the merged one is only the recompiler's input."""
import struct, sys

src, dst, dump = sys.argv[1], sys.argv[2], sys.argv[3]
ovls = []
for spec in sys.argv[4:]:
    name, a, b = spec.split(':')
    ovls.append((name, int(a, 16), int(b, 16)))
f = bytearray(open(src, 'rb').read())
ram = open(dump, 'rb').read()
e = list(struct.unpack_from('<16sHHIIIIIHHHHHH', f, 0))
phoff, shoff, phnum, shnum, shstrndx = e[5], e[6], e[10], e[12], e[13]
phdrs = [list(struct.unpack_from('<8I', f, phoff + i * 32)) for i in range(phnum)]
shdrs = [list(struct.unpack_from('<10I', f, shoff + i * 40)) for i in range(shnum)]
strtab = bytearray(f[shdrs[shstrndx][4]:shdrs[shstrndx][4] + shdrs[shstrndx][5]])

def align(n, a):
    while len(f) % a:
        f.append(0)

for name, lo, hi in ovls:
    align(f, 0x1000)
    off = len(f)
    f += ram[lo:hi]
    phdrs.append([1, off, lo, lo, hi - lo, hi - lo, 7, 0x1000])   # PT_LOAD, RWX
    nameoff = len(strtab)
    strtab += b'.ovl_' + name.encode() + b'\0'
    shdrs.append([nameoff, 1, 7, lo, off, hi - lo, 0, 0, 16, 0])   # PROGBITS, WAX
align(f, 16)
shdrs[shstrndx][4] = len(f); shdrs[shstrndx][5] = len(strtab)
f += strtab
align(f, 16)
newph = len(f)
for p in phdrs:
    f += struct.pack('<8I', *p)
newsh = len(f)
for s in shdrs:
    f += struct.pack('<10I', *s)
e[5], e[6], e[10], e[12] = newph, newsh, len(phdrs), len(shdrs)
struct.pack_into('<16sHHIIIIIHHHHHH', f, 0, *e)
open(dst, 'wb').write(f)
print('wrote', dst, 'segments', len(phdrs), 'sections', len(shdrs))
