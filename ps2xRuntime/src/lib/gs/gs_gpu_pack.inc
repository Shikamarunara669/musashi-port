// CPU side of the GPU GS rasterizers (shared by the Vulkan and Metal back ends): the primitive records
// the shaders read, packed with exactly the setup arithmetic of GSCpuBackend. Included inside an anonymous
// namespace; needs runtime/gs/ps2_gs_common.h, <algorithm>, <chrono>, <cmath>, <vector>.
    // Must match struct GpuPrim in the shader: 4-byte fields only.
    struct GpuPrim
    {
        uint32_t kind;
        uint32_t flags;
        int32_t bx0, by0, bx1, by1;
        int32_t ux0, uy0;
        float spriteW, spriteH;
        float u0f, v0f, u1f, v1f;
        float fx2, fy2, A0, B0, A1, B1, winding, invAbsDenom;
        float vr[3], vg[3], vb[3], va[3], vfog[3];
        float vs[3], vt[3], vq[3], vu[3], vv[3];
        float zhi[3], zlo[3];
        uint32_t flatRGBA;
        uint32_t flatFog;
        uint32_t flatZ;
        uint32_t fbp, fbw, fpsm, zbp, zpsm, fbmsk;
        int32_t scx0, scx1, scy0, scy1;
        uint32_t test;
        uint32_t ztestMethod;
        uint32_t blend;
        uint32_t fogColor;
        uint32_t tfx;
        uint32_t tbp0, tbw, tpsm, texW, texH;
        uint32_t wrap;
        uint32_t minU, maxU, minV, maxV;
        uint32_t texa;
        int32_t clutOffset;
        uint32_t pad0, pad1;
    };
    static_assert(sizeof(GpuPrim) == 360, "GpuPrim must match the shader struct");

    struct GpuParams
    {
        uint32_t tileX0, tileY0, tilesX, tilesY;
        uint32_t mode;
    };

    constexpr uint32_t F_IIP = 1u, F_TME = 2u, F_FST = 4u, F_FGE = 8u, F_ABE = 16u, F_PABE = 32u, F_LINEAR = 64u,
                       F_ZMASK = 128u, F_FBA = 256u, F_TCC = 512u, F_DATE_READ = 1024u, F_FB16 = 2048u;
    constexpr int kTile = 8; // must match GS_TILE in the shader
    constexpr int kMaxCoord = 2047;

    bool isTarget(uint32_t psm)
    {
        switch (psm)
        {
        case GS_PSM_CT32: case GS_PSM_CT24: case GS_PSM_CT16: case GS_PSM_CT16S:
        case GS_PSM_Z32: case GS_PSM_Z24: case GS_PSM_Z16: case GS_PSM_Z16S:
            return true;
        default:
            return false;
        }
    }

    bool isIndexed(uint32_t psm)
    {
        return psm == GS_PSM_T4 || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH || psm == GS_PSM_T8 || psm == GS_PSM_T8H;
    }

    uint32_t ztestMethodOf(const GSContext &ctx)
    {
        return ((ctx.test >> 16) & 1u) != 0u ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
    }

    float fabsQ(float q)
    {
        return (std::fabs(q) > 1.0e-8f) ? q : 1.0f;
    }

    void splitZ(double z, float &hi, float &lo)
    {
        hi = static_cast<float>(z);
        lo = static_cast<float>(z - static_cast<double>(hi));
    }

    // The state shared by every pixel of a primitive (MakePixelPipeline, MakeTextureSampler).
    void packState(GpuPrim &g, const GSDrawState &state, int32_t clutIndex)
    {
        const GSContext &ctx = state.context;
        g.flags = 0u;
        if (state.prim.iip) g.flags |= F_IIP;
        if (state.prim.tme) g.flags |= F_TME;
        if (state.prim.fst) g.flags |= F_FST;
        if (state.prim.fge) g.flags |= F_FGE;
        if (state.prim.abe) g.flags |= F_ABE;
        if (state.pabe) g.flags |= F_PABE;
        if (state.linearFilter) g.flags |= F_LINEAR;
        if (ctx.zbuf.zmask) g.flags |= F_ZMASK;
        if ((ctx.fba & 1ull) != 0ull && ctx.frame.psm != GS_PSM_CT24) g.flags |= F_FBA;
        if (ctx.tex0.tcc != 0u) g.flags |= F_TCC;
        if (((ctx.test >> 14) & 1u) != 0u &&
            (ctx.frame.psm == GS_PSM_CT32 || ctx.frame.psm == GS_PSM_CT16 || ctx.frame.psm == GS_PSM_CT16S))
            g.flags |= F_DATE_READ;
        if (GSInternal::bitsPerPixel(ctx.frame.psm) == 16u) g.flags |= F_FB16;
        g.fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        g.fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
        g.fpsm = ctx.frame.psm;
        g.zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
        g.zpsm = ctx.zbuf.psm;
        g.fbmsk = ctx.frame.fbmsk;
        g.scx0 = ctx.scissor.x0;
        g.scx1 = ctx.scissor.x1;
        g.scy0 = ctx.scissor.y0;
        g.scy1 = ctx.scissor.y1;
        g.test = static_cast<uint32_t>(ctx.test);
        g.ztestMethod = ztestMethodOf(ctx);
        const uint64_t a = ctx.alpha;
        g.blend = static_cast<uint32_t>(a & 0xFFu) | (static_cast<uint32_t>((a >> 32) & 0xFFu) << 8);
        g.fogColor = state.fogR | (state.fogG << 8) | (state.fogB << 16);
        g.tfx = ctx.tex0.tfx;
        g.tbp0 = ctx.tex0.tbp0;
        g.tbw = ctx.tex0.tbw;
        g.tpsm = ctx.tex0.psm;
        g.texW = state.textureWidth;
        g.texH = state.textureHeight;
        const uint64_t clamp = ctx.clamp;
        g.wrap = static_cast<uint32_t>(clamp & 0xFu);
        g.minU = static_cast<uint32_t>((clamp >> 4) & 0x3FFu);
        g.maxU = static_cast<uint32_t>((clamp >> 14) & 0x3FFu);
        g.minV = static_cast<uint32_t>((clamp >> 24) & 0x3FFu);
        g.maxV = static_cast<uint32_t>((clamp >> 34) & 0x3FFu);
        g.texa = state.texa.ta0 | (state.texa.ta1 << 8) | ((state.texa.aem ? 1u : 0u) << 16);
        g.clutOffset = (state.prim.tme && isIndexed(ctx.tex0.psm) && clutIndex >= 0) ? clutIndex * 256 : -1;
    }

    uint32_t packRGBA(const GSVertex &v)
    {
        return static_cast<uint32_t>(v.r) | (static_cast<uint32_t>(v.g) << 8) | (static_cast<uint32_t>(v.b) << 16) |
               (static_cast<uint32_t>(v.a) << 24);
    }

    // Appends the GPU records of one primitive, with exactly the setup arithmetic of DrawSprite,
    // DrawTriangle, DrawLine and the point case of DrawPrimitiveRows. Returns how many it added.
    size_t packPrimitive(std::vector<GpuPrim> &out, const GSPrimitiveBatch &batch, int32_t clutIndex)
    {
        const GSDrawState &state = batch.state;
        const GSContext &ctx = state.context;
        const int ofx = ctx.xyoffset.ofx >> 4;
        const int ofy = ctx.xyoffset.ofy >> 4;
        GpuPrim g{};
        packState(g, state, clutIndex);

        switch (state.prim.type)
        {
        case GS_PRIM_SPRITE:
        {
            const GSVertex &v0 = batch.vertices[0];
            const GSVertex &v1 = batch.vertices[1];
            int x0 = static_cast<int>(v0.x) - ofx;
            int y0 = static_cast<int>(v0.y) - ofy;
            int x1 = static_cast<int>(v1.x) - ofx;
            int y1 = static_cast<int>(v1.y) - ofy;
            if (x0 > x1) std::swap(x0, x1);
            if (y0 > y1) std::swap(y0, y1);
            const int spanX = std::max(1, x1 - x0);
            const int spanY = std::max(1, y1 - y0);
            const int ux1 = x0 + spanX - 1;
            const int uy1 = y0 + spanY - 1;
            if (ux1 < ctx.scissor.x0 || x0 > ctx.scissor.x1 || uy1 < ctx.scissor.y0 || y0 > ctx.scissor.y1)
                return 0u;
            g.kind = 1u;
            g.bx0 = GSInternal::clampInt(x0, ctx.scissor.x0, ctx.scissor.x1);
            g.by0 = GSInternal::clampInt(y0, ctx.scissor.y0, ctx.scissor.y1);
            g.bx1 = GSInternal::clampInt(ux1, ctx.scissor.x0, ctx.scissor.x1);
            g.by1 = GSInternal::clampInt(uy1, ctx.scissor.y0, ctx.scissor.y1);
            g.ux0 = x0;
            g.uy0 = y0;
            g.flatRGBA = packRGBA(v1);
            g.flatFog = v1.fog;
            g.flatZ = static_cast<uint32_t>(v1.z);
            if (state.prim.tme)
            {
                const int texW = state.textureWidth;
                const int texH = state.textureHeight;
                if (state.prim.fst)
                {
                    g.u0f = static_cast<float>(v0.u >> 4);
                    g.v0f = static_cast<float>(v0.v >> 4);
                    g.u1f = static_cast<float>(v1.u >> 4);
                    g.v1f = static_cast<float>(v1.v >> 4);
                }
                else
                {
                    const float q0 = fabsQ(v0.q);
                    const float q1 = fabsQ(v1.q);
                    g.u0f = (v0.s / q0) * static_cast<float>(texW);
                    g.v0f = (v0.t / q0) * static_cast<float>(texH);
                    g.u1f = (v1.s / q1) * static_cast<float>(texW);
                    g.v1f = (v1.t / q1) * static_cast<float>(texH);
                }
                g.spriteW = std::max(1.0f, static_cast<float>(spanX));
                g.spriteH = std::max(1.0f, static_cast<float>(spanY));
            }
            out.push_back(g);
            return 1u;
        }
        case GS_PRIM_TRIANGLE:
        case GS_PRIM_TRISTRIP:
        case GS_PRIM_TRIFAN:
        {
            const GSVertex &v0 = batch.vertices[0];
            const GSVertex &v1 = batch.vertices[1];
            const GSVertex &v2 = batch.vertices[2];
            const float fx0 = v0.x - static_cast<float>(ofx);
            const float fy0 = v0.y - static_cast<float>(ofy);
            const float fx1 = v1.x - static_cast<float>(ofx);
            const float fy1 = v1.y - static_cast<float>(ofy);
            const float fx2 = v2.x - static_cast<float>(ofx);
            const float fy2 = v2.y - static_cast<float>(ofy);
            g.bx0 = GSInternal::clampInt(static_cast<int>(std::floor(std::min({fx0, fx1, fx2}))), ctx.scissor.x0, ctx.scissor.x1);
            g.bx1 = GSInternal::clampInt(static_cast<int>(std::ceil(std::max({fx0, fx1, fx2}))), ctx.scissor.x0, ctx.scissor.x1);
            g.by0 = GSInternal::clampInt(static_cast<int>(std::floor(std::min({fy0, fy1, fy2}))), ctx.scissor.y0, ctx.scissor.y1);
            g.by1 = GSInternal::clampInt(static_cast<int>(std::ceil(std::max({fy0, fy1, fy2}))), ctx.scissor.y0, ctx.scissor.y1);
            const float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
            if (std::fabs(denom) < 0.001f)
                return 0u;
            g.kind = 2u;
            g.winding = (denom < 0.0f) ? -1.0f : 1.0f;
            g.invAbsDenom = 1.0f / std::fabs(denom);
            g.fx2 = fx2;
            g.fy2 = fy2;
            g.A0 = fy1 - fy2;
            g.B0 = fx2 - fx1;
            g.A1 = fy2 - fy0;
            g.B1 = fx0 - fx2;
            const GSVertex *v[3] = {&v0, &v1, &v2};
            for (int i = 0; i < 3; ++i)
            {
                g.vr[i] = v[i]->r;
                g.vg[i] = v[i]->g;
                g.vb[i] = v[i]->b;
                g.va[i] = v[i]->a;
                g.vfog[i] = v[i]->fog;
                g.vs[i] = v[i]->s;
                g.vt[i] = v[i]->t;
                g.vq[i] = v[i]->q;
                g.vu[i] = v[i]->u;
                g.vv[i] = v[i]->v;
                splitZ(v[i]->z, g.zhi[i], g.zlo[i]);
            }
            g.flatRGBA = packRGBA(v2);
            out.push_back(g);
            return 1u;
        }
        case GS_PRIM_POINT:
        {
            const GSVertex &v = batch.vertices[0];
            g.kind = 0u;
            g.bx0 = g.bx1 = static_cast<int>(v.x) - ofx;
            g.by0 = g.by1 = static_cast<int>(v.y) - ofy;
            g.flatRGBA = packRGBA(v);
            g.flatFog = v.fog;
            g.flatZ = static_cast<uint32_t>(v.z);
            out.push_back(g);
            return 1u;
        }
        case GS_PRIM_LINE:
        case GS_PRIM_LINESTRIP:
        {
            // Bresenham as DrawLine, one point record per pixel.
            const GSVertex &v0 = batch.vertices[0];
            const GSVertex &v1 = batch.vertices[1];
            int x0 = static_cast<int>(v0.x) - ofx;
            int y0 = static_cast<int>(v0.y) - ofy;
            const int x1 = static_cast<int>(v1.x) - ofx;
            const int y1 = static_cast<int>(v1.y) - ofy;
            const int dx = std::abs(x1 - x0);
            const int dy = -std::abs(y1 - y0);
            const int sx = (x0 < x1) ? 1 : -1;
            const int sy = (y0 < y1) ? 1 : -1;
            int err = dx + dy;
            int totalSteps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
            if (totalSteps == 0)
                totalSteps = 1;
            size_t added = 0u;
            for (int step = 0;; ++step)
            {
                const float t = static_cast<float>(step) / static_cast<float>(totalSteps);
                uint8_t r, gg, b, a;
                if (state.prim.iip)
                {
                    r = GSInternal::clampU8(static_cast<int>(v0.r + (v1.r - v0.r) * t));
                    gg = GSInternal::clampU8(static_cast<int>(v0.g + (v1.g - v0.g) * t));
                    b = GSInternal::clampU8(static_cast<int>(v0.b + (v1.b - v0.b) * t));
                    a = GSInternal::clampU8(static_cast<int>(v0.a + (v1.a - v0.a) * t));
                }
                else
                {
                    r = v1.r; gg = v1.g; b = v1.b; a = v1.a;
                }
                const double z = (v0.z + (v1.z - v0.z) * t);
                GpuPrim p = g;
                p.kind = 0u;
                p.bx0 = p.bx1 = x0;
                p.by0 = p.by1 = y0;
                p.flatRGBA = r | (gg << 8) | (b << 16) | (static_cast<uint32_t>(a) << 24);
                p.flatFog = GSInternal::clampU8(static_cast<int>(v0.fog + (v1.fog - v0.fog) * t));
                p.flatZ = static_cast<uint32_t>(z);
                out.push_back(p);
                ++added;
                if (x0 == x1 && y0 == y1)
                    break;
                const int e2 = 2 * err;
                if (e2 >= dy) { err += dy; x0 += sx; }
                if (e2 <= dx) { err += dx; y0 += sy; }
            }
            return added;
        }
        default:
            return 0u;
        }
    }

    uint64_t nowNs()
    {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }

