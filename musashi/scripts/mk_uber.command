#!/bin/bash
# Compiles shader_work/ubershader.comp and embeds it (gs/shaders/pgs_extra_spirv.hpp), then runs abl.command.
C="$(cd "$(dirname "$0")" && pwd)"; P=$HOME/PS2Recomp/ps2xRuntime/third_party/parallel-gs
G=$HOME/PS2Recomp/tools_ext/glslang/build/StandAlone/glslang
DEF="$(cat "$C/.uber_def" 2>/dev/null)"
{ date; sed "1a\\
#extension GL_GOOGLE_include_directive : require
" "$C/shader_work/ubershader.comp" > "$P/gs/shaders/_uber_tmp.comp"; sed "1,/^#version.*/{/^#version/a\\
#extension GL_GOOGLE_include_directive : require
}" "$P/gs/shaders/sample_circuit.frag" > "$P/gs/shaders/_sample_tmp.frag"; cp "$C/shader_work/uber_loop.h" "$P/gs/shaders/uber_loop.h"
"$G" -V --target-env vulkan1.1 -DFEEDBACK_COLOR=0 -DFEEDBACK_DEPTH=0 $DEF -I"$P/gs/shaders" -I"$P/Granite/assets/shaders/inc" -o "$C/uber_new.spv" "$P/gs/shaders/_uber_tmp.comp" && \
"$G" -V -S frag --target-env vulkan1.1 -DPROMOTED=0 -I"$P/gs/shaders" -o "$C/sample_circuit.spv" "$P/gs/shaders/_sample_tmp.frag" && \
"$G" -V -S frag --target-env vulkan1.1 -DPROMOTED=1 -I"$P/gs/shaders" -o "$C/sample_circuit_p.spv" "$P/gs/shaders/_sample_tmp.frag" && \
python3 "$C/tools/spv2hpp.py" "$P/gs/shaders/pgs_extra_spirv.hpp" pgs_spv_ubershader="$C/uber_new.spv" pgs_spv_clut_write_par="$C/clut_par.spv" pgs_spv_buffer_ops="$C/buffer_ops.spv" pgs_spv_multi_fill="$C/multi_fill.spv" pgs_spv_sample_circuit="$C/sample_circuit.spv" pgs_spv_sample_circuit_promoted="$C/sample_circuit_p.spv" && echo EMBEDDED; } > "$C/mk_uber.txt" 2>&1
exec bash "$C/abl.command"
