#!/usr/bin/env python3
"""PS3 .PSV export of a PS2 save -> plain save folder (the layout PS2Recomp's mc0 uses).
usage: psv2folder.py file.PSV out_parent_dir [--list]"""
import struct, sys, os

def parse(path):
    d = open(path, 'rb').read()
    if d[:4] != b'\x00VSP':
        raise SystemExit('%s: not a PSV file' % path)
    kind = struct.unpack_from('<I', d, 0x3C)[0]
    if kind != 2:
        raise SystemExit('%s: not a PS2 save (type %d)' % (path, kind))
    nfiles = struct.unpack_from('<I', d, 0x64)[0]
    _c, _m, _n, attr = struct.unpack_from('<8s8sII', d, 0x68)
    dirname = d[0x80:0xA0].split(b'\0')[0].decode('ascii')
    files = []
    off = 0xA0
    for _ in range(nfiles):
        created, modified, size, fattr = struct.unpack_from('<8s8sII', d, off)
        name = d[off + 0x18:off + 0x38].split(b'\0')[0].decode('ascii')
        pos = struct.unpack_from('<I', d, off + 0x38)[0]
        files.append((name, size, pos))
        off += 0x3C
    return d, dirname, files

for path in [a for a in sys.argv[1:-1] if not a.startswith('--')] if not sys.argv[-1].startswith('--') else sys.argv[1:-2]:
    pass

args = [a for a in sys.argv[1:] if not a.startswith('--')]
listOnly = '--list' in sys.argv
out = args[-1]
for path in args[:-1]:
    d, dirname, files = parse(path)
    print('%s -> %s (%d files)' % (os.path.basename(path), dirname, len(files)))
    for name, size, pos in files:
        print('   %-32s %8d @0x%x' % (name, size, pos))
        if pos + size > len(d) or '/' in name or name in ('.', '..'):
            raise SystemExit('bad entry')
    if listOnly:
        continue
    dst = os.path.join(out, dirname)
    if os.path.exists(dst):
        print('   skipped: %s already exists' % dst)
        continue
    os.makedirs(dst)
    for name, size, pos in files:
        open(os.path.join(dst, name), 'wb').write(d[pos:pos + size])
