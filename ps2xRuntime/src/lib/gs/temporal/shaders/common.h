layout(push_constant) uniform P
{
    mat4 toPrev;      // this frame's screen (x, y, depth, 1) -> the last frame's
    ivec2 size;
    vec2 jitter, prevJitter;
    int scale;        // pixels here for one of the GS's
    uint flags;       // 1: there is a camera and a world, 2: tell the HUD by what changed after the world was finished
} p;
ivec2 clampAt(ivec2 at) { return clamp(at, ivec2(0), p.size - 1); }
vec3 cur(ivec2 at) { return texelFetch(curColor, clampAt(at), 0).rgb; }
// What is at pixel `at` now was at `at + mv` in the last frame, not counting the small shifts of the pictures.
vec3 prevAt(vec2 at, vec2 mv) { return textureLod(prevColor, (at - p.jitter + mv + p.prevJitter + 0.5) / vec2(p.size), 0.0).rgb; }
vec2 cameraMotion(vec2 at, float depth)
{
    if ((p.flags & 1u) == 0u) return vec2(0.0);
    vec2 s = at - p.jitter;
    vec4 q = p.toPrev * vec4(s, max(depth, 1.0 / 65536.0), 1.0);
    return q.w > 0.0 ? clamp(q.xy / q.w - s, -vec2(p.size), vec2(p.size)) : vec2(0.0);
}
