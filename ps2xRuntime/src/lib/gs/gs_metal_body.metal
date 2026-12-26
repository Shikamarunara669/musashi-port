// ---- GS rasterizer on the GPU: a port of GSCpuBackend's per-pixel pipeline ----
// One thread per pixel walks its tile's primitives in submission order, so every pixel sees the
// same sequence of writes as the CPU rasterizer and no two threads touch the same target word.

#define GS_TILE 8u

struct GpuPrim
{
    uint kind;            // 0 point, 1 sprite, 2 triangle
    uint flags;           // see F_*
    int bx0, by0, bx1, by1; // pixels to consider (inclusive)
    // sprite
    int ux0, uy0;
    float spriteW, spriteH;
    float u0f, v0f, u1f, v1f;
    // triangle
    float fx2, fy2, A0, B0, A1, B1, winding, invAbsDenom;
    float vr[3], vg[3], vb[3], va[3], vfog[3];
    float vs[3], vt[3], vq[3], vu[3], vv[3];
    float zhi[3], zlo[3];
    // point / sprite / flat
    uint flatRGBA;
    uint flatFog;
    uint flatZ;
    // pixel state
    uint fbp, fbw, fpsm, zbp, zpsm, fbmsk;
    int scx0, scx1, scy0, scy1;
    uint test;
    uint ztestMethod;
    uint blend;           // asel | bsel<<2 | csel<<4 | dsel<<6 | fix<<8
    uint fogColor;        // r | g<<8 | b<<16
    uint tfx;
    // texture
    uint tbp0, tbw, tpsm, texW, texH;
    uint wrap;            // wrapU | wrapV<<2
    uint minU, maxU, minV, maxV;
    uint texa;            // ta0 | ta1<<8 | aem<<16
    int clutOffset;
    uint pad0, pad1;
};

constant uint F_IIP = 1u, F_TME = 2u, F_FST = 4u, F_FGE = 8u, F_ABE = 16u, F_PABE = 32u, F_LINEAR = 64u,
              F_ZMASK = 128u, F_FBA = 256u, F_TCC = 512u, F_DATE_READ = 1024u, F_FB16 = 2048u;

struct GpuParams
{
    uint tileX0, tileY0, tilesX, tilesY;
    uint mode; // PS2X_GPU_EXPERIMENT timing modes: 0 normal, 1 skip all pixel work, 2 skip textured primitives
};

// ---------------- swizzled addressing (ps2_gs_memory.h) ----------------

#define GS_ADDR(PW, PH, CW, CH, BW_, BH_, BT, CT, UB, BO, PB)                                          \
    {                                                                                                \
        uint page = bp / 32u + (y / PH) * ((bw * 64u) / PW) + x / PW;                                \
        uint yy = y % PH, xx = x % PW;                                                               \
        uint pix = page * (PW * PH) + ((bp % 32u) + uint(BT[(yy / CH) % BH_][(xx / CW) % BW_])) * (CW * CH) + \
                   uint(CT[yy % CH][xx % CW]);                                                       \
        uint bits = pix * UB + BO;                                                                   \
        shift = bits % 8u;                                                                           \
        return (bits / 8u) & (0x400000u - PB);                                                       \
    }

