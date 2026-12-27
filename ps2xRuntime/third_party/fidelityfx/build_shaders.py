#!/usr/bin/env python3
"""Compiles AMD's GLSL shaders (FSR 2, FSR 3 upscaler, frame interpolation, optical flow) into src/shader_blobs.inl.
Stands in for AMD's FidelityFX_SC.exe. Only what the port uses: colours 0..1, motion vectors in render size without jitter,
larger depth = nearer, 32-bit floats, any subgroup size. Needs glslang and spirv-opt. Usage: build_shaders.py"""
import os, struct, subprocess, tempfile
here = os.path.dirname(os.path.abspath(__file__))
E = {
 'FSR2': ('fsr2', 'FFX_FSR2', ['depth_clip', 'reconstruct_previous_depth', 'lock', 'accumulate', 'accumulate+', 'rcas', 'compute_luminance_pyramid', 'autogen_reactive', 'tcr_autogen']),
 'FSR3UPSCALER': ('fsr3upscaler', 'FFX_FSR3UPSCALER', ['prepare_inputs', 'luma_pyramid', 'shading_change_pyramid', 'shading_change', 'prepare_reactivity', 'luma_instability', 'accumulate', 'accumulate+', 'rcas', 'debug_view', 'autogen_reactive']),
 'FRAMEINTERPOLATION': ('frameinterpolation', 'FFX_FRAMEINTERPOLATION', ['reconstruct_and_dilate', 'setup', 'reconstruct_previous_depth', 'game_motion_vector_field', 'optical_flow_vector_field', 'disocclusion_mask', '', 'compute_inpainting_pyramid', 'inpainting', 'compute_game_vector_field_inpainting_pyramid', 'debug_view']),
 'OPTICALFLOW': ('opticalflow', 'FFX_OPTICALFLOW', ['prepare_luma', 'compute_luminance_pyramid', 'generate_scd_histogram', 'compute_scd_divergence', 'compute_optical_flow_advanced/v5', 'filter_optical_flow/v5', 'scale_optical_flow_advanced/v5']),
}
def defines(pre, plus):
    d = {f'{pre}_OPTION_{k}': v for k, v in dict(UPSAMPLE_SAMPLERS_USE_DATA_HALF=0, ACCUMULATE_SAMPLERS_USE_DATA_HALF=0, REPROJECT_SAMPLERS_USE_DATA_HALF=1,
         POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0, UPSAMPLE_USE_LANCZOS_TYPE=2, REPROJECT_USE_LANCZOS_TYPE=2, HDR_COLOR_INPUT=0,
         LOW_RESOLUTION_MOTION_VECTORS=1, LOW_RES_MOTION_VECTORS=1, JITTERED_MOTION_VECTORS=0, JITTER_MOTION_VECTORS=0, INVERTED_DEPTH=1, APPLY_SHARPENING=int(plus)).items()}
    return [f'-D{k}={v}' for k, v in d.items()] + ['-DFFX_GPU=1', '-DFFX_GLSL=1', '-DFFX_HALF=0']
def reflect(code):
    w = struct.unpack('<%dI' % (len(code) // 4), code); i = 5
    names, member, deco, typ, var = {}, {}, {}, {}, []
    s = lambda ws: struct.pack('<%dI' % len(ws), *ws).split(b'\0')[0].decode()
    while i < len(w):
        op, n = w[i] & 0xffff, w[i] >> 16; a = w[i + 1:i + n]
        if op == 5: names[a[0]] = s(a[1:])
        elif op == 71: deco.setdefault(a[0], {})[a[1]] = a[2] if len(a) > 2 else 1
        elif op == 25: typ[a[0]] = ('image', a[6 - 0] if False else a[6], a[2])
        elif op == 26: typ[a[0]] = ('sampler',)
        elif op == 28: typ[a[0]] = ('array', a[1], a[2])
        elif op == 29: typ[a[0]] = ('array', a[1], 0)
        elif op == 30: typ[a[0]] = ('struct',)
        elif op == 32: typ[a[0]] = ('ptr', a[1], a[2])
        elif op == 43: typ[a[1]] = ('const', a[2])
        elif op == 59: var.append((a[0], a[1], a[2]))
        i += n
    out = {k: [] for k in ('cb', 'srv', 'uav', 'srvb', 'uavb', 'smp')}
    for t, v, cls in var:
        if v not in deco or 33 not in deco[v]: continue
        p = typ[t]; count = 1; b = p[2]
        if typ[b][0] == 'array': count = typ[typ[b][2]][1] if typ[b][2] else 1; b = typ[b][1]
        k = typ[b]; name = names.get(v) or names.get(b)
        if k[0] == 'struct': kind = 'cb' if cls == 2 and 2 in deco.get(b, {}) else 'srvb' if (name or '').startswith('r_') else 'uavb'
        elif k[0] == 'sampler': kind = 'smp'
        else: kind = 'srv' if k[1] == 1 else 'uav'
        out[kind].append((deco[v][33], name, count, deco[v].get(34, 0)))
    for k in out: out[k].sort()
    return out
o = ['// Made by build_shaders.py from AMD\'s FidelityFX SDK 1.1.4 (MIT licence, see LICENSE.txt). Do not edit.\n']
table = []; total = 0
for eff, (folder, pre, passes) in E.items():
    for index, p in enumerate(passes):
        plus = p.endswith('+'); p = p.rstrip('+'); ver = ''
        if '/' in p: p, ver = p.split('/'); ver = '_' + ver
        src = f'{here}/shaders/{folder}/ffx_{folder}_{p + "_" if p else ""}pass{ver}.glsl'
        with tempfile.TemporaryDirectory() as t:
            r = subprocess.run(['glslang', '-e', 'main', '--target-env', 'vulkan1.1', '-S', 'comp', '-V', '-I' + here + '/include/FidelityFX/gpu', '-I' + f'{here}/include/FidelityFX/gpu/{folder}'] + defines(pre, plus) + ['-o', t + '/a.spv', src], capture_output=True, text=True)
            if r.returncode: raise SystemExit(src + '\n' + r.stdout[-3000:])
            refl = reflect(open(t + '/a.spv', 'rb').read())
            subprocess.run(['spirv-opt', '-O', '--strip-debug', t + '/a.spv', '-o', t + '/b.spv'], check=True)
            code = open(t + '/b.spv', 'rb').read()
        used = reflect(code)  # what the optimiser left
        keep = {k: {(b, sp) for b, _, _, sp in v} for k, v in used.items()}
        keep['srvb'] = keep['uavb'] = keep['srvb'] | keep['uavb']
        refl = {k: [x for x in v if (x[0], x[3]) in keep[k]] for k, v in refl.items()}
        n = f'{eff.lower()}_{index}'; w = struct.unpack('<%dI' % (len(code) // 4), code); total += len(code)
        o.append(f'// {os.path.basename(src)}{" (sharpening)" if plus else ""}\nstatic const uint32_t {n}_code[] = {{{",".join(hex(x) for x in w)}}};\n')
        for k, v in refl.items():
            if v: o.append(f'static const char *{n}_{k}_n[] = {{{", ".join(chr(34) + x[1] + chr(34) for x in v)}}}; static const uint32_t {n}_{k}_b[] = {{{", ".join(str(x[0]) for x in v)}}}, {n}_{k}_c[] = {{{", ".join(str(x[2]) for x in v)}}}, {n}_{k}_s[] = {{{", ".join(str(x[3]) for x in v)}}};\n')
        f = lambda k: f'{n}_{k}_n, {n}_{k}_b, {n}_{k}_c, {n}_{k}_s' if refl[k] else 'nullptr, nullptr, nullptr, nullptr'
        table.append(f'    {{FFX_EFFECT_{eff}, {index}, {{reinterpret_cast<const uint8_t *>({n}_code), sizeof({n}_code), {len(refl["cb"])}, {len(refl["srv"])}, {len(refl["uav"])}, {len(refl["srvb"])}, {len(refl["uavb"])}, {len(refl["smp"])}, 0, {f("cb")}, {f("srv")}, {f("uav")}, {f("srvb")}, {f("uavb")}, {f("smp")}, nullptr, nullptr, nullptr, nullptr}}}},\n')
        print(n, os.path.basename(src), len(code), {k: [x[1] for x in v] for k, v in refl.items() if v})
o.append('static const struct { FfxEffect effect; uint32_t pass; FfxShaderBlob blob; } kBlobs[] = {\n' + ''.join(table) + '};\n')
open(here + '/src/shader_blobs.inl', 'w').write(''.join(o)); print(total, 'bytes')
