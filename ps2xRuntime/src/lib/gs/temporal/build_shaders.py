#!/usr/bin/env python3
"""Compiles shaders/*.comp into shaders.inl. Needs glslang and spirv-opt. Usage: build_shaders.py"""
import os, shutil, struct, subprocess, tempfile
here = os.path.dirname(os.path.abspath(__file__)); out = ['// Made by build_shaders.py. Do not edit.\n']
for f in ('grab', 'motion', 'hud', 'still', 'shrink'):
    with tempfile.TemporaryDirectory() as t:
        subprocess.run([shutil.which('glslang') or 'glslangValidator', '--target-env', 'vulkan1.1', '-S', 'comp', '-V', '-I' + here + '/shaders', '-o', t + '/a', f'{here}/shaders/{f}.comp'], check=True)
        subprocess.run(['spirv-opt', '-O', '--strip-debug', t + '/a', '-o', t + '/b'], check=True)
        c = open(t + '/b', 'rb').read()
    out.append(f'static const uint32_t k_{f}[] = {{{",".join(hex(x) for x in struct.unpack("<%dI" % (len(c) // 4), c))}}};\n'); print(f, len(c))
open(here + '/shaders.inl', 'w').write(''.join(out))