inline uint gsByteAddr(uint psm, uint bp, uint bw, uint x, uint y, thread uint &shift)
{
    switch (psm)
    {
    case 0x00u: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableC32, ColumnTable32, 32u, 0u, 4u)
    case 0x01u: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableC32, ColumnTable32, 32u, 0u, 4u)
    case 0x1Bu: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableC32, ColumnTable32, 32u, 24u, 1u)
    case 0x24u: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableC32, ColumnTable32, 32u, 24u, 1u)
    case 0x2Cu: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableC32, ColumnTable32, 32u, 28u, 1u)
    case 0x30u: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableZ32, ColumnTable32, 32u, 0u, 4u)
    case 0x31u: GS_ADDR(64u, 32u, 8u, 8u, 8u, 4u, BlockTableZ32, ColumnTable32, 32u, 0u, 4u)
    case 0x02u: GS_ADDR(64u, 64u, 16u, 8u, 4u, 8u, BlockTableC16, ColumnTable16, 16u, 0u, 2u)
    case 0x0Au: GS_ADDR(64u, 64u, 16u, 8u, 4u, 8u, BlockTableC16S, ColumnTable16, 16u, 0u, 2u)
    case 0x32u: GS_ADDR(64u, 64u, 16u, 8u, 4u, 8u, BlockTableZ16, ColumnTable16, 16u, 0u, 2u)
    case 0x3Au: GS_ADDR(64u, 64u, 16u, 8u, 4u, 8u, BlockTableZ16S, ColumnTable16, 16u, 0u, 2u)
    case 0x13u: GS_ADDR(128u, 64u, 16u, 16u, 8u, 4u, BlockTableP8, ColumnTable8, 8u, 0u, 1u)
    case 0x14u: GS_ADDR(128u, 128u, 32u, 16u, 4u, 8u, BlockTableP4, ColumnTable4, 4u, 0u, 1u)
    default:
        shift = 0u;
        return 0xFFFFFFFFu;
    }
}

inline uint rd32(device const uchar *vram, uint off) { return *(device const uint *)(vram + off); }
inline uint rd16(device const uchar *vram, uint off) { return uint(*(device const ushort *)(vram + off)); }

// PixelStorageTraits::Read for a texture fetch (ReadTexture).
inline uint readTexel(device const uchar *vram, uint psm, uint bp, uint bw, uint x, uint y)
{
    uint shift;
    const uint off = gsByteAddr(psm, bp, bw, x, y, shift);
    switch (psm)
    {
    case 0x00u: case 0x30u: return rd32(vram, off);
    case 0x01u: case 0x31u: return rd32(vram, off) & 0x00FFFFFFu;
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au: return rd16(vram, off);
    case 0x13u: case 0x1Bu: return uint(vram[off]);
    case 0x14u: case 0x24u: case 0x2Cu: return (uint(vram[off]) >> shift) & 0x0Fu;
    default: return 0u;
    }
}

inline uint readTarget(device const uchar *vram, uint psm, uint off)
{
    switch (psm)
    {
    case 0x01u: case 0x31u: return rd32(vram, off) & 0x00FFFFFFu;
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au: return rd16(vram, off);
    default: return rd32(vram, off);
    }
}

inline void writeTarget(device uchar *vram, uint psm, uint off, uint value)
{
    switch (psm)
    {
    case 0x01u: case 0x31u:
    {
        device uint *w = (device uint *)(vram + off);
        *w = (*w & 0xFF000000u) | (value & 0x00FFFFFFu);
        break;
    }
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au:
        *(device ushort *)(vram + off) = ushort(value);
        break;
    default:
        *(device uint *)(vram + off) = value;
        break;
    }
}

// ---------------- helpers (gs_cpu_backend.cpp) ----------------

inline int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline uint clampU8(int v) { return uint(v < 0 ? 0 : (v > 255 ? 255 : v)); }
inline float fabsQ(float q) { return (fabs(q) > 1.0e-8f) ? q : 1.0f; }

inline uint rgba5551To8888(uint c)
{
    return (((c >> 0) & 0x1Fu) << 3) | ((((c >> 5) & 0x1Fu) << 3) << 8) | ((((c >> 10) & 0x1Fu) << 3) << 16) |
           ((((c >> 15) & 0x1u) << 7) << 24);
}

inline uint rgba8888To5551(uint c)
{
    return (((c >> 0) & 0xFFu) >> 3) | ((((c >> 8) & 0xFFu) >> 3) << 5) | ((((c >> 16) & 0xFFu) >> 3) << 10) |
           ((((c >> 24) & 0xFFu) >> 7) << 15);
}

inline uint applyTexa(uint texa, uint psm, uint texel)
{
    if (psm == 0x00u)
        return texel;
    const uint r = texel & 0xFFu, g = (texel >> 8) & 0xFFu, b = (texel >> 16) & 0xFFu;
    const bool rgbZero = r == 0u && g == 0u && b == 0u;
    uint a = (texel >> 24) & 0xFFu;
    const uint ta0 = texa & 0xFFu, ta1 = (texa >> 8) & 0xFFu;
    const bool aem = ((texa >> 16) & 1u) != 0u;
    if (psm == 0x01u)
        a = (aem && rgbZero) ? 0u : ta0;
    else if (psm == 0x02u || psm == 0x0Au)
        a = (a & 0x80u) != 0u ? ta1 : ((aem && rgbZero) ? 0u : ta0);
    return (texel & 0x00FFFFFFu) | (a << 24);
}

inline int wrapCoord(int c, int size, uint mode, uint rmin, uint rmax)
{
    switch (mode & 3u)
    {
    case 0u: return int(uint(c) & uint(size - 1));
    case 1u: return clampInt(c, 0, size - 1);
    case 2u: return min(max(c, int(rmin)), int(rmax));
    default: return int((uint(c) & rmin) | rmax);
    }
}

struct Axis
{
    int c0;
    int c1;
    float frac;
};

inline Axis prepareAxis(float coordinate, int size, uint mode, uint rmin, uint rmax, bool linear)
{
    Axis a;
    a.c1 = 0;
    a.frac = 0.0f;
    if (!linear)
    {
        a.c0 = wrapCoord(int(coordinate), size, mode, rmin, rmax);
        return a;
    }
    const float sample = coordinate - 0.5f;
    const int c0 = int(floor(sample));
    a.frac = sample - float(c0);
    a.c0 = wrapCoord(c0, size, mode, rmin, rmax);
    a.c1 = wrapCoord(c0 + 1, size, mode, rmin, rmax);
    return a;
}

inline uint convertTexel(constant GpuPrim &p, device const uint *cluts, uint raw)
{
    if (p.clutOffset >= 0)
        return cluts[uint(p.clutOffset) + (raw & 0xFFu)];
    switch (p.tpsm)
    {
    case 0x00u: case 0x30u: case 0x01u: case 0x31u:
        return applyTexa(p.texa, p.tpsm, raw);
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au:
        return applyTexa(p.texa, p.tpsm, rgba5551To8888(raw));
    default:
        return 0xFFFF00FFu;
    }
}

inline uint lerpTexels(uint c00, uint c10, uint c01, uint c11, float fx, float fy)
{
    uint out = 0u;
    for (uint s = 0u; s < 32u; s += 8u)
    {
        const float f00 = float((c00 >> s) & 0xFFu), f10 = float((c10 >> s) & 0xFFu);
        const float f01 = float((c01 >> s) & 0xFFu), f11 = float((c11 >> s) & 0xFFu);
        const float top = fma(f10 - f00, fx, f00);
        const float bottom = fma(f11 - f01, fx, f01);
        const int v = int(round(fma(bottom - top, fy, top)));
        out |= clampU8(v) << s;
    }
    return out;
}

inline uint sampleAxes(device const uchar *vram, constant GpuPrim &p, device const uint *cluts, Axis u, Axis v)
{
    if ((p.flags & F_LINEAR) == 0u)
        return convertTexel(p, cluts, readTexel(vram, p.tpsm, p.tbp0, p.tbw, uint(u.c0), uint(v.c0)));
    const uint c00 = convertTexel(p, cluts, readTexel(vram, p.tpsm, p.tbp0, p.tbw, uint(u.c0), uint(v.c0)));
    const uint c10 = convertTexel(p, cluts, readTexel(vram, p.tpsm, p.tbp0, p.tbw, uint(u.c1), uint(v.c0)));
    const uint c01 = convertTexel(p, cluts, readTexel(vram, p.tpsm, p.tbp0, p.tbw, uint(u.c0), uint(v.c1)));
    const uint c11 = convertTexel(p, cluts, readTexel(vram, p.tpsm, p.tbp0, p.tbw, uint(u.c1), uint(v.c1)));
    return lerpTexels(c00, c10, c01, c11, u.frac, v.frac);
}

inline uint4 combineTexture(constant GpuPrim &p, uint4 vc, uint texel)
{
    const int tr = int(texel & 0xFFu), tg = int((texel >> 8) & 0xFFu), tb = int((texel >> 16) & 0xFFu), ta = int(texel >> 24);
    const int vr = int(vc.x), vg = int(vc.y), vb = int(vc.z), va = int(vc.w);
    const bool tcc = (p.flags & F_TCC) != 0u;
    switch (p.tfx)
    {
    case 0u:
        return uint4(clampU8((tr * vr) >> 7), clampU8((tg * vg) >> 7), clampU8((tb * vb) >> 7),
                     tcc ? clampU8((ta * va) >> 7) : uint(va));
    case 2u:
        return uint4(clampU8(((tr * vr) >> 7) + va), clampU8(((tg * vg) >> 7) + va), clampU8(((tb * vb) >> 7) + va),
                     tcc ? clampU8(ta + va) : uint(va));
    case 3u:
        return uint4(clampU8(((tr * vr) >> 7) + va), clampU8(((tg * vg) >> 7) + va), clampU8(((tb * vb) >> 7) + va),
                     tcc ? uint(ta) : uint(va));
    default:
        return uint4(uint(tr), uint(tg), uint(tb), tcc ? uint(ta) : uint(va));
    }
}

inline bool passesAlphaTest(uint test, uint alpha)
{
    if ((test & 1u) == 0u)
        return true;
    const uint aref = (test >> 4) & 0xFFu;
    switch ((test >> 1) & 7u)
    {
    case 0u: return false;
    case 1u: return true;
    case 2u: return alpha < aref;
    case 3u: return alpha <= aref;
    case 4u: return alpha == aref;
    case 5u: return alpha >= aref;
    case 6u: return alpha > aref;
    default: return alpha != aref;
    }
}

// The pixel pipeline: WritePixelFor.
inline void writePixel(device uchar *vram, constant GpuPrim &p, int x, int y, uint z, uint r, uint g, uint b, uint a, uint fog)
{
    if (x < p.scx0 || x > p.scx1 || y < p.scy0 || y > p.scy1)
        return;
    if ((p.flags & F_FGE) != 0u)
    {
        const uint inv = 255u - fog;
        r = ((fog * r) >> 8) + ((inv * (p.fogColor & 0xFFu)) >> 8);
        g = ((fog * g) >> 8) + ((inv * ((p.fogColor >> 8) & 0xFFu)) >> 8);
        b = ((fog * b) >> 8) + ((inv * ((p.fogColor >> 16) & 0xFFu)) >> 8);
        r &= 0xFFu; g &= 0xFFu; b &= 0xFFu;
    }
    bool writeRgb = true, writeAlpha = true, writeDepth = true;
    if (!passesAlphaTest(p.test, a))
    {
        switch ((p.test >> 12) & 3u)
        {
        case 1u: writeRgb = true; writeAlpha = true; writeDepth = false; break;
        case 2u: writeRgb = false; writeAlpha = false; writeDepth = true; break;
        case 3u:
            writeRgb = true; writeAlpha = p.fpsm != 0x00u; writeDepth = false;
            break;
        default: return;
        }
    }
    const bool writesFb = writeRgb || writeAlpha;
    if (!writesFb && !writeDepth)
        return;
    const bool abe = (p.flags & F_ABE) != 0u;
    const bool preserveDA = writeRgb && !writeAlpha && p.fpsm == 0x00u;
    const bool frmw = (p.flags & F_DATE_READ) != 0u || (writesFb && (p.fbmsk != 0u || abe || preserveDA));
    uint shift;
    const uint fOff = gsByteAddr(p.fpsm, p.fbp, p.fbw, uint(x), uint(y), shift);
    uint raw = 0u, fbrgba = 0u;
    if (frmw)
    {
        raw = readTarget(vram, p.fpsm, fOff);
        fbrgba = raw;
        if ((p.flags & F_FB16) != 0u)
            fbrgba = rgba5551To8888(fbrgba);
        else if (p.fpsm == 0x01u)
            fbrgba |= 0x80000000u;
    }
    if (((p.test >> 14) & 1u) != 0u)
    {
        const bool datm = ((p.test >> 15) & 1u) != 0u;
        if (p.fpsm == 0x00u && (((raw >> 31) & 1u) != 0u) != datm)
            return;
        if ((p.fpsm == 0x02u || p.fpsm == 0x0Au) && (((raw >> 15) & 1u) != 0u) != datm)
            return;
    }
    uint zOff = 0u;
    switch (p.ztestMethod)
    {
    case 0u: return;
    case 1u: break;
    case 2u:
        zOff = gsByteAddr(p.zpsm, p.zbp, p.fbw, uint(x), uint(y), shift);
        if (!(z >= readTarget(vram, p.zpsm, zOff))) return;
        break;
    default:
        zOff = gsByteAddr(p.zpsm, p.zbp, p.fbw, uint(x), uint(y), shift);
        if (!(z > readTarget(vram, p.zpsm, zOff))) return;
        break;
    }
    if (writesFb)
    {
        if (abe)
        {
            const int dr = int(fbrgba & 0xFFu), dg = int((fbrgba >> 8) & 0xFFu), db = int((fbrgba >> 16) & 0xFFu), da = int(fbrgba >> 24);
            if (!((p.flags & F_PABE) != 0u && (a & 0x80u) == 0u))
            {
                const uint asel = p.blend & 3u, bsel = (p.blend >> 2) & 3u, csel = (p.blend >> 4) & 3u, dsel = (p.blend >> 6) & 3u;
                const int fix = int((p.blend >> 8) & 0xFFu);
                const int cA = csel == 0u ? int(a) : (csel == 1u ? da : fix);
                const int sr = int(r), sg = int(g), sb = int(b);
                const int ar = asel == 0u ? sr : (asel == 1u ? dr : 0), br = bsel == 0u ? sr : (bsel == 1u ? dr : 0), dR = dsel == 0u ? sr : (dsel == 1u ? dr : 0);
                const int ag = asel == 0u ? sg : (asel == 1u ? dg : 0), bg = bsel == 0u ? sg : (bsel == 1u ? dg : 0), dG = dsel == 0u ? sg : (dsel == 1u ? dg : 0);
                const int ab = asel == 0u ? sb : (asel == 1u ? db : 0), bb = bsel == 0u ? sb : (bsel == 1u ? db : 0), dB = dsel == 0u ? sb : (dsel == 1u ? db : 0);
                r = clampU8(((ar - br) * cA >> 7) + dR);
                g = clampU8(((ag - bg) * cA >> 7) + dG);
                b = clampU8(((ab - bb) * cA >> 7) + dB);
            }
        }
        if (writeAlpha && (p.flags & F_FBA) != 0u)
            a |= 0x80u;
        uint pixel = r | (g << 8) | (b << 16) | ((a & 0xFFu) << 24);
        if (p.fbmsk != 0u)
            pixel = (pixel & ~p.fbmsk) | (fbrgba & p.fbmsk);
        if (preserveDA)
            pixel = (pixel & 0x00FFFFFFu) | (fbrgba & 0xFF000000u);
        if ((p.flags & F_FB16) != 0u)
            pixel = rgba8888To5551(pixel);
        writeTarget(vram, p.fpsm, fOff, pixel);
    }
    if (writeDepth && (p.flags & F_ZMASK) == 0u)
    {
        if (p.ztestMethod == 1u)
            zOff = gsByteAddr(p.zpsm, p.zbp, p.fbw, uint(x), uint(y), shift);
        writeTarget(vram, p.zpsm, zOff, z);
    }
}

// ---------------- double-float depth (the CPU interpolates z in double) ----------------

