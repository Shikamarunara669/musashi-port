#!/usr/bin/env python3
"""mods_from_pnach.py <pnach folder> <out.inl>: the code words of the mods as a table for src/lib/ps2x_mods.cpp."""
import re, sys, glob, os
FUNCS = [(0x101b00, 0x1020cc), (0x107f80, 0x1081c4), (0x115880, 0x1159fc), (0x1cdc88, 0x1cdde0), (0x1ce088, 0x1ce230), (0x1dda40, 0x1ddd9c),
         (0x1dfb08, 0x1dfbd4), (0x1dfda0, 0x1e0218), (0x24e720, 0x24e870), (0x24eee0, 0x24f080), (0x272588, 0x272624)]   # the game's functions that hold hooks
CAVE = (0x3ab000, 0x3aba00)                                                                                          # empty space in .sndata
out = ["""// Made by musashi/tools/mods_from_pnach.py from the .pnach files of
// https://github.com/gn754061-design/musashi-samurai-legend-arabic (pnach/02 to 06, the same words as patches/02 to 06).
//
// MIT License, Copyright (c) 2026 GAME-BOZZA / gn754061-design
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
// modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions: The above copyright notice and this permission notice
// shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY
// OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
// PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR
// THE USE OR OTHER DEALINGS IN THE SOFTWARE.

struct ModWord { uint32_t addr, word; };
struct ModRange { uint32_t start, end; };
// The game's functions that hold a changed word, and the empty space with the new code.
static const ModRange kModFunctions[] = {"""]
out += [f"    {{0x{a:06x}u, 0x{b:06x}u}}," for a, b in FUNCS] + ["};", f"static const ModRange kModSpace{{0x{CAVE[0]:x}u, 0x{CAVE[1]:x}u}};", ""]
names = []
for f in sorted(glob.glob(sys.argv[1] + '/*.pnach')):
    n = 'kMod' + re.sub(r'^\d+_|_V1|\.pnach$', '', os.path.basename(f)).replace('_', ''); names.append(n)
    w = [(int(a, 16), int(b, 16)) for a, b in re.findall(r'EE,([0-9A-F]{8}),extended,([0-9A-F]{8})', open(f).read())]
    for a, _ in w: assert any(s <= a < e for s, e in FUNCS + [CAVE]), hex(a)
    out.append(f"static const ModWord {n}[] = {{")
    out += ['    ' + ' '.join(f"{{0x{a:06x}u, 0x{b:08x}u}}," for a, b in w[i:i + 4]) for i in range(0, len(w), 4)] + ["};"]
out += ["static const struct { const ModWord *words; int count; } kMods[] = {"] + [f"    {{{n}, static_cast<int>(sizeof({n}) / sizeof({n}[0]))}}," for n in names] + ["};"]
open(sys.argv[2], 'w').write('\n'.join(out) + '\n'); print(names)
