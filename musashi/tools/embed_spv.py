#!/usr/bin/env python3
"""Replaces single arrays in pgs_extra_spirv.hpp. usage: embed_spv.py file.hpp name=file.spv [...]"""
import re, struct, sys
s = open(sys.argv[1]).read()
for arg in sys.argv[2:]:
    name, path = arg.split('=', 1)
    d = open(path, 'rb').read()
    w = struct.unpack('<%dI' % (len(d) // 4), d)
    assert w[0] == 0x07230203, path
    body = 'static const uint32_t %s[] = {\n' % name + ''.join('\t' + ', '.join('0x%08x' % x for x in w[i:i + 12]) + ',\n' for i in range(0, len(w), 12)) + '};'
    s, n = re.subn(r'static const uint32_t %s\[\] = \{.*?\n\};' % name, lambda m: body, s, flags=re.S)
    assert n == 1, name
open(sys.argv[1], 'w').write(s)