struct DF { float hi; float lo; };
inline DF quickTwoSum(float a, float b) { float s = a + b; return DF{s, b - (s - a)}; }
inline DF twoSum(float a, float b) { float s = a + b; float bb = s - a; return DF{s, (a - (s - bb)) + (b - bb)}; }
inline DF dfMul(float zhi, float zlo, float w)
{
    const float p = zhi * w;
    const float e = fma(zhi, w, -p);
    return quickTwoSum(p, e + zlo * w);
}
inline DF dfAdd(DF a, DF b)
{
    DF s = twoSum(a.hi, b.hi);
    return quickTwoSum(s.hi, s.lo + a.lo + b.lo);
}
inline uint dfToU32PlusHalf(DF z)
{
    DF t = dfAdd(z, DF{0.5f, 0.0f});
    const float f = floor(t.hi);
    const float rem = (t.hi - f) + t.lo;
    const long v = long(f) + long(floor(rem));
    return uint(v);
}

// ---------------- primitives ----------------

inline void drawSpritePixel(device uchar *vram, device const uchar *tex, constant GpuPrim &p, device const uint *cluts, int x, int y)
{
    const uint4 vc = uint4(p.flatRGBA & 0xFFu, (p.flatRGBA >> 8) & 0xFFu, (p.flatRGBA >> 16) & 0xFFu, p.flatRGBA >> 24);
    if ((p.flags & F_TME) == 0u)
    {
        writePixel(vram, p, x, y, p.flatZ, vc.x, vc.y, vc.z, vc.w, p.flatFog);
        return;
    }
    const bool fst = (p.flags & F_FST) != 0u;
    const bool linear = (p.flags & F_LINEAR) != 0u;
    const int texW = int(p.texW), texH = int(p.texH);
    const float tx = (float(x - p.ux0) + 0.5f) / p.spriteW;
    const float texUf = p.u0f + (p.u1f - p.u0f) * tx;
    const float ty = (float(y - p.uy0) + 0.5f) / p.spriteH;
    const float texVf = p.v0f + (p.v1f - p.v0f) * ty;
    float cu, cv;
    if (fst)
    {
        cu = float(uint(clampInt(int((texUf * 16.0f) + 0.5f), 0, 0xFFFF))) / 16.0f;
        cv = float(uint(clampInt(int((texVf * 16.0f) + 0.5f), 0, 0xFFFF))) / 16.0f;
    }
    else
    {
        cu = (texUf / float(texW)) * 1.0f * float(texW);
        cv = (texVf / float(texH)) * 1.0f * float(texH);
    }
    const Axis au = prepareAxis(cu, texW, p.wrap & 3u, p.minU, p.maxU, linear);
    const Axis av = prepareAxis(cv, texH, (p.wrap >> 2) & 3u, p.minV, p.maxV, linear);
    const uint texel = sampleAxes(tex, p, cluts, au, av);
    const uint4 c = combineTexture(p, vc, texel);
    writePixel(vram, p, x, y, p.flatZ, c.x, c.y, c.z, c.w, p.flatFog);
}

