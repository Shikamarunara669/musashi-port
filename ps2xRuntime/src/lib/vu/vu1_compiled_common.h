// Helpers for VU1 microprograms translated to C++ by console/tools/vu1gen.py (Musashi port).
// Semantics match VU1Interpreter (ps2_vu1_core/upper/lower.cpp) with immediate register writes (PS2X_VU_FAST).
#pragma once
#include "runtime/ps2_vu1.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

struct VuCompiledCtx
{
    VU1State *state = nullptr;
    uint8_t *mem = nullptr;    // 16 KB VU1 data memory
    uint64_t pairs = 0;        // instruction pairs executed (cycle estimate)
    uint32_t failPc = 0;       // pc to resume in the interpreter when run() returns false
    void (*kick)(void *user, uint32_t qwordAddress) = nullptr;
    void *user = nullptr;
    void xgkick(uint32_t qw) { if (kick) kick(user, qw); }
};

namespace vu1c
{
    static inline float N(float value) // VU1Interpreter::normalizeOperand
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        const uint32_t e = (bits >> 23) & 0xFFu;
        if (e == 0u)
            bits &= 0x80000000u;
        else if (e == 0xFFu)
            bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
        std::memcpy(&value, &bits, 4);
        return value;
    }
    static inline float R0(float value) // result normalization without flags
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        const uint32_t e = (bits >> 23) & 0xFFu;
        if (e == 0u)
            bits &= 0x80000000u;
        else if (e == 0xFFu)
            bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
        std::memcpy(&value, &bits, 4);
        return value;
    }
    // Result normalization + MAC bits for component c (lane bit x=8 y=4 z=2 w=1; Z, S<<4, U<<8, O<<12).
    static inline float R(float value, uint32_t &mac, int c)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        const uint32_t lane = 8u >> c;
        const uint32_t sign = bits & 0x80000000u;
        const uint32_t mag = bits & 0x7FFFFFFFu;
        const uint32_t e = (bits >> 23) & 0xFFu;
        if (sign)
            mac |= lane << 4;
        if (mag == 0u)
            mac |= lane;
        else if (e == 0u)
        {
            mac |= lane | (lane << 8);
            bits = sign;
        }
        else if (e == 0xFFu)
        {
            mac |= lane << 12;
            bits = sign | 0x7F7FFFFFu;
        }
        std::memcpy(&value, &bits, 4);
        return value;
    }
    // Exact-result path of VU1Interpreter::normalizeFmacResult: results that are zero, denormal, +-FLT_MAX or
    // infinite are re-derived from the exact (long double) value of the operation.
    static inline bool FASTOK(float r)
    {
        const float m = std::fabs(r);
        return m >= std::numeric_limits<float>::min() && m < std::numeric_limits<float>::max();
    }
    static inline float RXV(float r, long double ex, uint32_t &flags) // flags: 1 Z, 2 S, 4 U, 8 O
    {
        const bool neg = std::signbit(ex);
        const long double m = std::fabs(ex);
        flags = neg ? 2u : 0u;
        uint32_t bits = neg ? 0x80000000u : 0u;
        if (m == 0.0L) { flags |= 1u; std::memcpy(&r, &bits, 4); }
        else if (m > static_cast<long double>(std::numeric_limits<float>::max())) { flags |= 8u; bits |= 0x7F7FFFFFu; std::memcpy(&r, &bits, 4); }
        else if (m < static_cast<long double>(std::numeric_limits<float>::min())) { flags |= 5u; std::memcpy(&r, &bits, 4); }
        return r;
    }
    static inline float RX0(float r, long double ex)
    {
        uint32_t fl;
        return RXV(r, ex, fl);
    }
    static inline float RX(float r, long double ex, uint32_t &mac, int c)
    {
        uint32_t fl;
        r = RXV(r, ex, fl);
        const uint32_t lane = 8u >> c;
        if (fl & 1u) mac |= lane;
        if (fl & 2u) mac |= lane << 4;
        if (fl & 4u) mac |= lane << 8;
        if (fl & 8u) mac |= lane << 12;
        return r;
    }
    // 4-lane helpers for the vectorized FMAC path (clang/gcc vector extensions: NEON on arm64, SSE on x86-64).
    typedef float v4f __attribute__((vector_size(16)));
    typedef uint32_t v4u __attribute__((vector_size(16)));
    typedef int32_t v4i __attribute__((vector_size(16)));
    static inline v4f LD4(const float *p) { v4f v; std::memcpy(&v, p, 16); return v; }
    static inline v4f SPL(float x) { return v4f{x, x, x, x}; }
    static inline v4f NV(v4f x) // N() per lane
    {
        v4u b;
        std::memcpy(&b, &x, 16);
        const v4u e = b & 0x7F800000u;
        const v4u sign = b & 0x80000000u;
        const v4i isZ = (v4i)(e == 0u);
        const v4i isI = (v4i)(e == 0x7F800000u);
        b = (v4u)((isZ & (v4i)sign) | (isI & (v4i)(sign | 0x7F7FFFFFu)) | (~(isZ | isI) & (v4i)b));
        std::memcpy(&x, &b, 16);
        return x;
    }
    static inline bool ALLOK(v4f r) // FASTOK on every lane
    {
        v4u b;
        std::memcpy(&b, &r, 16);
        const v4u e = b & 0x7F800000u;
        const v4i bad = (v4i)(e == 0u) | (v4i)(e == 0x7F800000u);
        return (bad[0] | bad[1] | bad[2] | bad[3]) == 0;
    }
    static inline int32_t I(float v)
    {
        int32_t i;
        std::memcpy(&i, &v, 4);
        return i;
    }
    static inline float F2I(float value, float scale) // vuFloatToInt, result as raw bits
    {
        const double scaled = static_cast<double>(value) * static_cast<double>(scale);
        int32_t iv;
        if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max()))
            iv = std::numeric_limits<int32_t>::max();
        else if (scaled <= static_cast<double>(std::numeric_limits<int32_t>::min()))
            iv = std::numeric_limits<int32_t>::min();
        else
            iv = static_cast<int32_t>(scaled);
        float out;
        std::memcpy(&out, &iv, 4);
        return out;
    }
    static inline uint32_t CLIPF(const float *fs, const float *ft)
    {
        uint32_t wBits;
        std::memcpy(&wBits, &ft[3], 4);
        const int32_t limit = (wBits & 0x7F800000u) != 0u ? static_cast<int32_t>(wBits & 0x7FFFFFFFu) : 0x007FFFFF;
        auto ex = [limit](float v, uint32_t signMask) {
            uint32_t b;
            std::memcpy(&b, &v, 4);
            b ^= signMask;
            int32_t o;
            std::memcpy(&o, &b, 4);
            return o > limit;
        };
        uint32_t f = 0u;
        if (ex(fs[0], 0u)) f |= 0x01u;
        if (ex(fs[0], 0x80000000u)) f |= 0x02u;
        if (ex(fs[1], 0u)) f |= 0x04u;
        if (ex(fs[1], 0x80000000u)) f |= 0x08u;
        if (ex(fs[2], 0u)) f |= 0x10u;
        if (ex(fs[2], 0x80000000u)) f |= 0x20u;
        return f;
    }
    static inline float DIVQ(float num, float den)
    {
        float r;
        if (den == 0.0f)
            r = std::signbit(num) != std::signbit(den) ? -std::numeric_limits<float>::max() : std::numeric_limits<float>::max();
        else
            r = num / den;
        return R0(r);
    }
    static inline float RSQRTQ(float num, float radicand)
    {
        const float den = std::sqrt(std::fabs(radicand));
        float r;
        if (den != 0.0f)
            r = num / den;
        else
            r = std::signbit(num) ? -std::numeric_limits<float>::max() : std::numeric_limits<float>::max();
        return R0(r);
    }
    static inline float SQ3(const float *v)
    {
        const float x = N(v[0]), y = N(v[1]), z = N(v[2]);
        return x * x + y * y + z * z;
    }
    static inline float EATANF(float value)
    {
        constexpr float c[] = {0.999999344348907f, -0.333298563957214f, 0.199465364217758f, -0.13085337519646f,
                               0.096420042216778f, -0.055909886956215f, 0.021861229091883f, -0.004054057877511f};
        const float sq = value * value;
        float p = c[7];
        for (int k = 6; k >= 0; --k)
            p = c[k] + sq * p;
        return 0.785398185253143f + value * p;
    }
    static inline float ESINF(float value)
    {
        constexpr float c[] = {1.0f, -0.166666567325592f, 0.008333025500178f, -0.000198074136279f, 0.000002601886990f};
        const float sq = value * value;
        float p = c[4];
        for (int k = 3; k >= 0; --k)
            p = c[k] + sq * p;
        return value * p;
    }
    static inline float EEXPF(float value)
    {
        constexpr float c[] = {0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f,
                               0.000005430199963f, 0.000000690600018f};
        float p = c[5];
        for (int k = 4; k >= 0; --k)
            p = c[k] + value * p;
        p = 1.0f + value * p;
        p *= p;
        p *= p;
        return p != 0.0f ? 1.0f / p : std::numeric_limits<float>::max();
    }
}
