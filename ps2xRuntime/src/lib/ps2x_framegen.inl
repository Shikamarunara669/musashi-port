// Frame generation: a picture halfway between two finished ones, for screens above 60 Hz. It only needs the two
// pictures (the game has no motion vectors): the movement of 4x4 blocks is searched from coarse to fine in both
// directions, every block is pushed to its place halfway, and each pixel takes the movement under which both pictures
// agree best. OpenGL 3.3, fragment shaders only (macOS has no compute shaders in OpenGL).
#include <initializer_list>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "raylib.h"
#include "rlgl.h"

// The shaders are written for desktop OpenGL 3.3; Android has OpenGL ES 3.0, where only the head differs.
static std::string ps2xGlsl(const char *code)
{
    std::string s = code ? code : "";
#if defined(__ANDROID__)
    const std::string from = "#version 330";
    if (s.compare(0, from.size(), from) == 0)
        s.replace(0, from.size(), "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;");
#endif
    return s;
}
static unsigned int ps2xLoadGlsl(const char *vs, const char *fs)
{
    return rlLoadShaderCode(ps2xGlsl(vs).c_str(), ps2xGlsl(fs).c_str());
}
static Shader ps2xLoadShader(const char *fs) { return LoadShaderFromMemory(nullptr, ps2xGlsl(fs).c_str()); }

#include "ps2x_framegen_shaders.inl"

namespace ps2xfg
{
    static constexpr int kLevels = 5;
    struct Tex
    {
        unsigned int id = 0, fbo = 0;
        int w = 0, h = 0;
    };
    struct State
    {
        bool tried = false, ok = false;
        unsigned int down = 0, half = 0, match = 0, fine = 0, median = 0, splat = 0, warp = 0, vao = 0;
        int w = 0, h = 0, bw = 0, bh = 0; // the picture, and the blocks whose movement is searched
        Tex pyr[2][kLevels], flow[2][kLevels], clean[2][kLevels], pushed[2], out;
        unsigned int depth = 0;
        Texture2D prev{};
        bool havePrev = false;
        float hist[16] = {};
        uint32_t made = 0, cuts = 0;
    };
    static State g;