inline void drawTrianglePixel(device uchar *vram, device const uchar *tex, constant GpuPrim &p, device const uint *cluts, int x, int y)
{
    const float px = float(x) + 0.5f;
    const float py = float(y) + 0.5f;
    const float w0 = ((p.A0 * (px - p.fx2) + p.B0 * (py - p.fy2)) * p.winding) * p.invAbsDenom;
    const float w1 = ((p.A1 * (px - p.fx2) + p.B1 * (py - p.fy2)) * p.winding) * p.invAbsDenom;
    const float w2 = 1.0f - w0 - w1;
    const float eps = 1.0e-4f;
    if (w0 < -eps || w1 < -eps || w2 < -eps)
        return;
    const DF z = dfAdd(dfAdd(dfMul(p.zhi[0], p.zlo[0], w0), dfMul(p.zhi[1], p.zlo[1], w1)), dfMul(p.zhi[2], p.zlo[2], w2));
    uint4 vc;
    if ((p.flags & F_IIP) != 0u)
    {
        vc.x = clampU8(int(p.vr[0] * w0 + p.vr[1] * w1 + p.vr[2] * w2));
        vc.y = clampU8(int(p.vg[0] * w0 + p.vg[1] * w1 + p.vg[2] * w2));
        vc.z = clampU8(int(p.vb[0] * w0 + p.vb[1] * w1 + p.vb[2] * w2));
        vc.w = clampU8(int(p.va[0] * w0 + p.va[1] * w1 + p.va[2] * w2));
    }
    else
    {
        vc = uint4(p.flatRGBA & 0xFFu, (p.flatRGBA >> 8) & 0xFFu, (p.flatRGBA >> 16) & 0xFFu, p.flatRGBA >> 24);
    }
    if ((p.flags & F_TME) != 0u)
    {
        const int texW = int(p.texW), texH = int(p.texH);
        float texUf, texVf;
        if ((p.flags & F_FST) != 0u)
        {
            const uint iu = uint(int(p.vu[0] * w0 + p.vu[1] * w1 + p.vu[2] * w2)) & 0xFFFFu;
            const uint iv = uint(int(p.vv[0] * w0 + p.vv[1] * w1 + p.vv[2] * w2)) & 0xFFFFu;
            texUf = float(iu) / 16.0f;
            texVf = float(iv) / 16.0f;
        }
        else
        {
            const float is = p.vs[0] * w0 + p.vs[1] * w1 + p.vs[2] * w2;
            const float it = p.vt[0] * w0 + p.vt[1] * w1 + p.vt[2] * w2;
            const float iq = p.vq[0] * w0 + p.vq[1] * w1 + p.vq[2] * w2;
            const float invQ = 1.0f / fabsQ(iq);
            texUf = is * invQ * float(texW);
            texVf = it * invQ * float(texH);
        }
        const bool linear = (p.flags & F_LINEAR) != 0u;
        const Axis au = prepareAxis(texUf, texW, p.wrap & 3u, p.minU, p.maxU, linear);
        const Axis av = prepareAxis(texVf, texH, (p.wrap >> 2) & 3u, p.minV, p.maxV, linear);
        vc = combineTexture(p, vc, sampleAxes(tex, p, cluts, au, av));
    }
    const uint fog = clampU8(int(p.vfog[0] * w0 + p.vfog[1] * w1 + p.vfog[2] * w2));
    writePixel(vram, p, x, y, dfToU32PlusHalf(z), vc.x, vc.y, vc.z, vc.w, fog);
}

