// ---- MMI multiply / divide / HI-LO family with the EE's (PCSX2's) lane semantics.
// The 128-bit LO is {ctx->lo, ctx->lo1} and HI is {ctx->hi, ctx->hi1}; word n of LO is LO.UL[n].
struct Ps2MmiHiLo
{
    uint32_t lo[4];
    uint32_t hi[4];
};
template <typename Ctx>
inline Ps2MmiHiLo ps2_mmi_load_hilo(const Ctx *ctx)
{
    Ps2MmiHiLo h;
    h.lo[0] = static_cast<uint32_t>(ctx->lo); h.lo[1] = static_cast<uint32_t>(ctx->lo >> 32);
    h.lo[2] = static_cast<uint32_t>(ctx->lo1); h.lo[3] = static_cast<uint32_t>(ctx->lo1 >> 32);
    h.hi[0] = static_cast<uint32_t>(ctx->hi); h.hi[1] = static_cast<uint32_t>(ctx->hi >> 32);
    h.hi[2] = static_cast<uint32_t>(ctx->hi1); h.hi[3] = static_cast<uint32_t>(ctx->hi1 >> 32);
    return h;
}
template <typename Ctx>
inline void ps2_mmi_store_hilo(Ctx *ctx, const Ps2MmiHiLo &h)
{
    ctx->lo = static_cast<uint64_t>(h.lo[0]) | (static_cast<uint64_t>(h.lo[1]) << 32);
    ctx->lo1 = static_cast<uint64_t>(h.lo[2]) | (static_cast<uint64_t>(h.lo[3]) << 32);
    ctx->hi = static_cast<uint64_t>(h.hi[0]) | (static_cast<uint64_t>(h.hi[1]) << 32);
    ctx->hi1 = static_cast<uint64_t>(h.hi[2]) | (static_cast<uint64_t>(h.hi[3]) << 32);
}
inline void ps2_mmi_h(__m128i v, int16_t out[8]) { _mm_storeu_si128(reinterpret_cast<__m128i *>(out), v); }
inline void ps2_mmi_w(__m128i v, int32_t out[4]) { _mm_storeu_si128(reinterpret_cast<__m128i *>(out), v); }
inline __m128i ps2_mmi_from_w(const uint32_t w[4])
{
    return _mm_set_epi32(static_cast<int>(w[3]), static_cast<int>(w[2]), static_cast<int>(w[1]), static_cast<int>(w[0]));
}

// PMULTH / PMADDH / PMSUBH: products of halfword n go to LO.UL[0,1], HI.UL[0,1], LO.UL[2,3], HI.UL[2,3]
// in that order; rd = {LO.UL0, HI.UL0, LO.UL2, HI.UL2}. mode 0 = multiply, 1 = add, 2 = subtract.
template <typename Ctx>
inline __m128i ps2_pmulth_family(Ctx *ctx, __m128i rs, __m128i rt, int mode)
{
    int16_t a[8], b[8];
    ps2_mmi_h(rs, a);
    ps2_mmi_h(rt, b);
    Ps2MmiHiLo h = ps2_mmi_load_hilo(ctx);
    uint32_t *slot[8] = {&h.lo[0], &h.lo[1], &h.hi[0], &h.hi[1], &h.lo[2], &h.lo[3], &h.hi[2], &h.hi[3]};
    for (int n = 0; n < 8; ++n)
    {
        const uint32_t p = static_cast<uint32_t>(static_cast<int32_t>(a[n]) * static_cast<int32_t>(b[n]));
        *slot[n] = mode == 0 ? p : (mode == 1 ? *slot[n] + p : *slot[n] - p);
    }
    ps2_mmi_store_hilo(ctx, h);
    const uint32_t rd[4] = {h.lo[0], h.hi[0], h.lo[2], h.hi[2]};
    return ps2_mmi_from_w(rd);
}
// PHMADH / PHMSBH: LO.UL0 = p1 +- p0, HI.UL0 = p3 +- p2, LO.UL2 = p5 +- p4, HI.UL2 = p7 +- p6 (PHMSBH: odd - even).
template <typename Ctx>
inline __m128i ps2_phmadh_family(Ctx *ctx, __m128i rs, __m128i rt, bool subtract)
{
    int16_t a[8], b[8];
    ps2_mmi_h(rs, a);
    ps2_mmi_h(rt, b);
    Ps2MmiHiLo h = ps2_mmi_load_hilo(ctx);
    uint32_t r[4];
    for (int n = 0; n < 4; ++n)
    {
        const int32_t pe = static_cast<int32_t>(a[2 * n]) * static_cast<int32_t>(b[2 * n]);
        const int32_t po = static_cast<int32_t>(a[2 * n + 1]) * static_cast<int32_t>(b[2 * n + 1]);
        r[n] = static_cast<uint32_t>(subtract ? po - pe : po + pe);
    }
    h.lo[0] = r[0];
    h.hi[0] = r[1];
    h.lo[2] = r[2];
    h.hi[2] = r[3];
    ps2_mmi_store_hilo(ctx, h);
    return ps2_mmi_from_w(r);
}
// PMULTW / PMULTUW / PMADDW / PMADDUW / PMSUBW on words 0 and 2: LO.SD[i] = sext(low 32), HI.SD[i] = sext(high 32),
// rd.UD[i] = the 64-bit result. mode 0 = multiply, 1 = add, 2 = subtract.
template <typename Ctx>
inline __m128i ps2_pmultw_family(Ctx *ctx, __m128i rs, __m128i rt, int mode, bool isUnsigned)
{
    int32_t a[4], b[4];
    ps2_mmi_w(rs, a);
    ps2_mmi_w(rt, b);
    uint64_t res[2];
    uint64_t *los[2] = {&ctx->lo, &ctx->lo1};
    uint64_t *his[2] = {&ctx->hi, &ctx->hi1};
    for (int i = 0; i < 2; ++i)
    {
        const uint64_t acc = (static_cast<uint64_t>(static_cast<uint32_t>(*his[i])) << 32) | static_cast<uint32_t>(*los[i]);
        const uint64_t prod = isUnsigned ? static_cast<uint64_t>(static_cast<uint32_t>(a[2 * i])) * static_cast<uint32_t>(b[2 * i])
                                         : static_cast<uint64_t>(static_cast<int64_t>(a[2 * i]) * static_cast<int64_t>(b[2 * i]));
        const uint64_t t = mode == 0 ? prod : (mode == 1 ? acc + prod : acc - prod);
        *los[i] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(t)));
        *his[i] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(t >> 32)));
        res[i] = t;
    }
    return _mm_set_epi64x(static_cast<long long>(res[1]), static_cast<long long>(res[0]));
}
template <typename Ctx>
inline void ps2_pdivw(Ctx *ctx, __m128i rs, __m128i rt, bool isUnsigned)
{
    int32_t a[4], b[4];
    ps2_mmi_w(rs, a);
    ps2_mmi_w(rt, b);
    uint64_t *los[2] = {&ctx->lo, &ctx->lo1};
    uint64_t *his[2] = {&ctx->hi, &ctx->hi1};
    for (int i = 0; i < 2; ++i)
    {
        const int32_t x = a[2 * i], y = b[2 * i];
        int32_t q, r;
        if (isUnsigned)
        {
            const uint32_t ux = static_cast<uint32_t>(x), uy = static_cast<uint32_t>(y);
            q = uy ? static_cast<int32_t>(ux / uy) : -1;
            r = uy ? static_cast<int32_t>(ux % uy) : x;
        }
        else if (x == INT32_MIN && y == -1)
        {
            q = INT32_MIN;
            r = 0;
        }
        else if (y != 0)
        {
            q = x / y;
            r = x % y;
        }
        else
        {
            q = x < 0 ? 1 : -1;
            r = x;
        }
        *los[i] = static_cast<uint64_t>(static_cast<int64_t>(q));
        *his[i] = static_cast<uint64_t>(static_cast<int64_t>(r));
    }
}
template <typename Ctx>
inline void ps2_pdivbw(Ctx *ctx, __m128i rs, __m128i rt)
{
    int32_t a[4];
    int16_t b[8];
    ps2_mmi_w(rs, a);
    ps2_mmi_h(rt, b);
    Ps2MmiHiLo h;
    const int32_t y = b[0];
    for (int n = 0; n < 4; ++n)
    {
        const int32_t x = a[n];
        int32_t q, r;
        if (x == INT32_MIN && y == -1)
        {
            q = INT32_MIN;
            r = 0;
        }
        else if (y != 0)
        {
            q = x / y;
            r = x % y;
        }
        else
        {
            q = x < 0 ? 1 : -1;
            r = x;
        }
        h.lo[n] = static_cast<uint32_t>(q);
        h.hi[n] = static_cast<uint32_t>(r);
    }
    ps2_mmi_store_hilo(ctx, h);
}
#define PS2_MMI_PMULTH(ctx, rs, rt) ps2_pmulth_family(ctx, rs, rt, 0)
#define PS2_MMI_PMADDH(ctx, rs, rt) ps2_pmulth_family(ctx, rs, rt, 1)
#define PS2_MMI_PMSUBH(ctx, rs, rt) ps2_pmulth_family(ctx, rs, rt, 2)
#define PS2_MMI_PHMADH(ctx, rs, rt) ps2_phmadh_family(ctx, rs, rt, false)
#define PS2_MMI_PHMSBH(ctx, rs, rt) ps2_phmadh_family(ctx, rs, rt, true)
#define PS2_MMI_PMULTW(ctx, rs, rt) ps2_pmultw_family(ctx, rs, rt, 0, false)
#define PS2_MMI_PMULTUW(ctx, rs, rt) ps2_pmultw_family(ctx, rs, rt, 0, true)
#define PS2_MMI_PMADDW(ctx, rs, rt) ps2_pmultw_family(ctx, rs, rt, 1, false)
#define PS2_MMI_PMADDUW(ctx, rs, rt) ps2_pmultw_family(ctx, rs, rt, 1, true)
#define PS2_MMI_PMSUBW(ctx, rs, rt) ps2_pmultw_family(ctx, rs, rt, 2, false)
#define PS2_MMI_PDIVW(ctx, rs, rt) ps2_pdivw(ctx, rs, rt, false)
#define PS2_MMI_PDIVUW(ctx, rs, rt) ps2_pdivw(ctx, rs, rt, true)
#define PS2_MMI_PDIVBW(ctx, rs, rt) ps2_pdivbw(ctx, rs, rt)
#define PS2_MMI_PMFHI(ctx) _mm_set_epi64x(static_cast<long long>((ctx)->hi1), static_cast<long long>((ctx)->hi))
#define PS2_MMI_PMFLO(ctx) _mm_set_epi64x(static_cast<long long>((ctx)->lo1), static_cast<long long>((ctx)->lo))
// Exchanges and interleaves.
#define PS2_MMI_PEXEH(rt) _mm_shufflelo_epi16(_mm_shufflehi_epi16((rt), _MM_SHUFFLE(3, 0, 1, 2)), _MM_SHUFFLE(3, 0, 1, 2))
#define PS2_MMI_PEXCH(rt) _mm_shufflelo_epi16(_mm_shufflehi_epi16((rt), _MM_SHUFFLE(3, 1, 2, 0)), _MM_SHUFFLE(3, 1, 2, 0))
#define PS2_MMI_PEXEW(rt) _mm_shuffle_epi32((rt), _MM_SHUFFLE(3, 0, 1, 2))
#define PS2_MMI_PEXCW(rt) _mm_shuffle_epi32((rt), _MM_SHUFFLE(3, 1, 2, 0))
#define PS2_MMI_PROT3W(rt) _mm_shuffle_epi32((rt), _MM_SHUFFLE(3, 0, 2, 1))
#define PS2_MMI_PINTH(rs, rt) _mm_unpacklo_epi16((rt), _mm_unpackhi_epi64((rs), (rs)))
#define PS2_MMI_PINTEH(rs, rt) _mm_or_si128(_mm_and_si128((rt), _mm_set1_epi32(0xFFFF)), _mm_slli_epi32((rs), 16))