    static Tex makeTex(int w, int h, int format, unsigned int depth = 0)
    {
        Tex t;
        t.w = std::max(1, w);
        t.h = std::max(1, h);
        t.id = rlLoadTexture(nullptr, t.w, t.h, format, 1);
        rlTextureParameters(t.id, RL_TEXTURE_WRAP_S, RL_TEXTURE_WRAP_CLAMP);
        rlTextureParameters(t.id, RL_TEXTURE_WRAP_T, RL_TEXTURE_WRAP_CLAMP);
        t.fbo = rlLoadFramebuffer();
        rlFramebufferAttach(t.fbo, t.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
        if (depth)
            rlFramebufferAttach(t.fbo, depth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_RENDERBUFFER, 0);
        return t;
    }

    static void freeTex(Tex &t)
    {
        if (t.fbo)
            rlUnloadFramebuffer(t.fbo);
        if (t.id)
            rlUnloadTexture(t.id);
        t = Tex{};
    }

    static bool init()
    {
        if (g.tried)
            return g.ok;
        g.tried = true;
        g.down = ps2xLoadGlsl(kFgQuad, kFgDown);
        g.half = ps2xLoadGlsl(kFgQuad, kFgHalf);
        g.match = ps2xLoadGlsl(kFgQuad, kFgMatch);
        g.fine = ps2xLoadGlsl(kFgQuad, kFgMatchFine);
        g.median = ps2xLoadGlsl(kFgQuad, kFgMedian);
        g.splat = ps2xLoadGlsl(kFgSplatVs, kFgSplatFs);
        g.warp = ps2xLoadGlsl(kFgQuad, kFgWarp);
        g.vao = rlLoadVertexArray();
        const unsigned int fallback = rlGetShaderIdDefault();
        g.ok = g.vao != 0;
        for (unsigned int s : {g.down, g.half, g.match, g.fine, g.median, g.splat, g.warp})
            g.ok = g.ok && s != 0 && s != fallback;
        std::fprintf(stderr, "[framegen] shaders %s\n", g.ok ? "ready" : "failed");
        return g.ok;
    }

    static void size(int w, int h)
    {
        if (g.w == w && g.h == h)
            return;
        for (int d = 0; d < 2; ++d)
        {
            for (int k = 0; k < kLevels; ++k)
            {
                freeTex(g.pyr[d][k]);
                freeTex(g.flow[d][k]);
                freeTex(g.clean[d][k]);
            }
            freeTex(g.pushed[d]);
        }
        freeTex(g.out);
        if (g.depth)
            rlUnloadTexture(g.depth);
        g.w = w;
        g.h = h;
        const int f16 = RL_PIXELFORMAT_UNCOMPRESSED_R16G16B16A16;
        // Blocks of the same size on the screen for 512x448 and 1024x896.
        const int block = w > 700 ? 4 : 2;
        g.bw = w / block;
        g.bh = h / block;
        g.depth = rlLoadTextureDepth(g.bw, g.bh, true);
        for (int d = 0; d < 2; ++d)
        {
            for (int k = 0; k < kLevels; ++k)
                for (Tex *t : {&g.pyr[d][k], &g.flow[d][k], &g.clean[d][k]})
                    *t = makeTex(g.bw >> k, g.bh >> k, f16);
            g.pushed[d] = makeTex(g.bw, g.bh, f16, g.depth);
        }
        g.out = makeTex(w, h, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    }

    struct In
    {
        const char *name;
        unsigned int id;
        bool nearest;
    };
    static void use(unsigned int shader, const Tex &to, std::initializer_list<In> in)
    {
        rlEnableFramebuffer(to.fbo);
        rlViewport(0, 0, to.w, to.h);
        rlEnableShader(shader);
        int slot = 0;
        for (const In &i : in)
        {
            rlActiveTextureSlot(slot);
            rlEnableTexture(i.id);
            const int f = i.nearest ? RL_TEXTURE_FILTER_NEAREST : RL_TEXTURE_FILTER_LINEAR;
            rlTextureParameters(i.id, RL_TEXTURE_MIN_FILTER, f);
            rlTextureParameters(i.id, RL_TEXTURE_MAG_FILTER, f);
            rlEnableTexture(i.id);
            rlSetUniform(rlGetLocationUniform(shader, i.name), &slot, RL_SHADER_UNIFORM_INT, 1);
            ++slot;
        }
        rlEnableVertexArray(g.vao);
    }
    static void setInt(unsigned int shader, const char *n, int v) { rlSetUniform(rlGetLocationUniform(shader, n), &v, RL_SHADER_UNIFORM_INT, 1); }
    static void setFloat(unsigned int shader, const char *n, float v) { rlSetUniform(rlGetLocationUniform(shader, n), &v, RL_SHADER_UNIFORM_FLOAT, 1); }

    // Another scene or camera: the brightness of the picture is spread differently.
    static bool isCut(const uint8_t *px, uint32_t w, uint32_t h)
    {
        float now[16] = {};
        for (uint32_t y = h / 112u; y < h; y += h / 56u)
            for (uint32_t x = w / 128u; x < w; x += w / 64u)
            {
                const uint8_t *p = px + (static_cast<size_t>(y) * w + x) * 4u;
                now[(p[0] * 5u + p[1] * 9u + p[2] * 2u) >> 8]  += 1.0f;
            }
        float sum = 0.0f, diff = 0.0f;
        for (int i = 0; i < 16; ++i)
        {
            sum += now[i];
            diff += std::fabs(now[i] - g.hist[i]);
            g.hist[i] = now[i];
        }
        return diff > sum * 0.6f;
    }

    // The picture between `a` (older) and `b`, or null.
    static Texture2D *between(const Texture2D &a, const Texture2D &b)
    {
        if (!init() || a.width != b.width || a.height != b.height || b.width < 256 || b.height < 256)
            return nullptr;
        rlDrawRenderBatchActive();
        size(b.width, b.height);
        rlDisableColorBlend();
        rlDisableBackfaceCulling();
        rlDisableDepthTest();
        const unsigned int src[2] = {a.id, b.id};
        for (int d = 0; d < 2; ++d)
        {
            use(g.down, g.pyr[d][0], {{"a", src[d], false}});
            rlDrawVertexArray(0, 3);
            for (int k = 1; k < kLevels; ++k)
            {
                use(g.half, g.pyr[d][k], {{"a", g.pyr[d][k - 1].id, false}});
                rlDrawVertexArray(0, 3);
            }
        }
        for (int d = 0; d < 2; ++d)
        {
            for (int k = kLevels - 1; k >= 0; --k)
            {
                const bool top = k == kLevels - 1;
                const unsigned int s = k == 0 ? g.fine : g.match;
                use(s, g.flow[d][k], {{"a", g.pyr[d][k].id, false}, {"b", g.pyr[1 - d][k].id, false}, {"prev", top ? g.clean[d][0].id : g.clean[d][k + 1].id, true}});
                setInt(s, "range_", top ? 5 : 1);
                setInt(s, "first", top ? 1 : 0);
                rlDrawVertexArray(0, 3);
                use(g.median, g.clean[d][k], {{"a", g.flow[d][k].id, true}});
                rlDrawVertexArray(0, 3);
            }
            use(g.splat, g.pushed[d], {{"flow", g.clean[d][0].id, true}, {"wide", g.clean[d][kLevels - 2].id, false}});
            rlClearColor(0, 0, 0, 0);
            rlEnableDepthTest();
            rlEnableDepthMask();
            rlClearScreenBuffers();
            setFloat(g.splat, "grow", 1.35f);
            setFloat(g.splat, "dir", d == 0 ? 1.0f : -1.0f);
            rlDrawVertexArray(0, g.bw * g.bh * 6);
            rlDisableDepthTest();
        }
        use(g.warp, g.out, {{"a", a.id, false}, {"b", b.id, false}, {"fa", g.pushed[0].id, true}, {"fb", g.pushed[1].id, true}});
        rlDrawVertexArray(0, 3);
        rlDisableVertexArray();
        rlDisableShader();
        for (int s = 3; s >= 0; --s)
        {
            rlActiveTextureSlot(s);
            rlDisableTexture();
        }
        rlDisableFramebuffer();
        rlViewport(0, 0, GetRenderWidth(), GetRenderHeight());
        rlEnableColorBlend();
        rlEnableBackfaceCulling();
        static Texture2D t;
        t = Texture2D{g.out.id, g.w, g.h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
        ++g.made;
        return &t;
    }

    // Is there room for more pictures on this screen? PS2X_FG_FORCE=1: always (tests).
    static bool screenFast()
    {
        static const bool force = std::getenv("PS2X_FG_FORCE") != nullptr;
#if defined(__ANDROID__)
        return false; // too much for a phone
#endif
        return force || GetMonitorRefreshRate(GetCurrentMonitor()) >= 90;
    }
    // On a slower screen it can still run on Windows and Linux, without V-Sync (which would hold the game at half speed);
    // the screen then leaves out about half of the pictures.
    static bool possible()
    {
#if defined(__APPLE__)
        return screenFast();
#else
        return true;
#endif
    }
}