kernel void gsRasterTiles(device uchar *vram [[buffer(0)]],
                          constant GpuPrim *prims [[buffer(1)]],
                          constant uint *tileStart [[buffer(2)]],
                          constant uint *tilePrims [[buffer(3)]],
                          device const uint *cluts [[buffer(4)]],
                          constant GpuParams &params [[buffer(5)]],
                          constant uint *tileList [[buffer(6)]],
                          device const uchar *tex [[buffer(7)]], // texture source: VRAM, or a snapshot of it (copy strips)
                          uint2 tg [[threadgroup_position_in_grid]],
                          uint2 lt [[thread_position_in_threadgroup]])
{
    // One threadgroup per tile that has primitives (tileList), not per tile of the bounding box.
    const uint tile = tileList[tg.x];
    const uint tx = tile % params.tilesX, ty = tile / params.tilesX;
    const int x = int((params.tileX0 + tx) * GS_TILE + lt.x);
    const int y = int((params.tileY0 + ty) * GS_TILE + lt.y);
    const uint begin = tileStart[tile];
    const uint end = tileStart[tile + 1u];
    // The tile's primitive list is walked 64 at a time: the threads load the indices and bounding boxes
    // together (in parallel) into threadgroup memory, so the serial walk does not wait on a dependent
    // load chain per primitive.
    threadgroup uint sIdx[GS_TILE * GS_TILE];
    threadgroup int4 sBox[GS_TILE * GS_TILE];
    const uint lid = lt.y * GS_TILE + lt.x;
    for (uint base = begin; base < end; base += GS_TILE * GS_TILE)
    {
        const uint n = min(uint(GS_TILE * GS_TILE), end - base);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if (lid < n)
        {
            const uint idx = tilePrims[base + lid];
            constant GpuPrim &q = prims[idx];
            sIdx[lid] = idx;
            sBox[lid] = int4(q.bx0, q.by0, q.bx1, q.by1);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    for (uint j = 0; j < n; ++j)
    {
        const int4 bb = sBox[j];
        if (x < bb.x || x > bb.z || y < bb.y || y > bb.w)
            continue;
        constant GpuPrim &p = prims[sIdx[j]];
        if (params.mode == 1u || (params.mode == 2u && (p.flags & F_TME) != 0u))
            continue;
        if (p.kind == 2u)
            drawTrianglePixel(vram, tex, p, cluts, x, y);
        else if (p.kind == 1u)
            drawSpritePixel(vram, tex, p, cluts, x, y);
        else
            writePixel(vram, p, x, y, p.flatZ, p.flatRGBA & 0xFFu, (p.flatRGBA >> 8) & 0xFFu, (p.flatRGBA >> 16) & 0xFFu,
                       p.flatRGBA >> 24, p.flatFog);
    }
    }
}


// ---------------- host -> local upload (GSCpuBackend::UploadImageNow, PixelStorageTraits::Write) ----------------
// Pixel i of the batch is pixel (start + i) of the transfer rectangle. Words shared by several pixels are
// updated with atomic and/or, so neighbouring 4-, 8- and 16-bit pixels of one upload never lose a write.

struct GpuUpload
{
    uint dbp, dbw, psm, dsax, dsay, rrw, start, count;
};

inline void atomicMerge(device uchar *vram, uint byteOff, uint mask, uint value)
{
    device atomic_uint *w = (device atomic_uint *)(vram + (byteOff & ~3u));
    const uint sh = (byteOff & 3u) * 8u;
    atomic_fetch_and_explicit(w, ~(mask << sh), memory_order_relaxed);
    atomic_fetch_or_explicit(w, (value & mask) << sh, memory_order_relaxed);
}

kernel void gsUpload(device uchar *vram [[buffer(0)]],
                     device const uint *values [[buffer(1)]],
                     constant GpuUpload &u [[buffer(2)]],
                     uint i [[thread_position_in_grid]])
{
    if (i >= u.count)
        return;
    const uint index = u.start + i;
    const uint x = u.dsax + index % u.rrw;
    const uint y = u.dsay + index / u.rrw;
    uint shift;
    const uint off = gsByteAddr(u.psm, u.dbp, u.dbw, x, y, shift);
    const uint v = values[i];
    switch (u.psm)
    {
    case 0x00u: case 0x30u:
        *(device uint *)(vram + off) = v;
        break;
    case 0x01u: case 0x31u:
        atomicMerge(vram, off, 0x00FFFFFFu, v);
        break;
    case 0x02u: case 0x0Au: case 0x32u: case 0x3Au:
        atomicMerge(vram, off, 0xFFFFu, v);
        break;
    case 0x13u: case 0x1Bu:
        atomicMerge(vram, off, 0xFFu, v);
        break;
    case 0x14u: case 0x24u: case 0x2Cu:
        atomicMerge(vram, off, 0x0Fu << shift, v << shift);
        break;
    default:
        break;
    }
}


// Snapshot of VRAM for primitives that sample the buffer they draw into (copy strips): reads see VRAM as it
// was before the batch, writes go to VRAM.
kernel void gsCopy(device const uint4 *src [[buffer(0)]], device uint4 *dst [[buffer(1)]], constant uint2 &range [[buffer(2)]],
                   uint i [[thread_position_in_grid]])
{
    // range: first 16-byte unit and unit count (wrapping at 4 MB).
    if (i < range.y)
    {
        const uint u = (range.x + i) & 0x3FFFFu;
        dst[u] = src[u];
    }
}
