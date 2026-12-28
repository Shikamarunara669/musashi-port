#include "runtime/gs/gs_cpu_backend.h"
#include "ThreadNaming.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_psmct16.h"
#include "runtime/gs/ps2_gs_psmct32.h"
#include "runtime/gs/ps2_gs_psmt4.h"
#include "runtime/gs/ps2_gs_psmt8.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "runtime/ps2_memory.h"
#include "ps2_log.h"
#include <atomic>
#include <type_traits>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <string>
#include <map>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include <condition_variable>
#include <functional>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace GSInternal;

namespace
{
    // PS2X_GS_STATS=1 prints where GS time goes every 5 s. Rasterizer bands add their counters once per
    // pass, so leaving this compiled in costs a predictable branch per primitive.
    bool gsStatsEnabled()
    {
        static const bool enabled = []() { const char *v = std::getenv("PS2X_GS_STATS"); return v && v[0] != '0'; }();
        return enabled;
    }


    // PS2X_EV_LOG=1: ordered, run-length collapsed trace of GS events (transfers, primitives, presents) for a
    // window starting PS2X_EV_START seconds after the first event (default 30) and ending after 900 lines.
    void evLog(const char *fmt, ...)
    {
        static const bool enabled = std::getenv("PS2X_EV_LOG") != nullptr;
        if (!enabled)
            return;
        static std::mutex m;
        static std::string last;
        static uint32_t count = 0u, lines = 0u;
        static std::chrono::steady_clock::time_point t0{};
        static bool t0Set = false;
        static double startAfter = []() {
            const char *v = std::getenv("PS2X_EV_START");
            return v ? std::atof(v) : 30.0;
        }();
        std::lock_guard<std::mutex> lock(m);
        const auto now = std::chrono::steady_clock::now();
        if (!t0Set)
        {
            t0 = now;
            t0Set = true;
        }
        if (std::chrono::duration<double>(now - t0).count() < startAfter || lines >= 2500u)
            return;
        char buf[640];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (last == buf)
        {
            ++count;
            return;
        }
        if (!last.empty())
        {
            std::fprintf(stderr, "[ev] %s x%u\n", last.c_str(), count);
            ++lines;
        }
        last = buf;
        count = 1u;
    }

    enum GSTimeCategory : uint32_t
    {
        kTimeTracked,
        kTimeUntracked,
        kTimeSerialBatch,
        kTimeAlone,
        kTimeClut,
        kTimeTransfer,
        kTimeUpload,
        kTimeCapture,
        kTimeClear,
        kTimeSubmitOther,
        kTimeOther,
        kTimeIdle,
        kTimeCount,
    };
    const char *const kTimeNames[kTimeCount] = {"tracked", "untracked", "serialBatch", "alone", "clut", "transfer",
                                                "upload", "capture", "clear", "submitOther", "other", "idle"};
    const char *const kFlushNames[] = {"full", "targetChange", "targetOverlap", "readsPendingWrites", "writesPendingReads",
                                       "trackMismatch", "drawAlone", "clut", "transfer", "textureFlush", "capture", "idle",
                                       "readback", "other"};

    struct GSStatCounters
    {
        std::atomic<uint64_t> prims[8]{};
        std::atomic<uint64_t> texturedPrims{};
        std::atomic<uint64_t> batches[3]{};      // tracked, untracked parallel, serial
        std::atomic<uint64_t> batchPrims[3]{};
        std::atomic<uint64_t> batchPixels[3]{};
        std::atomic<uint64_t> alonePrims{};
        std::atomic<uint64_t> trackStart[2]{}; // a primitive sampling its own target, or a page queued ones draw
        std::atomic<uint32_t> trackSample[7]{};
        std::atomic<uint64_t> flushes[16]{};
        std::atomic<uint64_t> undoEntries{};
        std::atomic<uint64_t> boxPixels{};
        std::atomic<uint64_t> insidePixels{};
        std::atomic<uint64_t> writtenPixels{};
        std::atomic<uint64_t> texSamples{};
        std::atomic<uint64_t> bigBoxPixels{};
        std::atomic<uint64_t> bigInsidePixels{};
        std::atomic<uint64_t> timeNs[kTimeCount]{};
        std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    };

    GSStatCounters &gsStats()
    {
        static GSStatCounters counters;
        return counters;
    }

    uint64_t take(std::atomic<uint64_t> &counter)
    {
        return counter.exchange(0u, std::memory_order_relaxed);
    }

    void printGsStatsIfDue()
    {
        GSStatCounters &s = gsStats();
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - s.last).count();
        if (seconds < 5.0)
            return;
        s.last = now;
        const double perSec = 1.0 / seconds;
        std::fprintf(stderr, "[gsstats] prims/s point=%.0f line=%.0f tri=%.0f tristrip=%.0f trifan=%.0f sprite=%.0f textured=%.0f alone=%.0f\n",
                     take(s.prims[0]) * perSec, (take(s.prims[1]) + take(s.prims[2])) * perSec, take(s.prims[3]) * perSec,
                     take(s.prims[4]) * perSec, take(s.prims[5]) * perSec, take(s.prims[6]) * perSec, take(s.texturedPrims) * perSec,
                     take(s.alonePrims) * perSec);
        const char *batchNames[3] = {"tracked", "untracked", "serial"};
        for (int i = 0; i < 3; ++i)
        {
            const uint64_t batches = take(s.batches[i]);
            const uint64_t prims = take(s.batchPrims[i]);
            const uint64_t pixels = take(s.batchPixels[i]);
            std::fprintf(stderr, "[gsstats] batches %s/s=%.1f prims/batch=%.1f boxpx/batch=%.0f\n", batchNames[i], batches * perSec,
                         batches ? double(prims) / batches : 0.0, batches ? double(pixels) / batches : 0.0);
        }
        std::string flushes;
        for (size_t i = 0; i < sizeof(kFlushNames) / sizeof(kFlushNames[0]); ++i)
        {
            const uint64_t count = take(s.flushes[i]);
            if (count)
                flushes += " " + std::string(kFlushNames[i]) + "=" + std::to_string(static_cast<uint64_t>(count * perSec));
        }
        std::fprintf(stderr, "[gsstats] flushes/s%s\n", flushes.c_str());
        std::fprintf(stderr, "[gsstats] tracked starts/s self=%.1f cross=%.1f; last: fbp=%u fpsm=0x%x zbp=%u zpsm=0x%x tbp0=%u tpsm=0x%x prim=%u\n",
                     take(s.trackStart[0]) * perSec, take(s.trackStart[1]) * perSec, s.trackSample[0].load(), s.trackSample[1].load(),
                     s.trackSample[2].load(), s.trackSample[3].load(), s.trackSample[4].load(), s.trackSample[5].load(), s.trackSample[6].load());
        std::fprintf(stderr, "[gsstats] Mpx/s box=%.2f inside=%.2f written=%.2f texsamples=%.2f bigbox=%.2f biginside=%.2f undo=%.2f\n",
                     take(s.boxPixels) * perSec * 1e-6, take(s.insidePixels) * perSec * 1e-6, take(s.writtenPixels) * perSec * 1e-6,
                     take(s.texSamples) * perSec * 1e-6, take(s.bigBoxPixels) * perSec * 1e-6, take(s.bigInsidePixels) * perSec * 1e-6,
                     take(s.undoEntries) * perSec * 1e-6);
        std::string times;
        for (uint32_t i = 0; i < kTimeCount; ++i)
        {
            char item[64];
            std::snprintf(item, sizeof(item), " %s=%.1f%%", kTimeNames[i], take(s.timeNs[i]) * 1e-9 * perSec * 100.0);
            times += item;
        }
        std::fprintf(stderr, "[gsstats] gs-thread time%s\n", times.c_str());
    }

    // Adds wall time to one category while in scope, excluding nested timers so categories sum to the total.
    thread_local uint64_t t_nestedNs = 0u;
    class GSStatTimer
    {
    public:
        explicit GSStatTimer(uint32_t category)
            : m_category(category), m_enabled(gsStatsEnabled())
        {
            if (!m_enabled)
                return;
            m_outerNested = t_nestedNs;
            t_nestedNs = 0u;
            m_start = std::chrono::steady_clock::now();
        }
        ~GSStatTimer()
        {
            if (!m_enabled)
                return;
            const uint64_t elapsed = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - m_start).count());
            gsStats().timeNs[m_category].fetch_add(elapsed - std::min(elapsed, t_nestedNs), std::memory_order_relaxed);
            t_nestedNs = m_outerNested + elapsed;
        }

    private:
        uint32_t m_category;
        bool m_enabled;
        uint64_t m_outerNested = 0u;
        std::chrono::steady_clock::time_point m_start;
    };

    float fabsQ(float q)
    {
        return (std::fabs(q) > 1.0e-8f) ? q : 1.0f;
    }

    u16 Rgba8888ToRgba5551(u32 c)
    {
        uint32_t r = ((c >> 0) & 0xFF) >> 3;
        uint32_t g = ((c >> 8) & 0xFF) >> 3;
        uint32_t b = ((c >> 16) & 0xFF) >> 3;
        uint32_t a = ((c >> 24) & 0xFF) >> 7;

        return (r | (g << 5) | (b << 10) | (a << 15));
    }

    u32 Rgba5551ToRgba8888(u16 c)
    {
        u32 r = ((c >> 0) & 0x1F) << 3;
        u32 g = ((c >> 5) & 0x1F) << 3;
        u32 b = ((c >> 10) & 0x1F) << 3;
        u32 a = ((c >> 15) & 0x01) << 7;

        return (r | (g << 8) | (b << 16) | (a << 24));
    }

    u32 pack32(u8 r, u8 g, u8 b, u8 a)
    {
        return static_cast<u32>(r) | (g << 8) | (b << 16) | (a << 24);
    }

    uint32_t applyTexa(const GSTexaReg &texa, uint8_t psm, uint32_t texel)
    {
        if (psm == GS_PSM_CT32)
            return texel;

        const uint8_t r = static_cast<uint8_t>(texel & 0xFFu);
        const uint8_t g = static_cast<uint8_t>((texel >> 8) & 0xFFu);
        const uint8_t b = static_cast<uint8_t>((texel >> 16) & 0xFFu);
        const bool rgbZero = r == 0u && g == 0u && b == 0u;
        uint8_t a = static_cast<uint8_t>((texel >> 24) & 0xFFu);

        switch (psm)
        {
        case GS_PSM_CT24:
            a = (texa.aem && rgbZero) ? 0u : texa.ta0;
            break;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
            if ((a & 0x80u) != 0u)
                a = texa.ta1;
            else
                a = (texa.aem && rgbZero) ? 0u : texa.ta0;
            break;
        default:
            break;
        }

        return (texel & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
    }

    uint32_t addrPSMCT16Family(uint32_t basePtr, uint32_t width, uint8_t psm, uint32_t x, uint32_t y)
    {
        switch (psm)
        {
        case GS_PSM_CT16:
            return GSPSMCT16::addrPSMCT16(basePtr, width, x, y);
        case GS_PSM_CT16S:
            return GSPSMCT16::addrPSMCT16S(basePtr, width, x, y);
        case GS_PSM_Z16:
            return GSPSMCT16::addrPSMZ16(basePtr, width, x, y);
        case GS_PSM_Z16S:
            return GSPSMCT16::addrPSMZ16S(basePtr, width, x, y);
        default:
            return 0u;
        }
    }


    // Why work stayed off the GPU or waited for it (printed with the [gsgpu] stats).
    std::atomic<uint64_t> g_why[12];
    const char *const kWhyNames[12] = {"alone:fb=z", "alone:notex", "alone:gpuBusyCpu", "alone:gpu", "cap:async", "cap:idle",
                                       "cap:cpuInflight", "cap:noSlot", "batch:tracked", "batch:cpu", "batch:gpu", "-"};
    inline void whyCount(int i) { g_why[i].fetch_add(1u, std::memory_order_relaxed); }

    // Conservative VRAM page sets, used to decide when the texture page cache must snapshot a page.
    constexpr uint32_t kVramPageCount = GSMem::MEMORY_SIZE / GSMem::TexturePageCache::kPageSize;

    struct PageSpan
    {
        uint32_t first = 0;
        uint32_t count = 0;
    };

    void psmPageShift(uint32_t psm, uint32_t &widthShift, uint32_t &heightShift)
    {
        switch (psm)
        {
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
            widthShift = 6u;
            heightShift = 6u;
            break;
        case GS_PSM_T8:
            widthShift = 7u;
            heightShift = 6u;
            break;
        case GS_PSM_T4:
            widthShift = 7u;
            heightShift = 7u;
            break;
        default:
            widthShift = 6u;
            heightShift = 5u;
            break;
        }
    }

    // Pages a buffer can touch for pixels in [x, maxX] x [y, maxY]. A base block that is not page aligned
    // spills its swizzled blocks into the following page, so that page is included too.
    PageSpan pageSpan(uint32_t baseBlock, uint32_t bw, uint32_t psm, uint32_t x, uint32_t y, uint32_t maxX, uint32_t maxY)
    {
        uint32_t widthShift = 6u;
        uint32_t heightShift = 5u;
        psmPageShift(psm, widthShift, heightShift);
        const uint64_t stride = (bw * 64u) >> widthShift;
        const uint64_t first = baseBlock / 32u + (y >> heightShift) * stride + (x >> widthShift);
        const uint64_t last = baseBlock / 32u + (maxY >> heightShift) * stride + (maxX >> widthShift) + ((baseBlock % 32u) != 0u ? 1u : 0u);
        PageSpan span{};
        span.first = static_cast<uint32_t>(first % kVramPageCount);
        span.count = static_cast<uint32_t>(std::min<uint64_t>(last - first + 1u, kVramPageCount));
        return span;
    }

    bool spanHasPage(const PageSpan &span, uint32_t page)
    {
        return ((page + kVramPageCount - span.first) % kVramPageCount) < span.count;
    }

    bool spansOverlap(const PageSpan &a, const PageSpan &b)
    {
        if (a.count == 0u || b.count == 0u)
            return false;
        return a.count + b.count > kVramPageCount || spanHasPage(a, b.first) || spanHasPage(b, a.first);
    }


    // Palette versions are unique across backends: expanded palettes are cached per thread, and a new
    // backend can reuse a destroyed one's address.
    uint64_t nextClutGeneration()
    {
        static std::atomic<uint64_t> generation{0};
        return generation.fetch_add(1u, std::memory_order_relaxed) + 1u;
    }

    std::atomic<uint32_t> s_debugPrimitiveCount{0};
    std::atomic<uint32_t> s_debugPixelCount{0};
    std::atomic<uint32_t> s_debugContext1PrimitiveCount{0};
    std::atomic<uint32_t> s_debugFbp150PixelCount{0};

    int wrapTextureCoordinate(int coordinate,
                              int textureSize,
                              uint8_t mode,
                              uint16_t regionMin,
                              uint16_t regionMax)
    {
        switch (mode & 0x3u)
        {
        case 0: // REPEAT
            return static_cast<int>(static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(textureSize - 1));
        case 1: // CLAMP
            return clampInt(coordinate, 0, textureSize - 1);
        case 2: // REGION_CLAMP
            return std::min(std::max(coordinate, static_cast<int>(regionMin)), static_cast<int>(regionMax));
        case 3: // REGION_REPEAT
            return static_cast<int>((static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(regionMin)) | static_cast<uint32_t>(regionMax));
        default:
            return coordinate;
        }
    }

    __attribute__((always_inline)) inline bool passesAlphaTest(uint64_t testReg, uint8_t alpha)
    {
        if ((testReg & 0x1u) == 0u)
            return true;

        const uint8_t atst = static_cast<uint8_t>((testReg >> 1) & 0x7u);
        const uint8_t aref = static_cast<uint8_t>((testReg >> 4) & 0xFFu);

        switch (atst)
        {
        case 0:
            return false;
        case 1:
            return true;
        case 2:
            return alpha < aref;
        case 3:
            return alpha <= aref;
        case 4:
            return alpha == aref;
        case 5:
            return alpha >= aref;
        case 6:
            return alpha > aref;
        case 7:
            return alpha != aref;
        default:
            return true;
        }
    }

    struct PixelWriteMask
    {
        bool writeRgb = true;
        bool writeAlpha = true;
        bool writeDepth = true;

        bool writesFramebuffer() const
        {
            return writeRgb || writeAlpha;
        }

        bool writesAnything() const
        {
            return writesFramebuffer() || writeDepth;
        }
    };

    // Runs for every pixel; as a call it showed up on its own in raster profiles.
    __attribute__((always_inline)) inline PixelWriteMask classifyAlphaTest(uint64_t testReg, uint8_t alpha, uint8_t framePsm)
    {
        const bool pass = passesAlphaTest(testReg, alpha);
        if (pass)
            return {};

        // TEST.AFAIL controls what happens when the alpha comparison fails.
        switch (static_cast<uint8_t>((testReg >> 12) & 0x3u))
        {
        case 1: // FB_ONLY
            return {true, true, false};
        case 2: // ZB_ONLY
            return {false, false, true};
        case 3: // RGB_ONLY
            // RGB_ONLY is only distinct for RGBA32. The GS treats it as
            // FB_ONLY for RGB24 and RGBA16 framebuffers.
            if (framePsm == GS_PSM_CT32)
                return {true, false, false};
            return {true, true, false};
        case 0: // KEEP
        default:
            return {false, false, false};
        }
    }

    bool passesDestinationAlphaTest(uint64_t testReg, uint8_t framePsm, uint32_t rawFramebufferPixel)
    {
        const bool date = ((testReg >> 14) & 0x1u) != 0u;
        if (!date)
            return true;

        const bool datm = ((testReg >> 15) & 0x1u) != 0u;
        switch (framePsm)
        {
        case GS_PSM_CT32:
            return (((rawFramebufferPixel >> 31) & 0x1u) != 0u) == datm;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
            return (((rawFramebufferPixel >> 15) & 0x1u) != 0u) == datm;
        case GS_PSM_CT24:
            // RGB24 has no destination alpha, so DATE always passes.
            return true;
        default:
            return true;
        }
    }

    struct TextureCombineResult
    {
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t a;
    };

    TextureCombineResult combineTexture(const GSTex0Reg &tex,
                                        uint8_t vr,
                                        uint8_t vg,
                                        uint8_t vb,
                                        uint8_t va,
                                        uint8_t tr,
                                        uint8_t tg,
                                        uint8_t tb,
                                        uint8_t ta)
    {
        const bool textureHasAlpha = tex.tcc != 0u;
        TextureCombineResult out{tr, tg, tb, textureHasAlpha ? ta : va};

        switch (tex.tfx)
        {
        case 0: // MODULATE
            out.r = clampU8((tr * vr) >> 7);
            out.g = clampU8((tg * vg) >> 7);
            out.b = clampU8((tb * vb) >> 7);
            out.a = textureHasAlpha ? clampU8((ta * va) >> 7) : va;
            break;
        case 1: // DECAL
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        case 2: // HIGHLIGHT
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? clampU8(ta + va) : va;
            break;
        case 3: // HIGHLIGHT2
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? ta : va;
            break;
        default:
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        }

        return out;
    }

    uint32_t swizzleClutIndexCSM1(uint32_t index)
    {
        // CSM1 swaps address bits 3 and 4. Preserve the remaining bits:
        // 16-bit CLUTs expose a ninth address bit through CSA[4].
        return (index & ~0x18u) | ((index & 0x08u) << 1u) | ((index & 0x10u) >> 1u);
    }

    bool isFourBitIndexedPsm(uint8_t psm)
    {
        return psm == GS_PSM_T4 || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH;
    }

    bool isEightBitIndexedPsm(uint8_t psm)
    {
        return psm == GS_PSM_T8 || psm == GS_PSM_T8H;
    }

    uint8_t lerpChannel(uint8_t c00, uint8_t c10, uint8_t c01, uint8_t c11, float fx, float fy)
    {
        const float top = static_cast<float>(c00) + (static_cast<float>(c10) - static_cast<float>(c00)) * fx;
        const float bottom = static_cast<float>(c01) + (static_cast<float>(c11) - static_cast<float>(c01)) * fx;
        return clampU8(static_cast<int>(std::lround(top + (bottom - top) * fy)));
    }

    // lerpChannel for all four channels at once. Only for weights in [0, 1], where every intermediate stays
    // within the channels' range and the vector rounding (fused multiply-adds, then round half away from
    // zero) gives what the scalar code computes.
    uint32_t lerpTexels(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, float fx, float fy)
    {
#if defined(__ARM_NEON)
        auto channels = [](uint32_t texel)
        {
            const uint8x8_t bytes = vreinterpret_u8_u32(vdup_n_u32(texel));
            return vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes))));
        };
        const float32x4_t f00 = channels(c00);
        const float32x4_t f10 = channels(c10);
        const float32x4_t f01 = channels(c01);
        const float32x4_t f11 = channels(c11);
        const float32x4_t top = vfmaq_n_f32(f00, vsubq_f32(f10, f00), fx);
        const float32x4_t bottom = vfmaq_n_f32(f01, vsubq_f32(f11, f01), fx);
        const uint32x4_t rounded = vreinterpretq_u32_s32(vcvtaq_s32_f32(vfmaq_n_f32(top, vsubq_f32(bottom, top), fy)));
        const uint8x8_t packed = vmovn_u16(vcombine_u16(vmovn_u32(rounded), vdup_n_u16(0)));
        return vget_lane_u32(vreinterpret_u32_u8(packed), 0);
#else
        uint32_t out = 0u;
        for (uint32_t shift = 0; shift < 32u; shift += 8u)
            out |= static_cast<uint32_t>(lerpChannel(static_cast<uint8_t>(c00 >> shift), static_cast<uint8_t>(c10 >> shift),
                                                     static_cast<uint8_t>(c01 >> shift), static_cast<uint8_t>(c11 >> shift), fx, fy))
                   << shift;
        return out;
#endif
    }
}

namespace
{
    static constexpr uint32_t kDefaultDisplayWidth = 640u;
    static constexpr uint32_t kDefaultDisplayHeight = 448u;
    static constexpr uint32_t kHostFrameWidth = 640u;
    static constexpr uint32_t kHostFrameHeight = 512u;

    uint16_t encodeFramePixelPSMCT16(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        return static_cast<uint16_t>(((r >> 3) & 0x1Fu) |
                                     (((g >> 3) & 0x1Fu) << 5) |
                                     (((b >> 3) & 0x1Fu) << 10) |
                                     ((a >= 0x40u) ? 0x8000u : 0u));
    }

    void decodeDisplaySize(uint64_t display64, uint32_t &outWidth, uint32_t &outHeight)
    {
        const uint32_t dw = static_cast<uint32_t>((display64 >> 32) & 0x0FFFu);
        const uint32_t dh = static_cast<uint32_t>((display64 >> 44) & 0x07FFu);
        const uint32_t magh = static_cast<uint32_t>((display64 >> 23) & 0x0Fu);

        outWidth = (dw + 1u) / (magh + 1u);
        outHeight = dh + 1u;
        if (outWidth < 64u || outHeight < 64u)
        {
            outWidth = kDefaultDisplayWidth;
            outHeight = kDefaultDisplayHeight;
        }
        outWidth = std::min<uint32_t>(outWidth, kHostFrameWidth);
        outHeight = std::min<uint32_t>(outHeight, kHostFrameHeight);
    }

    GSFrameReg decodeDisplayFrame(uint64_t dispfb64)
    {
        GSFrameReg frame{};
        frame.fbp = static_cast<uint32_t>(dispfb64 & 0x1FFu);
        frame.fbw = static_cast<uint32_t>((dispfb64 >> 9) & 0x3Fu);
        frame.psm = static_cast<uint8_t>((dispfb64 >> 15) & 0x1Fu);
        return frame;
    }

    struct GSDisplayReadOrigin
    {
        uint32_t x = 0u;
        uint32_t y = 0u;
    };

    GSDisplayReadOrigin decodeDisplayReadOrigin(uint64_t dispfb64)
    {
        return {
            static_cast<uint32_t>((dispfb64 >> 32) & 0x7FFu),
            static_cast<uint32_t>((dispfb64 >> 43) & 0x7FFu)};
    }

    bool hasDisplaySetup(uint64_t display64, const GSFrameReg &frame)
    {
        const uint32_t dw = static_cast<uint32_t>((display64 >> 32) & 0x0FFFu);
        const uint32_t dh = static_cast<uint32_t>((display64 >> 44) & 0x07FFu);
        const uint32_t magh = static_cast<uint32_t>((display64 >> 23) & 0x0Fu);
        return frame.fbw != 0u || dw != 0u || dh != 0u || magh != 0u;
    }

    struct GSPmodeState
    {
        bool enableCrt1 = false;
        bool enableCrt2 = false;
        bool mmod = false;
        bool amod = false;
        bool slbg = false;
        uint8_t alp = 0u;
    };

    GSPmodeState decodePmode(uint64_t pmode64)
    {
        return {
            (pmode64 & 0x1ull) != 0ull,
            (pmode64 & 0x2ull) != 0ull,
            ((pmode64 >> 5) & 0x1ull) != 0ull,
            ((pmode64 >> 6) & 0x1ull) != 0ull,
            ((pmode64 >> 7) & 0x1ull) != 0ull,
            static_cast<uint8_t>((pmode64 >> 8) & 0xFFu)};
    }

    struct GSSmode2State
    {
        bool interlaced = false;
        bool frameMode = true;
    };

    GSSmode2State decodeSMode2(uint64_t smode2)
    {
        return {(smode2 & 0x1ull) != 0ull, ((smode2 >> 1) & 0x1ull) != 0ull};
    }

    void normalizePresentationAlpha(std::vector<uint8_t> &pixels, uint32_t width, uint32_t height)
    {
        for (uint32_t y = 0; y < height; ++y)
        {
            uint8_t *row = pixels.data() + y * kHostFrameWidth * 4u;
            for (uint32_t x = 0; x < width; ++x)
                row[x * 4u + 3u] = 255u;
        }
    }

    uint8_t blendPresentationChannel(uint8_t src, uint8_t dst, uint32_t factor)
    {
        const int delta = static_cast<int>(src) - static_cast<int>(dst);
        return GSInternal::clampU8(static_cast<int>(dst) + ((delta * static_cast<int>(factor)) / 255));
    }

    uint32_t countNonBlackPixels(const std::vector<uint8_t> &pixels, uint32_t width, uint32_t height)
    {
        uint32_t count = 0u;
        for (uint32_t y = 0; y < height; ++y)
        {
            const uint8_t *row = pixels.data() + y * kHostFrameWidth * 4u;
            for (uint32_t x = 0; x < width; ++x)
            {
                if (row[x * 4u] != 0u || row[x * 4u + 1u] != 0u || row[x * 4u + 2u] != 0u)
                    ++count;
            }
        }
        return count;
    }
}

GSCpuBackend::GSCpuBackend()
{
    using namespace GSMem;
    static std::once_flag lookupTablesOnce;
    std::call_once(lookupTablesOnce, []()
                   { InitLookupTables(); });
    for (size_t i = 0; i < kPsmHandlerCount; ++i)
    {
        switch (i)
        {
        case GS_PSM_CT32:
            m_readVramFuncs[i] = ReadCT32;
            m_writeVramFuncs[i] = WriteCT32;
            break;
        case GS_PSM_CT24:
            m_readVramFuncs[i] = ReadCT24;
            m_writeVramFuncs[i] = WriteCT24;
            break;
        case GS_PSM_CT16:
            m_readVramFuncs[i] = ReadCT16;
            m_writeVramFuncs[i] = WriteCT16;
            break;
        case GS_PSM_CT16S:
            m_readVramFuncs[i] = ReadCT16S;
            m_writeVramFuncs[i] = WriteCT16S;
            break;
        case GS_PSM_T8:
            m_readVramFuncs[i] = ReadP8;
            m_writeVramFuncs[i] = WriteP8;
            break;
        case GS_PSM_T8H:
            m_readVramFuncs[i] = ReadP8H;
            m_writeVramFuncs[i] = WriteP8H;
            break;
        case GS_PSM_T4:
            m_readVramFuncs[i] = ReadP4;
            m_writeVramFuncs[i] = WriteP4;
            break;
        case GS_PSM_T4HH:
            m_readVramFuncs[i] = ReadP4HH;
            m_writeVramFuncs[i] = WriteP4HH;
            break;
        case GS_PSM_T4HL:
            m_readVramFuncs[i] = ReadP4HL;
            m_writeVramFuncs[i] = WriteP4HL;
            break;
        case GS_PSM_Z32:
            m_readVramFuncs[i] = ReadZ32;
            m_writeVramFuncs[i] = WriteZ32;
            break;
        case GS_PSM_Z24:
            m_readVramFuncs[i] = ReadZ24;
            m_writeVramFuncs[i] = WriteZ24;
            break;
        case GS_PSM_Z16:
            m_readVramFuncs[i] = ReadZ16;
            m_writeVramFuncs[i] = WriteZ16;
            break;
        case GS_PSM_Z16S:
            m_readVramFuncs[i] = ReadZ16S;
            m_writeVramFuncs[i] = WriteZ16S;
            break;
        default:
            m_readVramFuncs[i] = ReadNull;
            m_writeVramFuncs[i] = WriteNull;
            break;
        }
    }
    Reset();
}



class GSCpuBackend::RasterWorkers
{
public:
    explicit RasterWorkers(uint32_t participants)
        : m_participants(participants)
    {
        for (uint32_t index = 1; index < participants; ++index)
            m_threads.emplace_back([this, index]() { loop(index); });
    }

    ~RasterWorkers()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_start.notify_all();
        for (std::thread &thread : m_threads)
            thread.join();
    }

    uint32_t participants() const { return m_participants; }

    // Starts job on the worker threads only; the caller joins it with finish(), which also runs it on the
    // calling thread so the caller helps with whatever is left instead of waiting.
    void start(const std::function<void(uint32_t)> *job)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_job = job;
            m_remaining = m_participants - 1u;
            ++m_generation;
        }
        m_start.notify_all();
    }

    void finish()
    {
        (*m_job)(0u);
        std::unique_lock<std::mutex> lock(m_mutex);
        m_done.wait(lock, [this]() { return m_remaining == 0u; });
        m_job = nullptr;
    }

    // Runs band(i) for i in [0, bands), each once, with every participant taking the next band as it
    // finishes one, so a band that was estimated low does not leave the others waiting.
    void runBands(uint32_t bands, const std::function<void(uint32_t)> &band)
    {
        std::atomic<uint32_t> next{0u};
        const std::function<void(uint32_t)> job = [&](uint32_t)
        {
            for (uint32_t i = next.fetch_add(1u, std::memory_order_relaxed); i < bands; i = next.fetch_add(1u, std::memory_order_relaxed))
                band(i);
        };
        run(job);
    }

    // Runs job(i) for every participant; the caller is participant 0.
    void run(const std::function<void(uint32_t)> &job)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_job = &job;
            m_remaining = m_participants - 1u;
            ++m_generation;
        }
        m_start.notify_all();
        job(0u);
        std::unique_lock<std::mutex> lock(m_mutex);
        m_done.wait(lock, [this]() { return m_remaining == 0u; });
        m_job = nullptr;
    }

private:
    void loop(uint32_t index)
    {
        uint64_t seen = 0;
        for (;;)
        {
            const std::function<void(uint32_t)> *job = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_start.wait(lock, [&]() { return m_stop || m_generation != seen; });
                if (m_stop)
                    return;
                seen = m_generation;
                job = m_job;
            }
            (*job)(index);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (--m_remaining == 0u)
                    m_done.notify_one();
            }
        }
    }

    uint32_t m_participants = 1;
    std::vector<std::thread> m_threads;
    std::mutex m_mutex;
    std::condition_variable m_start;
    std::condition_variable m_done;
    const std::function<void(uint32_t)> *m_job = nullptr;
    uint64_t m_generation = 0;
    uint32_t m_remaining = 0;
    bool m_stop = false;
};

namespace
{
    uint32_t defaultRasterParticipants()
    {
        static const uint32_t participants = []()
        {
            if (const char *value = std::getenv("PS2X_GS_THREADS"))
                return static_cast<uint32_t>(std::clamp(std::atoi(value), 1, 16));
            // The EE game thread and the host window each need a core; 3D scenes are fill-rate bound and
            // keep scaling with every raster thread up to that (20 -> 27 vblanks/s on 8 cores going 4 -> 6).
            const uint32_t cores = std::max(1u, std::thread::hardware_concurrency());
            return std::clamp(cores > 2u ? cores - 2u : 1u, 1u, 8u);
        }();
        return participants;
    }

    constexpr size_t kMaxPendingPrimitives = 8192u;
    // Row ranges per participant: pixel estimates are only bounding boxes, and a participant can run on a
    // slow core or be preempted, so ranges down to single 8-row groups taken on demand keep every participant
    // busy until the batch ends (4 per participant left workers 16% idle in 3D scenes).
    constexpr uint32_t kBandsPerWorker = 32u;
    constexpr uint64_t kMaxPendingPixels = 1u << 22u;
    // Below this, waking the workers costs more than drawing the batch on the calling thread.
    constexpr uint64_t kMinParallelPixels = 16384u;

    // T8H/T4HL/T4HH texels are the top byte of 32-bit words, which RGB24/Z24 writes never change, so such a
    // texture can share pages with a 24-bit colour or depth buffer without depending on what is drawn.
    bool readsTopByteOnly(uint32_t psm)
    {
        return psm == GS_PSM_T8H || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH;
    }

    bool keepsTopByte(uint32_t psm)
    {
        return psm == GS_PSM_CT24 || psm == GS_PSM_Z24;
    }

    // The pages of a span as a mask. Queueing tests and marks several spans of a whole frame per primitive,
    // which bit by bit cost the GS thread more than 5% of its time in 3D scenes.
    // libc++ shifts a bitset bit by bit (copy_backward over bit iterators), which showed up at ~10% of the GS
    // thread; the mask is built in 64-bit words instead and copied into the bitset, whose storage is those
    // words, lowest bit first (checked once against the slow construction).
    std::bitset<512> spanMaskSlow(const PageSpan &span)
    {
        std::bitset<512> mask;
        for (uint32_t i = 0; i < std::min<uint32_t>(span.count, 512u); ++i)
            mask.set((span.first + i) % 512u);
        return mask;
    }

    bool bitsetWordsWork()
    {
        static const bool ok = []()
        {
            if (sizeof(std::bitset<512>) != 64u || !std::is_trivially_copyable<std::bitset<512>>::value)
                return false;
            const PageSpan probe{70u, 3u};
            uint64_t words[8] = {};
            words[1] = 7ull << 6;
            std::bitset<512> fast;
            std::memcpy(&fast, words, sizeof(words));
            const bool same = fast == spanMaskSlow(probe);
            std::fprintf(stderr, "[gsstats] bitset word masks %s\n", same ? "on" : "off (layout differs)");
            return same;
        }();
        return ok;
    }

    std::bitset<512> spanMaskBuild(const PageSpan &span);

    // QueuePrimitive asks for the masks of the same few spans (frame, depth, texture) for every primitive:
    // a tiny per-thread cache of the last ones skips rebuilding them.
    const std::bitset<512> &spanMaskCached(const PageSpan &span)
    {
        struct Entry { uint32_t first = ~0u, count = ~0u; std::bitset<512> mask; };
        // Only the GS thread queues primitives (under m_mutex), so plain statics; thread_local lookups cost ~3%.
        static Entry cache[4];
        static uint32_t next = 0;
        for (Entry &e : cache)
            if (e.first == span.first && e.count == span.count)
                return e.mask;
        Entry &e = cache[next++ & 3u];
        e.first = span.first;
        e.count = span.count;
        e.mask = spanMaskBuild(span);
        return e.mask;
    }

    std::bitset<512> spanMask(const PageSpan &span)
    {
        return spanMaskCached(span);
    }

    std::bitset<512> spanMaskBuild(const PageSpan &span)
    {
        std::bitset<512> mask;
        if (span.count == 0u)
            return mask;
        if (span.count >= 512u)
            return mask.set();
        if (!bitsetWordsWork())
            return spanMaskSlow(span);
        uint64_t words[8] = {};
        auto setRange = [&](uint32_t begin, uint32_t end) // [begin, end) within 0..512
        {
            while (begin < end)
            {
                const uint32_t w = begin / 64u, b = begin % 64u;
                const uint32_t n = std::min<uint32_t>(64u - b, end - begin);
                words[w] |= (n == 64u ? ~0ull : ((1ull << n) - 1ull)) << b;
                begin += n;
            }
        };
        const uint32_t first = span.first % 512u;
        if (first + span.count <= 512u)
            setRange(first, first + span.count);
        else
        {
            setRange(first, 512u);
            setRange(0u, first + span.count - 512u);
        }
        std::memcpy(&mask, words, sizeof(words));
        return mask;
    }

    // Range [first, first + count) of a 512-page set (wrapping), as (word, mask) pieces: at most 9.
    template <typename Fn>
    inline void forSpanWords(const PageSpan &span, Fn &&fn)
    {
        if (span.count >= 512u)
        {
            for (uint32_t w = 0; w < 8u; ++w)
                fn(w, ~0ull);
            return;
        }
        auto range = [&](uint32_t begin, uint32_t end)
        {
            while (begin < end)
            {
                const uint32_t w = begin / 64u, b = begin % 64u;
                const uint32_t n = std::min<uint32_t>(64u - b, end - begin);
                fn(w, (n == 64u ? ~0ull : ((1ull << n) - 1ull)) << b);
                begin += n;
            }
        };
        const uint32_t first = span.first % 512u;
        if (first + span.count <= 512u)
            range(first, first + span.count);
        else
        {
            range(first, 512u);
            range(0u, first + span.count - 512u);
        }
    }

    // Page sets are tested and marked for several spans per queued primitive; working on the bitset's words
    // directly (layout checked once by bitsetWordsWork) avoids building a 512-bit mask for each, and a span
    // marked into the same set again (consecutive primitives in the same pages) is skipped.
    uint64_t g_pageSetEpoch = 1; // bumped whenever queued page sets are cleared

    void markPages(std::bitset<512> &pages, const PageSpan &span)
    {
        if (span.count == 0u)
            return;
        if (!bitsetWordsWork())
        {
            pages |= spanMaskCached(span);
            return;
        }
        struct Memo { const void *set = nullptr; uint32_t first = ~0u, count = ~0u; uint64_t epoch = 0; };
        static Memo memo[16];
        static uint32_t next = 0;
        for (const Memo &m : memo)
            if (m.set == &pages && m.first == span.first && m.count == span.count && m.epoch == g_pageSetEpoch)
                return;
        Memo *slot = &memo[next++ & 15u];
        char *base = reinterpret_cast<char *>(&pages);
        forSpanWords(span, [&](uint32_t w, uint64_t m) {
            uint64_t word;
            std::memcpy(&word, base + w * 8u, 8u);
            word |= m;
            std::memcpy(base + w * 8u, &word, 8u);
        });
        *slot = Memo{&pages, span.first, span.count, g_pageSetEpoch};
    }

    template <typename Fn>
    void forSpanPages(const PageSpan &span, Fn &&fn)
    {
        const uint32_t n = std::min<uint32_t>(span.count, 512u);
        for (uint32_t k = 0; k < n; ++k)
            fn((span.first + k) % 512u);
    }

    bool anyPage(const std::bitset<512> &pages, const PageSpan &span)
    {
        if (span.count == 0u)
            return false;
        if (!bitsetWordsWork())
            return (pages & spanMaskCached(span)).any();
        const char *base = reinterpret_cast<const char *>(&pages);
        bool hit = false;
        forSpanWords(span, [&](uint32_t w, uint64_t m) {
            uint64_t word;
            std::memcpy(&word, base + w * 8u, 8u);
            hit = hit || (word & m) != 0u;
        });
        return hit;
    }

    struct PixelBounds
    {
        int x0 = 0;
        int y0 = 0;
        int x1 = -1;
        int y1 = -1;

        bool empty() const { return x1 < x0 || y1 < y0; }
        uint64_t area() const { return empty() ? 0u : static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1); }
    };

    // Pixels a primitive can draw: its vertex box (rounded outwards, as every rasterizer stays inside it)
    // within the scissor.
    PixelBounds primitiveBounds(const GSPrimitiveBatch &batch)
    {
        const auto &ctx = batch.state.context;
        float minX = batch.vertices[0].x, maxX = minX, minY = batch.vertices[0].y, maxY = minY;
        for (uint32_t i = 1; i < std::min<uint32_t>(batch.vertexCount, 3u); ++i)
        {
            minX = std::min(minX, batch.vertices[i].x);
            maxX = std::max(maxX, batch.vertices[i].x);
            minY = std::min(minY, batch.vertices[i].y);
            maxY = std::max(maxY, batch.vertices[i].y);
        }
        auto toPixel = [](double value, int offset, int lo, int hi)
        {
            const double pixel = value - static_cast<double>(offset);
            if (!(pixel >= static_cast<double>(lo)))
                return lo;
            if (pixel > static_cast<double>(hi))
                return hi;
            return static_cast<int>(pixel);
        };
        const int ofx = static_cast<int>(ctx.xyoffset.ofx >> 4);
        const int ofy = static_cast<int>(ctx.xyoffset.ofy >> 4);
        const int sx0 = static_cast<int>(ctx.scissor.x0), sx1 = static_cast<int>(ctx.scissor.x1);
        const int sy0 = static_cast<int>(ctx.scissor.y0), sy1 = static_cast<int>(ctx.scissor.y1);
        PixelBounds bounds;
        if (std::isnan(minX) || std::isnan(maxX) || std::isnan(minY) || std::isnan(maxY))
            return {sx0, sy0, sx1, sy1};
        if (maxX - ofx < sx0 || minX - ofx > sx1 + 1 || maxY - ofy < sy0 || minY - ofy > sy1 + 1)
            return bounds;
        bounds.x0 = toPixel(std::floor(static_cast<double>(minX)), ofx, sx0, sx1);
        bounds.x1 = toPixel(std::ceil(static_cast<double>(maxX)), ofx, sx0, sx1);
        bounds.y0 = toPixel(std::floor(static_cast<double>(minY)), ofy, sy0, sy1);
        bounds.y1 = toPixel(std::ceil(static_cast<double>(maxY)), ofy, sy0, sy1);
        return bounds;
    }

    // Each row also costs some setup besides its pixels.
    constexpr uint64_t kRowCost = 8u;

    void addRowWeights(std::array<uint64_t, 256> &weights, const PixelBounds &bounds)
    {
        if (bounds.empty())
            return;
        const uint64_t width = static_cast<uint64_t>(bounds.x1 - bounds.x0 + 1) + kRowCost;
        for (int group = bounds.y0 >> 3; group <= (bounds.y1 >> 3) && group < 256; ++group)
        {
            const int rows = std::min(bounds.y1, group * 8 + 7) - std::max(bounds.y0, group * 8) + 1;
            weights[static_cast<size_t>(group)] += width * static_cast<uint64_t>(rows);
        }
    }
}

void GSCpuBackend::BalanceRows(const RowWeights &weights, uint32_t participants, std::vector<RowRange> &ranges)
{
    // Contiguous ranges keep each band's writes together; cuts fall between 8-row groups, which no
    // swizzled block straddles.
    ranges.assign(participants, RowRange{});
    uint64_t total = 0u;
    for (uint64_t weight : weights)
        total += weight;
    uint64_t sum = 0u;
    uint32_t band = 0u;
    int begin = std::numeric_limits<int>::min();
    for (uint32_t group = 0; group < kRowGroups && band + 1u < participants; ++group)
    {
        sum += weights[group];
        while (band + 1u < participants && sum * participants >= total * (band + 1u))
        {
            const int end = static_cast<int>((group + 1u) * 8u);
            ranges[band] = {begin, end};
            begin = end;
            ++band;
        }
    }
    ranges[band] = {begin, std::numeric_limits<int>::max()};
}

void GSCpuBackend::OrderBands(const RowWeights &weights, const std::vector<RowRange> &ranges, std::vector<uint32_t> &order)
{
    // Heaviest first: a heavy band taken last keeps every other participant waiting for it at the end of
    // the batch.
    std::vector<uint64_t> load(ranges.size(), 0u);
    for (size_t i = 0; i < ranges.size(); ++i)
    {
        const int64_t begin = std::max<int64_t>(ranges[i].begin, 0);
        const int64_t end = std::min<int64_t>(ranges[i].end, static_cast<int64_t>(kRowGroups) * 8);
        for (int64_t group = begin / 8; group < (end + 7) / 8; ++group)
            load[i] += weights[static_cast<size_t>(group)];
    }
    order.resize(ranges.size());
    for (uint32_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return load[a] > load[b]; });
}

GSCpuBackend::~GSCpuBackend()
{
    SetAsync(false);
    // Workers must not outlive the batch they draw, nor the batch the backend that owns it.
    std::lock_guard<std::mutex> lock(m_mutex);
    WaitInFlightUnlocked();
}

void GSCpuBackend::SetRasterThreads(uint32_t participants)
{
    WaitForQueue();
    std::lock_guard<std::mutex> lock(m_mutex);
    FlushPendingUnlocked(FlushReason::Other);
    m_rasterParticipants = participants;
}

uint32_t GSCpuBackend::RasterParticipants() const
{
    return m_rasterParticipants != 0u ? m_rasterParticipants : defaultRasterParticipants();
}

namespace
{
// Groups of "copy strips": full-height sprites that sample exactly their own columns of the buffer they draw
// into (identity or vertically shifted copies, as post effects draw them in 32-pixel strips). Serially each
// strip only ever reads its own columns, so strips with disjoint columns are drawn at once, one per worker.
struct StripGroup
{
    std::vector<GSPrimitiveBatch> prims;
    std::vector<std::pair<int, int>> cols;
    std::vector<GSMem::TexturePageCache> caches;
    uint32_t fbp = 0, fbw = 0, psm = 0;
    bool drawing = false;
};
StripGroup &stripGroup()
{
    static StripGroup g;
    return g;
}
bool stripsEnabled()
{
    static const bool on = []() { const char *v = std::getenv("PS2X_GS_STRIPS"); return !v || v[0] != '0'; }();
    return on;
}
bool isIntegral(float v) { return std::floor(v) == v; }
// Column range [x0, x1) the sprite writes, when it is a copy strip.
bool copyStripColumns(const GSPrimitiveBatch &batch, int &x0, int &x1)
{
    const GSDrawState &st = batch.state;
    const auto &ctx = st.context;
    if (st.prim.type != GS_PRIM_SPRITE || !st.prim.tme || !st.prim.fst || batch.vertexCount != 2u)
        return false;
    const uint8_t tpsm = ctx.tex0.psm;
    if (!(tpsm == 0x00u || tpsm == 0x01u || tpsm == 0x02u || tpsm == 0x0Au) || tpsm != ctx.frame.psm)
        return false;
    if (ctx.tex0.tbp0 != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != ctx.frame.fbw)
        return false;
    if (!ctx.zbuf.zmask || ((ctx.tex1 >> 2) & 7u) != 0u || (ctx.clamp & 0xAu) != 0u)
        return false;
    const GSVertex &a = batch.vertices[0], &b = batch.vertices[1];
    const float ox = static_cast<float>(ctx.xyoffset.ofx >> 4), oy = static_cast<float>(ctx.xyoffset.ofy >> 4);
    const float X0 = std::min(a.x, b.x) - ox, X1 = std::max(a.x, b.x) - ox;
    const float Y0 = std::min(a.y, b.y) - oy, Y1 = std::max(a.y, b.y) - oy;
    const float U0 = std::min(a.u, b.u) / 16.0f, U1 = std::max(a.u, b.u) / 16.0f;
    const float V0 = std::min(a.v, b.v) / 16.0f, V1 = std::max(a.v, b.v) / 16.0f;
    // u must follow x (same direction, scale 1, same columns) and v must follow y at scale 1.
    if ((a.x < b.x) != (a.u < b.u) || (a.y < b.y) != (a.v < b.v))
        return false;
    if (!isIntegral(X0) || !isIntegral(X1) || !isIntegral(Y0) || !isIntegral(Y1) || !isIntegral(U0) || !isIntegral(U1) ||
        !isIntegral(V0) || !isIntegral(V1))
        return false;
    if (U0 != X0 || U1 != X1 || (V1 - V0) != (Y1 - Y0) || X1 <= X0 || X0 < 0.0f || X1 > 2048.0f)
        return false;
    x0 = static_cast<int>(X0);
    x1 = static_cast<int>(X1);
    return true;
}
// A sprite sampling only its own pixel rows of the buffer it draws into (v follows y exactly): rows are then
// independent, and a band of rows drawn with its own copy-on-miss cache sees what a serial draw would.
bool rowLocalSelfSprite(const GSPrimitiveBatch &batch)
{
    const GSDrawState &st = batch.state;
    const auto &ctx = st.context;
    if (st.prim.type != GS_PRIM_SPRITE || !st.prim.tme || !st.prim.fst || batch.vertexCount != 2u)
        return false;
    const uint8_t tpsm = ctx.tex0.psm;
    if (!(tpsm == 0x00u || tpsm == 0x01u || tpsm == 0x02u || tpsm == 0x0Au) || tpsm != ctx.frame.psm)
        return false;
    if (ctx.tex0.tbp0 != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != ctx.frame.fbw)
        return false;
    if (!ctx.zbuf.zmask || ((ctx.tex1 >> 2) & 7u) != 0u || ((ctx.clamp >> 2) & 3u) >= 2u)
        return false;
    const GSVertex &a = batch.vertices[0], &b = batch.vertices[1];
    const float oy = static_cast<float>(ctx.xyoffset.ofy >> 4);
    const float Y0 = std::min(a.y, b.y) - oy, Y1 = std::max(a.y, b.y) - oy;
    const float V0 = std::min(a.v, b.v) / 16.0f, V1 = std::max(a.v, b.v) / 16.0f;
    if ((a.y < b.y) != (a.v < b.v))
        return false;
    return isIntegral(Y0) && isIntegral(Y1) && V0 == Y0 && V1 == Y1 && Y1 > Y0;
}
} // namespace

namespace
{
// PS2X_ALONE_LOG: histogram of primitives drawn alone (serially) and why.
void aloneLog(int reason, const GSPrimitiveBatch &batch)
{
    static const bool on = std::getenv("PS2X_ALONE_LOG") != nullptr;
    if (!on)
        return;
    const auto &st = batch.state;
    const auto &ctx = st.context;
    char key[256];
    std::snprintf(key, sizeof(key), "r=%d type=%u fbp=%u fbw=%u fpsm=0x%x fbmsk=%08x zbp=%u zpsm=0x%x zmsk=%d test=0x%llx tme=%d tbp0=%u tbw=%u tpsm=0x%x abe=%d alpha=0x%llx sc=%u,%u-%u,%u",
                  reason, static_cast<unsigned>(st.prim.type), ctx.frame.fbp, ctx.frame.fbw, ctx.frame.psm, ctx.frame.fbmsk, ctx.zbuf.zbp, ctx.zbuf.psm,
                  ctx.zbuf.zmask ? 1 : 0, static_cast<unsigned long long>(ctx.test), st.prim.tme ? 1 : 0, ctx.tex0.tbp0, ctx.tex0.tbw, ctx.tex0.psm,
                  st.prim.abe ? 1 : 0, static_cast<unsigned long long>(ctx.alpha), static_cast<unsigned>(ctx.scissor.x0), static_cast<unsigned>(ctx.scissor.y0),
                  static_cast<unsigned>(ctx.scissor.x1), static_cast<unsigned>(ctx.scissor.y1));
    {
        static uint64_t seen = 0;
        ++seen;
        if (seen > 8000 && seen <= 8200)
        {
            const auto &v0 = batch.vertices[0], &v1 = batch.vertices[1];
            const float ox = static_cast<float>(ctx.xyoffset.ofx >> 4), oy = static_cast<float>(ctx.xyoffset.ofy >> 4);
            std::fprintf(stderr, "[alonegeo] #%llu clamp=0x%llx alpha=0x%llx r=%d type=%u fst=%d xy0=(%.2f,%.2f) xy1=(%.2f,%.2f) uv0=(%.2f,%.2f) uv1=(%.2f,%.2f) st0=(%g,%g,%g) st1=(%g,%g,%g) rgba0=(%u,%u,%u,%u) tex1=0x%llx tw=%u th=%u\n",
                         static_cast<unsigned long long>(seen), static_cast<unsigned long long>(ctx.clamp), static_cast<unsigned long long>(ctx.alpha), reason, static_cast<unsigned>(st.prim.type), st.prim.fst ? 1 : 0,
                         v0.x - ox, v0.y - oy, v1.x - ox, v1.y - oy, v0.u / 16.0f, v0.v / 16.0f, v1.u / 16.0f, v1.v / 16.0f,
                         v0.s, v0.t, v0.q, v1.s, v1.t, v1.q, v0.r, v0.g, v0.b, v0.a, static_cast<unsigned long long>(ctx.tex1),
                         static_cast<unsigned>(st.textureWidth), static_cast<unsigned>(st.textureHeight));
        }
    }
    static std::map<std::string, std::pair<uint64_t, uint64_t>> hist;
    auto &h = hist[key];
    ++h.first;
    h.second += batch.vertexCount;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(now - last).count() >= 10.0)
    {
        last = now;
        std::vector<std::pair<std::string, std::pair<uint64_t, uint64_t>>> rows(hist.begin(), hist.end());
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.first > b.second.first; });
        for (size_t k = 0; k < rows.size() && k < 12; ++k)
            std::fprintf(stderr, "[alone] n=%llu verts=%llu %s\n", static_cast<unsigned long long>(rows[k].second.first),
                         static_cast<unsigned long long>(rows[k].second.second), rows[k].first.c_str());
        hist.clear();
    }
}
} // namespace

bool GSCpuBackend::DrawRowLocalParallelUnlocked(const GSPrimitiveBatch &batch)
{
    static const bool on = []() { const char *v = std::getenv("PS2X_GS_ROWLOCAL"); return !v || v[0] != '0'; }();
    if (!on || RasterParticipants() <= 1u || !rowLocalSelfSprite(batch))
        return false;
    const auto &ctx = batch.state.context;
    const int rows = static_cast<int>(ctx.scissor.y1) + 1;
    const uint32_t bands = std::max<uint32_t>(1u, std::min<uint32_t>(RasterParticipants() * 4u, static_cast<uint32_t>(rows / 8)));
    static std::vector<GSMem::TexturePageCache> caches;
    if (caches.size() < bands)
        caches.resize(bands);
    const uint32_t fbw = std::max<u32>(ctx.frame.fbw, 1u);
    const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, ctx.frame.psm, 0u, 0u, ctx.scissor.x1, ctx.scissor.y1);
    for (uint32_t i = 0; i < bands; ++i)
    {
        caches[i].Invalidate();
        caches[i].SetCopyOnMiss(true, frame.first, frame.count, 0u, 0u);
    }
    if (!m_workers || m_workers->participants() != RasterParticipants())
        m_workers = std::make_unique<RasterWorkers>(RasterParticipants());
    m_workers->runBands(bands, [&](uint32_t i)
    {
        RasterContext raster{};
        raster.rowBegin = static_cast<int>(static_cast<uint64_t>(rows) * i / bands);
        raster.rowEnd = static_cast<int>(static_cast<uint64_t>(rows) * (i + 1u) / bands);
        if (i == 0u)
            raster.rowBegin = std::numeric_limits<int>::min();
        if (i + 1u == bands)
            raster.rowEnd = std::numeric_limits<int>::max();
        raster.cache = &caches[i];
        DrawPrimitiveRows(batch, raster);
        caches[i].SetCopyOnMiss(false);
    });
    m_texturePageCache.Invalidate();
    return true;
}

void GSCpuBackend::DrawStripGroupUnlocked()
{
    StripGroup &g = stripGroup();
    if (g.prims.empty() || g.drawing)
        return;
    g.drawing = true;
    // Copy strips sample the buffer they draw into. On the GPU they read a snapshot of VRAM taken right
    // before the group (the strips of a group cover disjoint columns), so earlier GPU work need not finish.
    if (m_metal && !m_inflight.active && m_texturePageCache.MatchesVram(m_vram) && m_metal->CanDraw(g.prims))
    {
        static const std::vector<std::array<uint32_t, 256>> noCluts;
        static const std::vector<int32_t> noClutIndex;
        // The strips sample their own frame buffer: snapshot the pages any of them can touch.
        uint32_t snapFirst = 0u, snapCount = 0u;
        {
            std::bitset<512> pages;
            for (const GSPrimitiveBatch &b : g.prims)
            {
                const auto &ctx = b.state.context;
                const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), std::max<u32>(ctx.frame.fbw, 1u),
                                                ctx.frame.psm, 0u, 0u, ctx.scissor.x1, ctx.scissor.y1);
                for (uint32_t k = 0; k < frame.count && k < 512u; ++k)
                    pages.set((frame.first + k) % 512u);
                const uint32_t tw = 1u << std::min<uint32_t>(ctx.tex0.tw, 10u), th = 1u << std::min<uint32_t>(ctx.tex0.th, 10u);
                const PageSpan texSpan = pageSpan(ctx.tex0.tbp0, std::max<u32>(ctx.tex0.tbw, 1u), ctx.tex0.psm, 0u, 0u, tw - 1u, th - 1u);
                for (uint32_t k = 0; k < texSpan.count && k < 512u; ++k)
                    pages.set((texSpan.first + k) % 512u);
            }
            // Smallest wrapping range covering the set: start after the longest run of clear pages.
            uint32_t bestStart = 0u, bestLen = 0u, run = 0u;
            for (uint32_t i = 0; i < 1024u; ++i)
            {
                if (!pages.test(i % 512u))
                {
                    ++run;
                    if (run > bestLen && run <= 512u)
                    {
                        bestLen = run;
                        bestStart = (i + 1u) % 512u;
                    }
                }
                else
                    run = 0u;
            }
            snapFirst = bestStart;
            snapCount = 512u - bestLen;
        }
        if (m_metal->Submit(g.prims, noCluts, noClutIndex, true, snapFirst, snapCount))
        {
            for (const GSPrimitiveBatch &b : g.prims)
            {
                const auto &ctx = b.state.context;
                const uint32_t fbw = std::max<u32>(ctx.frame.fbw, 1u);
                const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, ctx.frame.psm, 0u, 0u,
                                                ctx.scissor.x1, ctx.scissor.y1);
                for (uint32_t k = 0; k < frame.count; ++k)
                {
                    const uint32_t pg = (frame.first + k) % 512u;
                    m_gpuWritePages.set(pg);
                    m_gpuRasterWritePages.set(pg);
                    m_gpuReadPages.set(pg);
                }
            }
            m_gpuInFlight = true;
            m_texturePageCache.Invalidate();
            if (gsStatsEnabled())
                gsStats().alonePrims.fetch_add(g.prims.size(), std::memory_order_relaxed);
            g.prims.clear();
            g.cols.clear();
            g.drawing = false;
            return;
        }
    }
    WaitInFlightUnlocked();
    const uint32_t n = static_cast<uint32_t>(g.prims.size());
    if (g.caches.size() < n)
        g.caches.resize(n);
    for (uint32_t i = 0; i < n; ++i)
    {
        const auto &ctx = g.prims[i].state.context;
        const uint32_t fbw = std::max<u32>(ctx.frame.fbw, 1u);
        const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, ctx.frame.psm, 0u, 0u, ctx.scissor.x1, ctx.scissor.y1);
        g.caches[i].Invalidate();
        g.caches[i].SetCopyOnMiss(true, frame.first, frame.count, 0u, 0u);
    }
    auto drawOne = [&](uint32_t i)
    {
        RasterContext raster{};
        raster.cache = &g.caches[i];
        DrawPrimitiveRows(g.prims[i], raster);
        g.caches[i].SetCopyOnMiss(false);
    };
    if (n == 1u || RasterParticipants() <= 1u)
    {
        for (uint32_t i = 0; i < n; ++i)
            drawOne(i);
    }
    else
    {
        if (!m_workers || m_workers->participants() != RasterParticipants())
            m_workers = std::make_unique<RasterWorkers>(RasterParticipants());
        m_workers->runBands(n, drawOne);
    }
    // A serial draw leaves the last strip's page in the cache; start clean instead.
    m_texturePageCache.Invalidate();
    if (gsStatsEnabled())
        gsStats().alonePrims.fetch_add(n, std::memory_order_relaxed);
    g.prims.clear();
    g.cols.clear();
    g.drawing = false;
}

void GSCpuBackend::QueuePrimitive(const GSPrimitiveBatch &batch)
{
    if (stripsEnabled())
    {
        StripGroup &g = stripGroup();
        int sx0 = 0, sx1 = 0;
        if (copyStripColumns(batch, sx0, sx1))
        {
            const auto &fr = batch.state.context.frame;
            bool fits = g.prims.empty() || (g.fbp == fr.fbp && g.fbw == fr.fbw && g.psm == fr.psm);
            for (size_t k = 0; fits && k < g.cols.size(); ++k)
                if (sx0 < g.cols[k].second && g.cols[k].first < sx1)
                    fits = false;
            if (!fits)
                DrawStripGroupUnlocked();
            if (g.prims.empty())
            {
                // With the GPU the group is drawn in order after queued GPU work; no need to wait for it.
                if (m_metal)
                    FlushPendingAsyncUnlocked(FlushReason::DrawAlone);
                else
                    FlushPendingUnlocked(FlushReason::DrawAlone);
                g.fbp = fr.fbp;
                g.fbw = fr.fbw;
                g.psm = fr.psm;
            }
            g.prims.push_back(batch);
            g.cols.emplace_back(sx0, sx1);
            return;
        }
        DrawStripGroupUnlocked();
    }
    const GSDrawState &state = batch.state;
    const auto &ctx = state.context;
    const uint32_t maxX = ctx.scissor.x1;
    const uint32_t maxY = ctx.scissor.y1;
    const uint32_t fbw = std::max<u32>(ctx.frame.fbw, 1u);
    // Rows the primitive can touch: its vertex bounding box (window space, 2 px margin) inside the scissor.
    uint32_t rowFirst = 0u, rowLast = maxY;
    {
        static const bool tightSpans = []() { const char *v = std::getenv("PS2X_GS_TIGHT_SPANS"); return !v || v[0] != '0'; }();
        if (tightSpans && batch.vertexCount > 0u)
        {
            const float oy = static_cast<float>(ctx.xyoffset.ofy >> 4);
            float y0 = batch.vertices[0].y, y1 = y0;
            for (uint32_t k = 1; k < batch.vertexCount; ++k)
            {
                y0 = std::min(y0, batch.vertices[k].y);
                y1 = std::max(y1, batch.vertices[k].y);
            }
            const float wy0 = std::floor(y0 - oy) - 1.0f;
            const float wy1 = std::ceil(y1 - oy);
            if (std::isfinite(wy0) && std::isfinite(wy1))
            {
                const uint32_t lo = wy0 <= static_cast<float>(ctx.scissor.y0) ? ctx.scissor.y0 : static_cast<uint32_t>(std::min(wy0, 4095.0f));
                const uint32_t hi = wy1 >= static_cast<float>(maxY) ? maxY : (wy1 < 0.0f ? 0u : static_cast<uint32_t>(wy1));
                if (lo <= hi)
                {
                    rowFirst = lo;
                    rowLast = hi;
                }
            }
        }
    }
    const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, ctx.frame.psm, 0u, rowFirst, maxX, rowLast);
    const PageSpan depth = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, ctx.zbuf.psm, 0u, rowFirst, maxX, rowLast);
    PageSpan texture{};
    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
        const uint32_t extentU = (ctx.clamp & 0x2u) != 0u ? 1024u : std::max<uint32_t>(state.textureWidth, 1u);
        const uint32_t extentV = ((ctx.clamp >> 2) & 0x2u) != 0u ? 1024u : std::max<uint32_t>(state.textureHeight, 1u);
        uint32_t u0 = 0u, v0 = 0u, u1 = extentU - 1u, v1 = extentV - 1u;
        // Texels the primitive can sample: the UV bounding box of its vertices (perspective-correct s/q, t/q is a
        // convex combination of the vertex values), with a bilinear margin. REPEAT/CLAMP only, no mipmapping.
        static const bool tightSpans = []() { const char *v = std::getenv("PS2X_GS_TIGHT_SPANS"); return !v || v[0] != '0'; }();
        const uint32_t wms = static_cast<uint32_t>(ctx.clamp & 3u), wmt = static_cast<uint32_t>((ctx.clamp >> 2) & 3u);
        const uint32_t mxl = static_cast<uint32_t>((ctx.tex1 >> 2) & 7u);
        if (tightSpans && wms <= 1u && wmt <= 1u && mxl == 0u && batch.vertexCount > 0u)
        {
            const float tw = static_cast<float>(std::max<uint32_t>(state.textureWidth, 1u));
            const float th = static_cast<float>(std::max<uint32_t>(state.textureHeight, 1u));
            float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
            bool ok = true;
            for (uint32_t k = 0; k < batch.vertexCount && ok; ++k)
            {
                const GSVertex &vx = batch.vertices[k];
                float uu, vv;
                if (state.prim.fst)
                {
                    uu = static_cast<float>(vx.u) / 16.0f;
                    vv = static_cast<float>(vx.v) / 16.0f;
                }
                else
                {
                    const float q = (batch.vertexCount == 2u && state.prim.type == GS_PRIM_SPRITE) ? batch.vertices[1].q : vx.q;
                    if (!(q > 0.0f) || !std::isfinite(q))
                    {
                        ok = false;
                        break;
                    }
                    uu = vx.s / q * tw;
                    vv = vx.t / q * th;
                }
                if (!std::isfinite(uu) || !std::isfinite(vv))
                    ok = false;
                umin = std::min(umin, uu);
                umax = std::max(umax, uu);
                vmin = std::min(vmin, vv);
                vmax = std::max(vmax, vv);
            }
            if (ok)
            {
                // Point sampling reads floor(c) for c < max; bilinear also reads the next texel and c - 0.5.
                const uint32_t mmin = static_cast<uint32_t>((ctx.tex1 >> 6) & 7u);
                const bool bil = ((ctx.tex1 >> 5) & 1u) != 0u || mmin == 1u || mmin == 4u || mmin == 5u;
                umin = std::floor(umin) - (bil ? 1.0f : 0.0f);
                vmin = std::floor(vmin) - (bil ? 1.0f : 0.0f);
                umax = std::max(umin, std::ceil(umax) - (bil ? 0.0f : 1.0f));
                vmax = std::max(vmin, std::ceil(vmax) - (bil ? 0.0f : 1.0f));
                auto axis = [](float lo, float hi, float size, uint32_t mode, uint32_t &a, uint32_t &b) {
                    if (mode == 1u) // CLAMP
                    {
                        lo = std::max(lo, 0.0f);
                        hi = std::min(hi, size - 1.0f);
                    }
                    else if (lo < 0.0f || hi > size - 1.0f) // REPEAT across the edge: whole axis
                        return;
                    if (lo > hi)
                        return;
                    a = static_cast<uint32_t>(lo);
                    b = static_cast<uint32_t>(hi);
                };
                axis(umin, umax, tw, wms, u0, u1);
                axis(vmin, vmax, th, wmt, v0, v1);
            }
        }
        texture = pageSpan(tex.tbp0, tex.tbw, tex.psm, 0u, v0, std::max(u1, extentU - 1u), v1);
    }
    // T8H/T4HL/T4HH sample only the top byte of 32-bit words, which RGB24/Z24 writes leave alone, so
    // such reads do not depend on the order of those writes.
    const bool topReader = texture.count != 0u && readsTopByteOnly(ctx.tex0.psm);
    const PageSpan frameTop = keepsTopByte(ctx.frame.psm) ? PageSpan{} : frame;
    const PageSpan depthTop = keepsTopByte(ctx.zbuf.psm) ? PageSpan{} : depth;
    auto readsChanged = [&](const PageSpan &written, const PageSpan &writtenTop)
    {
        return topReader ? spansOverlap(texture, writtenTop) : spansOverlap(texture, written);
    };

    // A pixel's colour and depth must not share memory, and the primitive must not sample anything its
    // own writes change; otherwise it is drawn alone, in order.
    if (spansOverlap(frame, depth) || (texture.count != 0u && (readsChanged(frame, frameTop) || readsChanged(depth, depthTop))))
    {
        aloneLog(spansOverlap(frame, depth) ? 1 : (readsChanged(frame, frameTop) ? 2 : 3), batch);
        // On the GPU: textures are read from a snapshot of their pages taken right before the primitive, so
        // nothing has to wait for the GPU. Colour and depth sharing memory still goes to the CPU (the order
        // between pixels would matter).
        whyCount(spansOverlap(frame, depth) ? 0 : (texture.count == 0u ? 1 : 11));
        if (m_metal && GSMetal::Enabled() && !spansOverlap(frame, depth) && texture.count != 0u)
        {
            DrawStripGroupUnlocked();
            if (!m_pending.empty())
                FlushPendingAsyncUnlocked(FlushReason::DrawAlone);
            static std::vector<GSPrimitiveBatch> one(1);
            one[0] = batch;
            if (!m_inflight.active && m_pending.empty() && m_texturePageCache.MatchesVram(m_vram) && m_metal->CanDraw(one))
            {
                static std::vector<std::array<uint32_t, 256>> clut(1);
                static std::vector<int32_t> clutIndex(1);
                clutIndex[0] = -1;
                if (state.prim.tme && (isFourBitIndexedPsm(ctx.tex0.psm) || isEightBitIndexedPsm(ctx.tex0.psm)))
                {
                    ExpandClut(state, clut[0].data());
                    clutIndex[0] = 0;
                }
                const uint32_t snapCount = std::min<uint32_t>(texture.count, 512u);
                if (m_metal->Submit(one, clut, clutIndex, true, texture.first % 512u, snapCount))
                {
                    forSpanPages(frame, [&](uint32_t pg) { m_gpuWritePages.set(pg); m_gpuRasterWritePages.set(pg); });
                    forSpanPages(depth, [&](uint32_t pg) { m_gpuWritePages.set(pg); m_gpuRasterWritePages.set(pg); });
                    forSpanPages(texture, [&](uint32_t pg) { m_gpuReadPages.set(pg); });
                    m_gpuInFlight = true;
                    m_texturePageCache.Invalidate();
                    if (gsStatsEnabled())
                        gsStats().alonePrims.fetch_add(1u, std::memory_order_relaxed);
                    whyCount(3);
                    return;
                }
            }
            whyCount(2);
        }
        FlushPendingUnlocked(FlushReason::DrawAlone);
        GSStatTimer timer(kTimeAlone);
        if (gsStatsEnabled())
            gsStats().alonePrims.fetch_add(1u, std::memory_order_relaxed);
        if (!DrawRowLocalParallelUnlocked(batch))
            DrawPrimitive(batch);
        return;
    }
    const bool selfAlias = texture.count != 0u && (spansOverlap(texture, frame) || spansOverlap(texture, depth));
    // Tracked batches log overwritten words through direct target addressing, and rely on every
    // primitive reading a texel before writing a pixel and on all of them writing the same pages.
    const bool samplesEveryPixel = state.prim.type == GS_PRIM_SPRITE || state.prim.type == GS_PRIM_TRIANGLE ||
                                   state.prim.type == GS_PRIM_TRISTRIP || state.prim.type == GS_PRIM_TRIFAN;
    const bool trackable = state.prim.tme && samplesEveryPixel && GSMem::TargetPixelOffset(ctx.frame.psm) && GSMem::TargetPixelOffset(ctx.zbuf.psm);
    if (selfAlias && !trackable)
    {
        aloneLog(4, batch);
        FlushPendingUnlocked(FlushReason::DrawAlone);
        GSStatTimer timer(kTimeAlone);
        if (gsStatsEnabled())
            gsStats().alonePrims.fetch_add(1u, std::memory_order_relaxed);
        if (!DrawRowLocalParallelUnlocked(batch))
            DrawPrimitive(batch);
        return;
    }

    // Every queued primitive must address colour and depth the same way, so a pixel's bytes stay on the
    // row range that owns the pixel.
    const uint64_t targetKey = (static_cast<uint64_t>(ctx.frame.fbp) << 0u) ^ (static_cast<uint64_t>(fbw) << 12u) ^
                               (static_cast<uint64_t>(ctx.frame.psm) << 20u) ^ (static_cast<uint64_t>(ctx.zbuf.zbp) << 28u) ^
                               (static_cast<uint64_t>(ctx.zbuf.psm) << 40u) ^ (1ull << 63u);
    const uint64_t spanKey = (static_cast<uint64_t>(frame.first) << 0u) | (static_cast<uint64_t>(frame.count) << 16u) |
                             (static_cast<uint64_t>(depth.first) << 32u) | (static_cast<uint64_t>(depth.count) << 48u);
    // A primitive with the same page spans as the one queued just before it (and no self-aliasing) gets the
    // same answers from every check below and marks nothing new: skip them.
    struct SpanSig
    {
        uint32_t v[11];
        bool operator==(const SpanSig &o) const { return std::memcmp(v, o.v, sizeof(v)) == 0; }
    };
    static SpanSig s_lastSig{};
    static uint64_t s_lastEpoch = 0, s_lastTargetKey = 0;
    const SpanSig sig{{frame.first, frame.count, depth.first, depth.count, frameTop.count, depthTop.count, texture.first,
                       texture.count, topReader ? 1u : 0u, trackable ? 1u : 0u, static_cast<uint32_t>(spanKey >> 48)}};
    const bool sameSpans = !selfAlias && !m_pending.empty() && !m_pendingTracked && s_lastEpoch == g_pageSetEpoch &&
                           s_lastTargetKey == targetKey && sig == s_lastSig;
    if (!sameSpans)
    {
        auto aliasesPending = [&]()
        {
            return selfAlias || anyPage(m_pendingWritePages, texture) || anyPage(m_pendingTexturePages, frame) ||
                   anyPage(m_pendingTexturePages, depth);
        };
        if (!m_pending.empty())
        {
            const bool readsPendingWrites = topReader ? anyPage(m_pendingTopWritePages, texture) : anyPage(m_pendingWritePages, texture);
            const bool writesPendingReads = anyPage(m_pendingFullTexturePages, frame) || anyPage(m_pendingFullTexturePages, depth) ||
                                            anyPage(m_pendingTexturePages, frameTop) || anyPage(m_pendingTexturePages, depthTop);
            const bool tracked = m_pendingTracked || aliasesPending();
            // An untracked batch that already let a palette load read VRAM cannot become tracked (see LoadClutNow).
            const bool canTrack = m_pendingTrackable && trackable && spanKey == m_pendingSpanKey &&
                                  (m_pendingTracked || m_pendingClutReadIndex == 0u);
            FlushReason reason = FlushReason::Count;
            if (targetKey != m_pendingTargetKey)
                reason = FlushReason::TargetChange;
            else if (anyPage(m_pendingDepthPages, frame) || anyPage(m_pendingFramePages, depth))
                reason = FlushReason::TargetOverlap;
            else if (readsPendingWrites)
                reason = FlushReason::ReadsPendingWrites;
            else if (writesPendingReads)
                reason = FlushReason::WritesPendingReads;
            else if (tracked && !canTrack)
                reason = FlushReason::TrackMismatch;
            if (reason != FlushReason::Count)
                FlushPendingAsyncUnlocked(reason);
        }
        if (m_pending.empty())
        {
            m_pendingSpanKey = spanKey;
            m_pendingTrackable = trackable;
        }
        m_pendingTrackable = m_pendingTrackable && trackable && spanKey == m_pendingSpanKey;
        if (!m_pendingTracked && aliasesPending())
        {
            m_pendingTracked = true;
            if (gsStatsEnabled())
            {
                GSStatCounters &stats = gsStats();
                stats.trackStart[selfAlias ? 0 : 1].fetch_add(1u, std::memory_order_relaxed);
                stats.trackSample[0] = ctx.frame.fbp;
                stats.trackSample[1] = ctx.frame.psm;
                stats.trackSample[2] = ctx.zbuf.zbp;
                stats.trackSample[3] = ctx.zbuf.psm;
                stats.trackSample[4] = ctx.tex0.tbp0;
                stats.trackSample[5] = ctx.tex0.psm;
                stats.trackSample[6] = state.prim.type;
            }
        }

        m_pendingTargetKey = targetKey;
        markPages(m_pendingWritePages, frame);
        markPages(m_pendingWritePages, depth);
        markPages(m_pendingFramePages, frame);
        markPages(m_pendingDepthPages, depth);
        markPages(m_pendingTopWritePages, frameTop);
        markPages(m_pendingTopWritePages, depthTop);
        markPages(m_pendingTexturePages, texture);
        if (!topReader)
            markPages(m_pendingFullTexturePages, texture);
        s_lastSig = sig;
        s_lastTargetKey = targetKey;
        s_lastEpoch = g_pageSetEpoch;
    }
    int32_t clutIndex = -1;
    if (state.prim.tme && (isFourBitIndexedPsm(ctx.tex0.psm) || isEightBitIndexedPsm(ctx.tex0.psm)))
    {
        const uint64_t clutKey = (static_cast<uint64_t>(ctx.tex0.cpsm) << 0u) | (static_cast<uint64_t>(ctx.tex0.csm) << 8u) |
                                 (static_cast<uint64_t>(ctx.tex0.csa) << 16u) | (static_cast<uint64_t>(ctx.tex0.psm) << 24u) |
                                 (static_cast<uint64_t>(state.texa.ta0) << 32u) | (static_cast<uint64_t>(state.texa.ta1) << 40u) |
                                 (static_cast<uint64_t>(state.texa.aem ? 1u : 0u) << 48u);
        if (m_pendingCluts.empty() || m_pendingClutGeneration != m_clutGeneration || m_pendingClutKey != clutKey)
        {
            m_pendingCluts.emplace_back();
            ExpandClut(state, m_pendingCluts.back().data());
            m_pendingClutGeneration = m_clutGeneration;
            m_pendingClutKey = clutKey;
        }
        clutIndex = static_cast<int32_t>(m_pendingCluts.size() - 1u);
    }
    m_pendingClutIndex.push_back(clutIndex);
    m_pending.push_back(batch);
    const PixelBounds bounds = primitiveBounds(batch);
    // A row of slack on each side: bands only use this to skip primitives that cannot reach them.
    m_pendingRows.push_back(bounds.empty() ? RowRange{0, -1} : RowRange{bounds.y0 - 1, bounds.y1 + 1});
    addRowWeights(m_pendingRowWeights, bounds);
    m_pendingPixels += bounds.area();
    if (m_pending.size() >= kMaxPendingPrimitives || m_pendingPixels >= kMaxPendingPixels)
        FlushPendingAsyncUnlocked(FlushReason::Full);
}

void GSCpuBackend::ClearPendingUnlocked()
{
    ++g_pageSetEpoch;
    m_pending.clear();
    m_pendingCluts.clear();
    m_pendingClutIndex.clear();
    m_pendingRows.clear();
    m_pendingClutGeneration = UINT64_MAX;
    m_pendingClutReadIndex = 0u;
    m_pendingWritePages.reset();
    m_pendingTexturePages.reset();
    m_pendingFramePages.reset();
    m_pendingDepthPages.reset();
    m_pendingFullTexturePages.reset();
    m_pendingTopWritePages.reset();
    m_pendingTracked = false;
    m_pendingTrackable = true;
    m_pendingPixels = 0u;
    m_pendingRowWeights.fill(0u);
}

void GSCpuBackend::AddRasterStats(const RasterStats &stats)
{
    GSStatCounters &s = gsStats();
    s.boxPixels.fetch_add(stats.boxPixels, std::memory_order_relaxed);
    s.insidePixels.fetch_add(stats.insidePixels, std::memory_order_relaxed);
    s.writtenPixels.fetch_add(stats.writtenPixels, std::memory_order_relaxed);
    s.texSamples.fetch_add(stats.texSamples, std::memory_order_relaxed);
    s.bigBoxPixels.fetch_add(stats.bigBoxPixels, std::memory_order_relaxed);
    s.bigInsidePixels.fetch_add(stats.bigInsidePixels, std::memory_order_relaxed);
}

namespace
{
    // Palette loads vs GPU work in flight: [0] CPU work/strips pending, [1] GPU draws to its pages,
    // [2] an upload in flight with another layout, [3] read from the uploads' CPU copy (no wait).
    std::atomic<uint64_t> g_clutWhy[4];
    // Why the GS thread waited for the GPU ([gsgpu] waits=...): FlushReason index, or Count for direct waits.
    thread_local int t_gpuWaitReason = -1;
    std::atomic<uint64_t> g_gpuWaits[16];
    struct GpuWaitReason
    {
        int saved;
        explicit GpuWaitReason(int reason) : saved(t_gpuWaitReason) { t_gpuWaitReason = reason; }
        ~GpuWaitReason() { t_gpuWaitReason = saved; }
    };
}

void GSCpuBackend::FlushPendingUnlocked(FlushReason reason)
{
    GpuWaitReason why(static_cast<int>(reason));
    FlushPendingAsyncUnlocked(reason);
    WaitInFlightUnlocked();
}

bool GSCpuBackend::CanSkipGpuWaitUnlocked(const std::bitset<512> &reads, const std::bitset<512> &writes)
{
    return m_gpuInFlight && !m_inflight.active && stripGroup().prims.empty() && (m_gpuWritePages & (reads | writes)).none() &&
           (m_gpuReadPages & writes).none();
}

bool GSCpuBackend::ClutReadableFromUploadsUnlocked(uint32_t cpsm, uint32_t cbp, uint32_t cbw, const std::bitset<512> &clutPages) const
{
    if (!m_gpuInFlight || m_inflight.active || !stripGroup().prims.empty())
    {
        g_clutWhy[0].fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    if ((clutPages & m_gpuRasterWritePages).any())
    {
        g_clutWhy[1].fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    // Every queued upload that touches the palette's pages must lay its pixels out like the palette read.
    for (const GpuUploadRec &rec : m_gpuUploads)
        if ((rec.pages & clutPages).any() && (rec.psm != cpsm || rec.dbp != cbp || std::max<uint32_t>(rec.dbw, 1u) != cbw))
        {
            g_clutWhy[2].fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
    g_clutWhy[3].fetch_add(1u, std::memory_order_relaxed);
    return true;
}

void GSCpuBackend::FlushPendingForUnlocked(FlushReason reason, const std::bitset<512> &reads, const std::bitset<512> &writes)
{
    if (!m_pending.empty())
        FlushPendingAsyncUnlocked(reason);
    if (CanSkipGpuWaitUnlocked(reads, writes))
    {
        m_metal->Kick();
        return;
    }
    GpuWaitReason why(static_cast<int>(reason));
    WaitInFlightUnlocked();
}

void GSCpuBackend::WaitInFlightUnlocked()
{
    if (m_gpuInFlight)
    {
        g_gpuWaits[t_gpuWaitReason < 0 ? 15 : t_gpuWaitReason].fetch_add(1u, std::memory_order_relaxed);
        GSStatTimer timer(kTimeUntracked);
        m_metal->Wait();
        m_gpuInFlight = false;
        m_gpuWritePages.reset();
        m_gpuReadPages.reset();
        m_gpuRasterWritePages.reset();
        m_gpuUploads.clear();
    }
    DrawStripGroupUnlocked();
    if (!m_inflight.active)
        return;
    InFlight &f = m_inflight;
    if (!f.inlineBand)
    {
        GSStatTimer timer(f.tracked ? kTimeTracked : kTimeUntracked);
        m_workers->finish();
    }
    f.active = false;
    for (uint32_t i = 0; i < f.bandStats.size(); ++i)
    {
        AddRasterStats(f.bandStats[i]);
        if (f.tracked)
            gsStats().undoEntries.fetch_add(m_undoLogs[i].size(), std::memory_order_relaxed);
    }
    if (f.tracked)
        FinishTracked();
    else
        FinishUntracked();
}

void GSCpuBackend::FlushPendingAsyncUnlocked(FlushReason reason)
{
    // Nothing queued: nothing to start, so nothing to wait for either (callers that need the GPU or a CPU
    // batch finished call WaitInFlightUnlocked themselves).
    if (m_pending.empty())
        return;
    // One batch in flight at a time: the next one may sample what this one draws. GPU batches are the
    // exception: the Metal queue runs them in order, so another GPU batch can follow without a wait.
    const bool gpuChain = m_gpuInFlight && !m_inflight.active && stripGroup().prims.empty() && !m_pendingTracked &&
                          !m_pending.empty() && m_metal->CanDraw(m_pending);
    if (!gpuChain)
    {
        GpuWaitReason why(t_gpuWaitReason >= 0 ? t_gpuWaitReason : static_cast<int>(reason));
        WaitInFlightUnlocked();
    }
    if (m_pending.empty())
        return;
    const bool statsEnabled = gsStatsEnabled();
    if (statsEnabled)
        gsStats().flushes[static_cast<size_t>(reason)].fetch_add(1u, std::memory_order_relaxed);

    bool parallel = m_pendingPixels >= kMinParallelPixels && RasterParticipants() > 1u;
    // A tracked batch too small to wake the workers is still drawn as a band, on this thread: drawn serially
    // it would get palette loads queued in between wrong (see LoadClutNow).
    bool inlineBand = false;
    uint32_t livePage = 0u;
    if (m_pendingTracked && m_texturePageCache.MatchesVram(m_vram))
    {
        // Bands read pages in place; the serial cache state is rebuilt afterwards from VRAM.
        inlineBand = !parallel;
        parallel = true;
    }
    else if (parallel && m_pendingTracked)
    {
        parallel = false;
    }
    else if (parallel && !m_texturePageCache.LivePage(livePage) && m_texturePageCache.CachedPage(livePage))
    {
        // Workers read pages in place, which matches a copied page only if VRAM still holds the same bytes.
        if (!m_texturePageCache.MatchesVram(m_vram))
            parallel = false;
        else
            m_texturePageCache.MakeLive();
    }

    whyCount(m_pendingTracked ? 8 : 9);
    if (!m_pendingTracked && TryDrawPendingOnGpuUnlocked())
    {
        g_why[9].fetch_sub(1u, std::memory_order_relaxed);
        whyCount(10);
        if (statsEnabled)
        {
            GSStatCounters &stats = gsStats();
            stats.batches[1].fetch_add(1u, std::memory_order_relaxed);
            stats.batchPrims[1].fetch_add(m_pending.size(), std::memory_order_relaxed);
            stats.batchPixels[1].fetch_add(m_pendingPixels, std::memory_order_relaxed);
        }
        ClearPendingUnlocked();
        return;
    }

    const int kind = parallel ? (m_pendingTracked ? 0 : 1) : 2;
    if (statsEnabled)
    {
        GSStatCounters &stats = gsStats();
        stats.batches[kind].fetch_add(1u, std::memory_order_relaxed);
        stats.batchPrims[kind].fetch_add(m_pending.size(), std::memory_order_relaxed);
        stats.batchPixels[kind].fetch_add(m_pendingPixels, std::memory_order_relaxed);
    }
    GSStatTimer timer(kind == 0 ? kTimeTracked : kind == 1 ? kTimeUntracked : kTimeSerialBatch);
    if (parallel)
    {
        LaunchInFlight(m_pendingTracked, inlineBand);
    }
    else
    {
        for (size_t i = 0; i < m_pending.size(); ++i)
        {
            const int32_t clutIndex = m_pendingClutIndex[i];
            DrawPrimitive(m_pending[i], clutIndex >= 0 ? m_pendingCluts[static_cast<size_t>(clutIndex)].data() : nullptr);
        }
    }
    ClearPendingUnlocked();
}

bool GSCpuBackend::TryDrawPendingOnGpuUnlocked()
{
    if (!GSMetal::Enabled() || !m_vram)
        return false;
    if (!m_metal)
    {
        static bool failed = false;
        if (failed)
            return false;
        m_metal = GSMetal::Raster::Create(m_vram, m_vramSize);
        if (!m_metal)
        {
            failed = true;
            return false;
        }
    }
    // The GPU reads texture pages in place. That is what a sequential draw reads unless the texture page
    // cache holds a copy that VRAM no longer matches; leave those batches to the CPU.
    if (!m_texturePageCache.MatchesVram(m_vram) || !m_metal->CanDraw(m_pending))
        return false;

    static const uint32_t validateEvery = GSMetal::ValidateEvery();
    static uint64_t gpuBatches = 0;
    const bool validate = validateEvery != 0u && (gpuBatches++ % validateEvery) == 0u;
    std::vector<uint8_t> before;
    if (validate)
    {
        // Earlier GPU batches may still be drawing.
        m_metal->Wait();
        before.assign(m_vram, m_vram + m_vramSize);
    }
    if (!m_metal->Submit(m_pending, m_pendingCluts, m_pendingClutIndex))
        return false;
    m_gpuInFlight = true;
    m_gpuWritePages |= m_pendingWritePages;
    m_gpuRasterWritePages |= m_pendingWritePages;
    m_gpuReadPages |= m_pendingTexturePages;
    {
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(now - last).count();
        if (secs >= 5.0)
        {
            last = now;
            const GSMetal::Raster::Stats st = m_metal->TakeStats();
            std::fprintf(stderr, "[gsgpu] %.0f uploads/s %.0f batches/s prims/s=%.0f records/s=%.0f tileRefs/s=%.0f encode=%.1f%% wait=%.1f%% gpu=%.1f%%\n",
                         st.uploads / secs, st.batches / secs, st.prims / secs, st.points / secs, st.tileRefs / secs, st.encodeNs / secs / 1e7,
                         st.waitNs / secs / 1e7, st.gpuNs / secs / 1e7);
            static const char *names[16] = {"full", "targetChange", "targetOverlap", "readsPending", "writesPending", "trackMismatch",
                                            "drawAlone", "clut", "transfer", "textureFlush", "capture", "idle", "readback", "other",
                                            "count", "direct"};
            std::string line;
            for (int i = 0; i < 16; ++i)
            {
                const uint64_t n = g_gpuWaits[i].exchange(0u, std::memory_order_relaxed);
                if (n)
                    line += std::string(" ") + names[i] + "=" + std::to_string(static_cast<unsigned long long>(n / secs));
            }
            std::string whyLine;
            for (int i = 0; i < 11; ++i)
            {
                const uint64_t n = g_why[i].exchange(0u, std::memory_order_relaxed);
                if (n)
                    whyLine += std::string(" ") + kWhyNames[i] + "=" + std::to_string(static_cast<unsigned long long>(n / secs));
            }
            std::fprintf(stderr, "[gsgpu] why/s:%s\n", whyLine.c_str());
            std::fprintf(stderr, "[gsgpu] waits/s:%s | clut overlay/s: cpu=%llu raster=%llu layout=%llu ok=%llu\n", line.c_str(),
                         (unsigned long long)(g_clutWhy[0].exchange(0) / secs), (unsigned long long)(g_clutWhy[1].exchange(0) / secs),
                         (unsigned long long)(g_clutWhy[2].exchange(0) / secs), (unsigned long long)(g_clutWhy[3].exchange(0) / secs));
        }
    }
    if (validate)
    {
        // Draw the batch again on the CPU, from the same starting VRAM, and compare.
        m_metal->Wait();
        m_gpuInFlight = false;
        std::vector<uint8_t> gpu(m_vram, m_vram + m_vramSize);
        std::memcpy(m_vram, before.data(), m_vramSize);
        for (size_t i = 0; i < m_pending.size(); ++i)
        {
            const int32_t clutIndex = m_pendingClutIndex[i];
            DrawPrimitive(m_pending[i], clutIndex >= 0 ? m_pendingCluts[static_cast<size_t>(clutIndex)].data() : nullptr);
        }
        static uint64_t batches = 0, badBatches = 0, badBytes = 0, logged = 0;
        uint64_t diff = 0;
        size_t first = SIZE_MAX;
        for (size_t i = 0; i < m_vramSize; ++i)
            if (gpu[i] != m_vram[i])
            {
                ++diff;
                if (first == SIZE_MAX)
                    first = i;
            }
        ++batches;
        if (diff)
        {
            ++badBatches;
            badBytes += diff;
            if (logged < 40)
            {
                ++logged;
                const GSPrimitiveBatch &b0 = m_pending[0];
                std::fprintf(stderr, "[gsgpu-val] batch %llu: %llu bytes differ (first 0x%zx gpu=%02x cpu=%02x) prims=%zu type=%u tme=%u fst=%u fpsm=%u zpsm=%u tpsm=%u abe=%u lin=%u\n",
                             (unsigned long long)batches, (unsigned long long)diff, first, gpu[first], m_vram[first], m_pending.size(),
                             b0.state.prim.type, b0.state.prim.tme, b0.state.prim.fst, b0.state.context.frame.psm, b0.state.context.zbuf.psm,
                             b0.state.context.tex0.psm, b0.state.prim.abe, b0.state.linearFilter ? 1u : 0u);
            }
        }
        if ((batches % 500u) == 0u)
            std::fprintf(stderr, "[gsgpu-val] %llu batches, %llu differ, %llu bytes\n", (unsigned long long)batches,
                         (unsigned long long)badBatches, (unsigned long long)badBytes);
    }
    // The page a sequential draw would have cached last is not known; start the cache afresh.
    m_texturePageCache.Invalidate();
    return true;
}

void GSCpuBackend::LaunchInFlight(bool tracked, bool inlineBand)
{
    InFlight &f = m_inflight;
    // The page cached before the batch keeps whatever a sequential draw would leave in it: a page about to
    // be drawn over is snapshotted first, exactly as PrepareTexturePageCache does for the first writer.
    uint32_t livePage = 0u;
    if (m_texturePageCache.LivePage(livePage) &&
        m_pendingWritePages.test((livePage / GSMem::TexturePageCache::kPageSize) % 512u))
        m_texturePageCache.Snapshot(m_vram);
    f.cachedBefore = UINT32_MAX;
    m_texturePageCache.CachedPage(f.cachedBefore);

    if (!inlineBand && (!m_workers || m_workers->participants() != RasterParticipants()))
        m_workers = std::make_unique<RasterWorkers>(RasterParticipants());
    const uint32_t bands = inlineBand ? 1u : m_workers->participants() * kBandsPerWorker;
    BalanceRows(m_pendingRowWeights, bands, f.bands);
    OrderBands(m_pendingRowWeights, f.bands, f.order);
    f.tracked = tracked;
    f.kept = m_pendingTexturePages & m_pendingWritePages;
    // Grown only: one-band batches alternate with full ones, and each cache holds an 8 KB page.
    if (m_bandCaches.size() < bands)
        m_bandCaches.resize(bands);
    for (uint32_t i = 0; i < bands; ++i)
        m_bandCaches[i].ResetForBand(tracked);
    if (tracked)
    {
        if (m_undoLogs.size() < bands)
            m_undoLogs.resize(bands);
        for (std::vector<UndoEntry> &log : m_undoLogs)
            log.clear();
    }
    else
    {
        f.traces.assign(bands, RasterTrace{});
    }
    f.bandStats.assign(gsStatsEnabled() ? bands : 0u, RasterStats{});
    // The batch leaves the pending state, which the caller refills while the workers draw this one.
    f.prims.swap(m_pending);
    f.cluts.swap(m_pendingCluts);
    f.clutIndex.swap(m_pendingClutIndex);
    f.primRows.swap(m_pendingRows);
    f.clutReadIndex = m_pendingClutReadIndex;
    f.next.store(0u, std::memory_order_relaxed);
    f.job = [this, bands](uint32_t)
    {
        for (uint32_t i = m_inflight.next.fetch_add(1u, std::memory_order_relaxed); i < bands;
             i = m_inflight.next.fetch_add(1u, std::memory_order_relaxed))
            RasterizeInFlightBand(m_inflight.order[i]);
    };
    f.active = true;
    f.inlineBand = inlineBand;
    if (inlineBand)
        RasterizeInFlightBand(0u);
    else
        m_workers->start(&f.job);
}

void GSCpuBackend::RasterizeInFlightBand(uint32_t index)
{
    const InFlight &f = m_inflight;
    RasterContext raster{};
    raster.rowBegin = f.bands[index].begin;
    raster.rowEnd = f.bands[index].end;
    raster.cache = &m_bandCaches[index];
    raster.batched = true;
    if (f.tracked)
    {
        raster.trackReads = true;
        raster.undo = &m_undoLogs[index];
        raster.undoPages = &f.kept;
    }
    else
    {
        raster.trace = const_cast<RasterTrace *>(&f.traces[index]);
    }
    raster.stats = f.bandStats.empty() ? nullptr : const_cast<RasterStats *>(&f.bandStats[index]);
    for (size_t i = 0; i < f.prims.size(); ++i)
    {
        // Most primitives miss a given band; skipping them here avoids each one's setup per band.
        if (f.primRows[i].end < raster.rowBegin || f.primRows[i].begin >= raster.rowEnd)
            continue;
        raster.primitive = static_cast<uint32_t>(i);
        const int32_t clutIndex = f.clutIndex[i];
        raster.clut = clutIndex >= 0 ? f.cluts[static_cast<size_t>(clutIndex)].data() : nullptr;
        DrawPrimitiveRows(f.prims[i], raster);
    }
}

void GSCpuBackend::FinishTracked()
{
    // Every primitive samples only top bytes of the pages the batch draws into with RGB24/Z24, so every
    // pixel comes out the same drawn in any order. What a serial draw also leaves behind is the texture
    // cache: it copies a drawn-over page when loading it, so the page it ends on can hold words as they
    // were mid-batch.
    const InFlight &f = m_inflight;
    const std::vector<GSMem::TexturePageCache> &caches = m_bandCaches;
    const uint32_t bands = static_cast<uint32_t>(f.bands.size());
    const std::bitset<512> &kept = f.kept;
    const uint32_t cachedBefore = f.cachedBefore;

    // The page of the last texel read in serial order is where the cache ends.
    GSMem::TexturePageCache::ReadPosition lastRead{};
    uint32_t lastPage = UINT32_MAX;
    for (uint32_t i = 0; i < bands; ++i)
    {
        if (caches[i].Track().last.after(lastRead))
        {
            lastRead = caches[i].Track().last;
            lastPage = caches[i].Track().lastPage;
        }
    }
    // A palette load from VRAM between queued primitives also read through the cache (a page the batch
    // does not write); it ran before the batch was drawn and left the cache where it ends if nothing
    // after it samples.
    GSMem::TexturePageCache::ReadPosition clutRead{};
    if (f.clutReadIndex > 0u)
        clutRead = {static_cast<uint32_t>(f.clutReadIndex), std::numeric_limits<int>::min(), std::numeric_limits<int>::min(), 0u, true};
    if (!lastRead.after(clutRead))
        return;
    if (!kept.test(lastPage / GSMem::TexturePageCache::kPageSize))
    {
        // Not drawn over: the serial cache reads it in place.
        m_texturePageCache.SetLivePage(lastPage);
        return;
    }

    // The serial cache copied lastPage when it read it right after its latest read of any other page.
    GSMem::TexturePageCache::ReadPosition switchRead{};
    bool switchInsidePixel = false;
    for (uint32_t i = 0; i < bands; ++i)
    {
        const auto &track = caches[i].Track();
        if (!track.last.valid)
            continue;
        // A band ending on another page read that page last; one ending on lastPage read others before.
        const GSMem::TexturePageCache::ReadPosition candidate = track.lastPage != lastPage ? track.last : track.other;
        if (candidate.after(switchRead))
        {
            switchRead = candidate;
            switchInsidePixel = track.lastPage == lastPage && track.switchedInsidePixel;
        }
    }
    if (clutRead.after(switchRead))
    {
        switchRead = clutRead;
        switchInsidePixel = false;
    }
    // With no switch in the batch, a cache already holding the page keeps its copy (snapshotted above if
    // it was read in place); otherwise the page was copied on the batch's first read, before any write.
    if (!switchRead.valid && cachedBefore == lastPage)
        return;

    // Take what VRAM holds now and undo, newest first, every write to the page made after the copy. Each
    // word belongs to one pixel, which one band drew in serial order.
    auto drawnBeforeCopy = [&](const UndoEntry &entry)
    {
        if (!switchRead.valid)
            return false;
        if (entry.primitive != switchRead.primitive)
            return entry.primitive < switchRead.primitive;
        if (entry.y != switchRead.y)
            return entry.y < switchRead.y;
        return switchInsidePixel ? entry.x < switchRead.x : entry.x <= switchRead.x;
    };
    m_pageRebuildScratch.resize(GSMem::TexturePageCache::kPageSize);
    std::memcpy(m_pageRebuildScratch.data(), m_vram + lastPage, GSMem::TexturePageCache::kPageSize);
    for (const std::vector<UndoEntry> &log : m_undoLogs)
        for (auto entry = log.rbegin(); entry != log.rend(); ++entry)
            if (entry->offset - lastPage < GSMem::TexturePageCache::kPageSize && !drawnBeforeCopy(*entry))
                std::memcpy(m_pageRebuildScratch.data() + (entry->offset - lastPage), &entry->old, sizeof(entry->old));
    m_texturePageCache.SetCopy(m_pageRebuildScratch.data(), lastPage);
}

void GSCpuBackend::FinishUntracked()
{
    // Sequentially, the cache would end on the page of the last texel read: the last sampled pixel in
    // primitive then raster order, which lies on exactly one band.
    const InFlight &f = m_inflight;
    const std::vector<RasterTrace> &traces = f.traces;
    int best = -1;
    for (uint32_t i = 0; i < traces.size(); ++i)
    {
        const RasterTrace &trace = traces[i];
        if (!trace.sampled)
            continue;
        if (best < 0)
        {
            best = static_cast<int>(i);
            continue;
        }
        const RasterTrace &current = traces[static_cast<size_t>(best)];
        if (trace.primitive > current.primitive ||
            (trace.primitive == current.primitive && (trace.y > current.y || (trace.y == current.y && trace.x > current.x))))
            best = static_cast<int>(i);
    }
    uint32_t lastPage = 0u;
    if (best >= 0 && traces[static_cast<size_t>(best)].primitive >= f.clutReadIndex &&
        m_bandCaches[static_cast<size_t>(best)].CachedPage(lastPage))
        m_texturePageCache.SetLivePage(lastPage);
}

// ---- GS thread -------------------------------------------------------------------------------------

namespace
{
    // Bounds the backlog: the producer waits rather than queueing several frames of geometry.
    constexpr size_t kMaxQueuedCommands = 2048u;
}

void GSCpuBackend::SetAsync(bool enabled)
{
    if (enabled == m_async)
        return;
    if (enabled)
    {
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_queueStop = false;
        }
        m_async = true;
        m_gsThread = std::thread([this]() { RunQueue(); });
        return;
    }
    WaitForQueue();
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_queueStop = true;
    }
    m_queueReady.notify_all();
    m_gsThread.join();
    m_async = false;
}

void GSCpuBackend::SetDisplayRegisters(const GSRegisters *regs)
{
    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_displayRegs = regs;
    m_lastQueuedVSync = regs ? regs->vsyncTick.load(std::memory_order_acquire) : 0u;
}

void GSCpuBackend::Enqueue(Command &&command)
{
    bool wasEmpty = false;
    {
        std::unique_lock<std::mutex> lock(m_queueMutex);
        m_queueProgress.wait(lock, [this]() { return m_queue.size() < kMaxQueuedCommands; });
        wasEmpty = m_queue.empty();
        // Nothing was queued since the vblank, so this stream position is the vblank itself.
        if (m_displayRegs)
        {
            const uint64_t tick = m_displayRegs->vsyncTick.load(std::memory_order_acquire);
            if (tick != m_lastQueuedVSync)
            {
                m_lastQueuedVSync = tick;
                Command capture{};
                capture.kind = Command::Kind::CaptureFrame;
                capture.display.pmode = m_displayRegs->pmode;
                capture.display.smode2 = m_displayRegs->smode2;
                capture.display.dispfb1 = m_displayRegs->dispfb1;
                capture.display.display1 = m_displayRegs->display1;
                capture.display.dispfb2 = m_displayRegs->dispfb2;
                capture.display.display2 = m_displayRegs->display2;
                capture.display.bgcolor = m_displayRegs->bgcolor;
                capture.display.vsyncTick = tick;
                m_queue.push_back(std::move(capture));
                ++m_queueSubmitted;
            }
        }
        m_queue.push_back(std::move(command));
        ++m_queueSubmitted;
    }
    // The GS thread only sleeps on an empty queue: waking it for every primitive cost both threads.
    if (wasEmpty)
        m_queueReady.notify_one();
}

void GSCpuBackend::WaitForQueue() const
{
    if (!m_async)
        return;
    std::unique_lock<std::mutex> lock(m_queueMutex);
    const uint64_t target = m_queueSubmitted;
    m_queueWaiters.fetch_add(1);
    m_queueProgress.wait(lock, [this, target]() { return m_queueCompleted.load() >= target; });
    m_queueWaiters.fetch_sub(1, std::memory_order_acq_rel);
}

void GSCpuBackend::RunQueue()
{
    ThreadNaming::SetCurrentThreadName("GSThread");
    for (;;)
    {
        std::deque<Command> work;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            GSStatTimer idleTimer(kTimeIdle);
            m_queueReady.wait(lock, [this]() { return m_queueStop || !m_queue.empty(); });
            if (m_queue.empty())
                return;
            work.swap(m_queue);
        }
        m_queueProgress.notify_all();
        for (Command &command : work)
        {
            try
            {
                Execute(command);
            }
            catch (const std::exception &error)
            {
                // Nothing on this thread may unwind past the queue, or readers would wait forever.
                std::cerr << "[GS] command " << static_cast<int>(command.kind) << " failed on the GS thread: " << error.what() << std::endl;
            }
            // Readers wait on completed commands, so batches still queued would hold them up needlessly.
            m_queueCompleted.fetch_add(1u);
            if (m_queueWaiters.load() != 0)
            {
                { std::lock_guard<std::mutex> lock(m_queueMutex); }
                m_queueProgress.notify_all();
            }
        }
        bool idle = false;
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            idle = m_queue.empty();
        }
        m_queueProgress.notify_all();
        // Nothing else to do: rasterize what is batched now instead of when someone next reads.
        if (idle)
            FlushNow();
        if (gsStatsEnabled())
            printGsStatsIfDue();
    }
}

void GSCpuBackend::Execute(Command &command)
{
    uint32_t category = kTimeOther;
    switch (command.kind)
    {
    case Command::Kind::Submit:
        category = kTimeSubmitOther;
        break;
    case Command::Kind::LoadClut:
        category = kTimeClut;
        break;
    case Command::Kind::BeginTransfer:
        category = kTimeTransfer;
        break;
    case Command::Kind::UploadImage:
        category = kTimeUpload;
        break;
    case Command::Kind::CaptureFrame:
        category = kTimeCapture;
        break;
    case Command::Kind::ClearFramebuffer:
        category = kTimeClear;
        break;
    default:
        break;
    }
    GSStatTimer timer(category);
    switch (command.kind)
    {
    case Command::Kind::Submit:
        SubmitNow(command.batch);
        break;
    case Command::Kind::LoadClut:
        LoadClutNow(command.tex0, command.texclut);
        break;
    case Command::Kind::BeginTransfer:
        BeginTransferNow(command.transfer);
        break;
    case Command::Kind::UploadImage:
        UploadImageNow(command.data.data(), static_cast<uint32_t>(command.data.size()));
        break;
    case Command::Kind::TextureFlush:
        TextureFlushNow();
        break;
    case Command::Kind::ClearFramebuffer:
        (void)ClearFramebufferNow(command.context, command.args[0]);
        break;
    case Command::Kind::WriteVram:
        WriteVramNow(command.args[0], command.args[1], command.args[2], command.args[3], command.args[4], command.args[5]);
        break;
    case Command::Kind::CaptureFrame:
        CaptureFrameNow(command.display);
        break;
    }
}

void GSCpuBackend::Initialize(uint8_t *vram, uint32_t vramSize)
{
    WaitForQueue();
    InitializeNow(vram, vramSize);
}

void GSCpuBackend::Reset()
{
    WaitForQueue();
    ResetNow();
}

void GSCpuBackend::Submit(const GSPrimitiveBatch &batch)
{
    if (!m_async)
    {
        SubmitNow(batch);
        return;
    }
    if (batch.vertexCount == 0u)
        return;
    Command command;
    command.kind = Command::Kind::Submit;
    command.batch = batch;
    Enqueue(std::move(command));
}

void GSCpuBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    if (!m_async)
    {
        LoadClutNow(tex0, texclut);
        return;
    }
    Command command;
    command.kind = Command::Kind::LoadClut;
    command.tex0 = tex0;
    command.texclut = texclut;
    Enqueue(std::move(command));
}

void GSCpuBackend::BeginTransfer(const GSTransferCommand &transfer)
{
    if (!m_async)
    {
        BeginTransferNow(transfer);
        return;
    }
    Command command;
    command.kind = Command::Kind::BeginTransfer;
    command.transfer = transfer;
    Enqueue(std::move(command));
}

void GSCpuBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)
{
    if (!m_async)
    {
        UploadImageNow(data, sizeBytes);
        return;
    }
    if (!data || sizeBytes == 0u)
        return;
    Command command;
    command.kind = Command::Kind::UploadImage;
    command.data.assign(data, data + sizeBytes);
    Enqueue(std::move(command));
}

void GSCpuBackend::Flush()
{
    // Queued commands are already on their way and the GS thread rasterizes batches when it runs dry;
    // waiting is left to Sync and to the readers.
    if (!m_async)
        FlushNow();
}

void GSCpuBackend::TextureFlush()
{
    if (!m_async)
    {
        TextureFlushNow();
        return;
    }
    Command command;
    command.kind = Command::Kind::TextureFlush;
    Enqueue(std::move(command));
}

void GSCpuBackend::Sync(GSSyncReason reason)
{
    // Presentation shows whatever has been drawn; holding the host thread until the guest's backlog
    // drains would only stall the window.
    if (m_async && reason == GSSyncReason::Presentation)
        return;
    WaitForQueue();
    SyncNow(reason);
}

bool GSCpuBackend::ClearFramebuffer(const GSContext &context, uint32_t rgba)
{
    if (!m_async)
        return ClearFramebufferNow(context, rgba);
    // The result depends only on the target format, so the clear itself can run later.
    const uint8_t psm = context.frame.psm;
    const bool clears = m_vram && context.frame.fbw != 0u &&
                        (psm == GS_PSM_CT32 || psm == GS_PSM_CT24 || psm == GS_PSM_CT16 || psm == GS_PSM_CT16S);
    Command command;
    command.kind = Command::Kind::ClearFramebuffer;
    command.context = context;
    command.args[0] = rgba;
    Enqueue(std::move(command));
    return clears;
}

uint32_t GSCpuBackend::ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    WaitForQueue();
    return ConsumeLocalToHostBytesNow(dst, maxBytes);
}

uint32_t GSCpuBackend::ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    WaitForQueue();
    return ReadVramNow(psm, base, bw, x, y);
}

void GSCpuBackend::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    if (!m_async)
    {
        WriteVramNow(psm, base, bw, x, y, value);
        return;
    }
    Command command;
    command.kind = Command::Kind::WriteVram;
    command.args[0] = psm;
    command.args[1] = base;
    command.args[2] = bw;
    command.args[3] = x;
    command.args[4] = y;
    command.args[5] = value;
    Enqueue(std::move(command));
}

void GSCpuBackend::SnapshotVram(std::vector<uint8_t> &out) const
{
    WaitForQueue();
    SnapshotVramNow(out);
}

GSTransferSnapshot GSCpuBackend::GetTransferSnapshot() const
{
    WaitForQueue();
    return GetTransferSnapshotNow();
}

void GSCpuBackend::InitializeNow(uint8_t *vram, uint32_t vramSize)
{
    if (vram && vramSize < GSMem::MEMORY_SIZE)
        throw std::invalid_argument("GS CPU backend requires at least 4 MiB of VRAM");

    std::lock_guard<std::mutex> lock(m_mutex);
    // A new VRAM binding makes queued primitives meaningless; nothing may still refer to the old memory.
    WaitInFlightUnlocked();
    ClearPendingUnlocked();
    m_vram = vram;
    m_vramSize = vramSize;
    ResetUnlocked();
}

void GSCpuBackend::ResetNow()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Other);
    ResetUnlocked();
}

void GSCpuBackend::ResetUnlocked()
{
    m_clut.fill(0u);
    m_clutCbp.fill(0u);
    m_clutGeneration = nextClutGeneration();
    m_texturePageCache.Invalidate();
    m_transfer = {};
    m_transfer.direction = 3u;
    m_transferState = {};
    m_transferState.direction = 3u;
    m_localToHostBuffer.clear();
    m_localToHostReadPos = 0u;
    m_uploadCarryBytes = 0u;
}

// Set by the display path (PS2X_RED_FDUMP): dump every primitive for this many more displayed frames.
std::atomic<int> g_ps2xFdumpFrames{0};

void GSCpuBackend::SubmitNow(const GSPrimitiveBatch &batch)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_vram || batch.vertexCount == 0u)
        return;
    {
        {
            // PS2X_FRAME_DUMP_AT=<s>: every primitive submitted during PS2X_FRAME_DUMP_LEN s (default 0.12) from then.
            static const double dumpAt = []() { const char *v = std::getenv("PS2X_FRAME_DUMP_AT"); return v ? std::atof(v) : -1.0; }();
            static const double dumpLen = []() { const char *v = std::getenv("PS2X_FRAME_DUMP_LEN"); return v ? std::atof(v) : 0.12; }();
            static const auto t0 = std::chrono::steady_clock::now();
            {
                // First font glyphs (4-bit textures in a 24-bit buffer's top byte): how their colour arrives.
                static uint32_t glyphs = 0;
                const uint8_t gp = batch.state.context.tex0.psm;
                static const bool glyphLog = std::getenv("PS2X_GLYPH_LOG") != nullptr;
                if (glyphLog && batch.state.prim.tme && (gp == 0x24u || gp == 0x2Cu) && glyphs < 40u)
                {
                    ++glyphs;
                    const GSVertex &v = batch.vertices[batch.vertexCount ? batch.vertexCount - 1u : 0u];
                    std::fprintf(stderr, "[glyph] t=%.2f type=%d tbp=%u psm=%x cbp=%u cpsm=%x csa=%u tcc=%u tfx=%u abe=%d al=%llx c=%02x%02x%02x%02x\n",
                                 std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), static_cast<int>(batch.state.prim.type),
                                 batch.state.context.tex0.tbp0, gp, batch.state.context.tex0.cbp, batch.state.context.tex0.cpsm, batch.state.context.tex0.csa,
                                 batch.state.context.tex0.tcc, batch.state.context.tex0.tfx, batch.state.prim.abe,
                                 static_cast<unsigned long long>(batch.state.context.alpha), v.r, v.g, v.b, v.a);
                }
            }
            const bool forcedDump = g_ps2xFdumpFrames.load(std::memory_order_relaxed) > 0;
            if (dumpAt >= 0.0 || forcedDump)
            {
                const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                if (forcedDump || (t >= dumpAt && t < dumpAt + dumpLen))
                {
                    const GSDrawState &d = batch.state;
                    const float ox = static_cast<float>(d.context.xyoffset.ofx >> 4), oy = static_cast<float>(d.context.xyoffset.ofy >> 4);
                    std::fprintf(stderr, "[fdump] %.4f t%d fbp=%u fpsm=%x msk=%x tme=%d tbp=%u tbw=%u tpsm=%x %ux%u cbp=%u cpsm=%x csa=%u tcc=%u tfx=%u abe=%d al=%llx te=%llx fst=%d clamp=%llx tex1=%llx",
                                 t, static_cast<int>(d.prim.type), d.context.frame.fbp, d.context.frame.psm, d.context.frame.fbmsk, d.prim.tme,
                                 d.context.tex0.tbp0, d.context.tex0.tbw, d.context.tex0.psm, 1u << d.context.tex0.tw, 1u << d.context.tex0.th,
                                 d.context.tex0.cbp, d.context.tex0.cpsm, d.context.tex0.csa, d.context.tex0.tcc, d.context.tex0.tfx, d.prim.abe,
                                 static_cast<unsigned long long>(d.context.alpha), static_cast<unsigned long long>(d.context.test), d.prim.fst,
                                 static_cast<unsigned long long>(d.context.clamp), static_cast<unsigned long long>(d.context.tex1));
                    for (uint8_t i = 0; i < batch.vertexCount && i < 3; ++i)
                    {
                        const GSVertex &v = batch.vertices[i];
                        std::fprintf(stderr, " v(%.1f,%.1f z=%.0f uv=%.1f,%.1f st=%.4g,%.4g,%.4g c=%02x%02x%02x%02x)", v.x - ox, v.y - oy, v.z,
                                     v.u / 16.0f, v.v / 16.0f, v.s, v.t, v.q, v.r, v.g, v.b, v.a);
                    }
                    std::fprintf(stderr, "\n");
                }
            }
        }
        static const bool spriteHist = std::getenv("PS2X_SPRITE_HIST") != nullptr;
        static const double histStart = []() { const char *v = std::getenv("PS2X_SPRITE_HIST_START"); return v ? std::atof(v) : 0.0; }();
        static const auto histT0 = std::chrono::steady_clock::now();
        static const bool histAll = std::getenv("PS2X_PRIM_HIST_ALL") != nullptr;
        if (spriteHist && (histAll || batch.state.prim.type == GS_PRIM_SPRITE) &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - histT0).count() >= histStart)
        {
            const GSDrawState &d = batch.state;
            static std::map<std::string, uint64_t> hist;
            char key[256];
            const float ox = static_cast<float>(d.context.xyoffset.ofx >> 4), oy = static_cast<float>(d.context.xyoffset.ofy >> 4);
            const int bx = static_cast<int>(batch.vertices[0].x - ox) / 64, by = static_cast<int>(batch.vertices[0].y - oy) / 64;
            std::snprintf(key, sizeof(key), "type=%d fbp=%u tme=%d tbp=%u tbw=%u tpsm=0x%x %ux%u cbp=%u cpsm=%u csa=%u tcc=%u tfx=%u abe=%d alpha=%llx test=%llx fst=%d cell=%d,%d rgba=%02x%02x%02x%02x",
                          static_cast<int>(d.prim.type), d.context.frame.fbp, d.prim.tme, d.context.tex0.tbp0, d.context.tex0.tbw, d.context.tex0.psm,
                          1u << d.context.tex0.tw, 1u << d.context.tex0.th, d.context.tex0.cbp, d.context.tex0.cpsm, d.context.tex0.csa,
                          d.context.tex0.tcc, d.context.tex0.tfx, d.prim.abe, static_cast<unsigned long long>(d.context.alpha),
                          static_cast<unsigned long long>(d.context.test), d.prim.fst, bx, by,
                          batch.vertices[1].r, batch.vertices[1].g, batch.vertices[1].b, batch.vertices[1].a);
            ++hist[key];
            static auto last = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(now - last).count() >= 15.0)
            {
                last = now;
                std::vector<std::pair<std::string, uint64_t>> rows(hist.begin(), hist.end());
                std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
                std::fprintf(stderr, "[sprites] --- %zu kinds\n", rows.size());
                for (size_t k = 0; k < rows.size() && k < 40; ++k)
                    std::fprintf(stderr, "[sprites] n=%llu %s\n", static_cast<unsigned long long>(rows[k].second), rows[k].first.c_str());
                hist.clear();
            }
        }
        static const bool primLog = std::getenv("PS2X_PRIM_LOG") != nullptr;
        if (primLog)
        {
            static uint64_t s_seen = 0u;
            static uint32_t s_logged = 0u;
            // log a burst of 24 primitives out of every 4000 so each phase of a frame is sampled over the run
            const uint64_t n = s_seen++;
            if ((n % 4000u) < 24u && s_logged < 400u)
            {
                ++s_logged;
                const GSDrawState &d = batch.state;
                std::fprintf(stderr,
                             "[prim] #%llu type=%d vtx=%u tme=%d abe=%d fst=%d ctxt=%d frame(fbp=%u fbw=%u psm=%u msk=%x) "
                             "tex(tbp=%u tbw=%u psm=%u %ux%u tcc=%u tfx=%u) alpha=%llx test=%llx scis=[%u,%u..%u,%u]",
                             static_cast<unsigned long long>(n), static_cast<int>(d.prim.type), batch.vertexCount, d.prim.tme,
                             d.prim.abe, d.prim.fst, d.prim.ctxt, d.context.frame.fbp, d.context.frame.fbw, d.context.frame.psm,
                             d.context.frame.fbmsk, d.context.tex0.tbp0, d.context.tex0.tbw, d.context.tex0.psm,
                             1u << d.context.tex0.tw, 1u << d.context.tex0.th, d.context.tex0.tcc, d.context.tex0.tfx,
                             static_cast<unsigned long long>(d.context.alpha), static_cast<unsigned long long>(d.context.test),
                             d.context.scissor.x0, d.context.scissor.y0, d.context.scissor.x1, d.context.scissor.y1);
                for (uint8_t i = 0; i < batch.vertexCount && i < 3; ++i)
                {
                    const GSVertex &v = batch.vertices[i];
                    std::fprintf(stderr, " v%u(%.1f,%.1f uv=%u,%u rgba=%02x%02x%02x%02x)", i, v.x, v.y, v.u, v.v, v.r, v.g, v.b, v.a);
                }
                std::fprintf(stderr, "\n");
            }
        }
    }
    {
        const GSDrawState &d = batch.state;
        const GSVertex &e0 = batch.vertices[0];
        const GSVertex &e1 = batch.vertices[batch.vertexCount > 1u ? 1u : 0u];
        const int eox = d.context.xyoffset.ofx >> 4, eoy = d.context.xyoffset.ofy >> 4;
        evLog("P t=%d tme=%d abe=%d fst=%d frame=%u/%u/%u fbm=%x tex=%u/%u/%u %ux%u tcc=%u tfx=%u cbp=%u cpsm=%u a=%llx test=%llx "
              "clamp=%llx tex1=%llx xy=(%.0f,%.0f)-(%.0f,%.0f) uv=(%u,%u)-(%u,%u) st=(%.3f,%.3f)-(%.3f,%.3f) rgba=%02x%02x%02x%02x",
              static_cast<int>(d.prim.type), d.prim.tme, d.prim.abe, d.prim.fst, d.context.frame.fbp, d.context.frame.fbw,
              d.context.frame.psm, d.context.frame.fbmsk, d.context.tex0.tbp0, d.context.tex0.tbw, d.context.tex0.psm,
              1u << d.context.tex0.tw, 1u << d.context.tex0.th, d.context.tex0.tcc, d.context.tex0.tfx, d.context.tex0.cbp,
              d.context.tex0.cpsm, static_cast<unsigned long long>(d.context.alpha), static_cast<unsigned long long>(d.context.test),
              static_cast<unsigned long long>(d.context.clamp), static_cast<unsigned long long>(d.context.tex1),
              e0.x - eox, e0.y - eoy, e1.x - eox, e1.y - eoy, e0.u >> 4, e0.v >> 4, e1.u >> 4, e1.v >> 4,
              e0.s / e0.q, e0.t / e0.q, e1.s / e1.q, e1.t / e1.q, e0.r, e0.g, e0.b, e0.a);
    }
    if (gsStatsEnabled())
    {
        gsStats().prims[batch.state.prim.type & 7u].fetch_add(1u, std::memory_order_relaxed);
        if (batch.state.prim.tme)
            gsStats().texturedPrims.fetch_add(1u, std::memory_order_relaxed);
    }
    if (RasterParticipants() > 1u)
        QueuePrimitive(batch);
    else
        DrawPrimitive(batch);
    {
        static const bool probe = std::getenv("PS2X_DRAW_PROBE") != nullptr;
        if (probe && RasterParticipants() == 1u && batch.state.prim.tme && batch.state.context.tex0.tbp0 == 0u &&
            batch.state.context.frame.fbp == 112u && batch.state.prim.type == GS_PRIM_TRISTRIP)
        {
            static uint32_t s_n = 0u, s_logged = 0u;
            const uint32_t n = s_n++;
            if ((n % 112u) == 111u && ((n / 112u) % 60u) == 59u && s_logged < 64u)
            {
                ++s_logged;
                auto sample = [&](uint32_t fbp, uint32_t psm, const char *tag)
                {
                    GSFrameReg fr{};
                    fr.fbp = fbp;
                    fr.fbw = 8;
                    fr.psm = static_cast<uint8_t>(psm);
                    std::vector<uint8_t> raw;
                    if (!CopyFrameToHostRgba(fr, 512u, 448u, raw, false, true, true, 0u, 0u))
                    {
                        std::fprintf(stderr, "[probe] %s copy failed\n", tag);
                        return;
                    }
                    uint64_t sum = 0u;
                    uint32_t nonblack = 0u;
                    for (uint32_t y = 0; y < 448u; y += 8u)
                        for (uint32_t x = 0; x < 512u; x += 8u)
                        {
                            const uint8_t *px = raw.data() + (static_cast<size_t>(y) * kHostFrameWidth + x) * 4u;
                            sum += px[0] + px[1] + px[2];
                            nonblack += (px[0] | px[1] | px[2]) != 0u;
                        }
                    std::fprintf(stderr, "[probe] n=%u %s fbp=%u psm=%u meanRGBsum=%.1f nonblack=%u/3584\n", n, tag, fbp, psm,
                                 static_cast<double>(sum) / 3584.0, nonblack);
                };
                {
                    const auto &c = batch.state.context;
                    const int ofx = c.xyoffset.ofx >> 4, ofy = c.xyoffset.ofy >> 4;
                    const GSVertex &v0 = batch.vertices[0], &v1 = batch.vertices[1], &v2 = batch.vertices[2];
                    const float cx = (v0.x + v1.x + v2.x) / 3.0f - static_cast<float>(ofx);
                    const float cy = (v0.y + v1.y + v2.y) / 3.0f - static_cast<float>(ofy);
                    const uint32_t bBase = GSInternal::framePageBaseToBlock(c.frame.fbp);
                    const uint32_t bPix = ReadVramUnlocked(c.frame.psm, bBase, c.frame.fbw, static_cast<uint32_t>(std::max(0.0f, cx)),
                                                           static_cast<uint32_t>(std::max(0.0f, cy)));
                    const uint32_t aPix = ReadVramUnlocked(0u, 0u, 8u, static_cast<uint32_t>(std::max(0.0f, cx)),
                                                           static_cast<uint32_t>(std::max(0.0f, cy)));
                    std::fprintf(stderr,
                                 "[probe] lastprim ofx=%d ofy=%d v0=(%.1f,%.1f) v1=(%.1f,%.1f) v2=(%.1f,%.1f) center=(%.1f,%.1f) "
                                 "B[center]=%08x A[center]=%08x scis=(%u,%u,%u,%u) test=%llx fbmsk=%x tex=%u/%u/%u tw=%u th=%u "
                                 "fst=%d tfx=%d tcc=%d zbuf=%u/%u/%d\n",
                                 ofx, ofy, v0.x, v0.y, v1.x, v1.y, v2.x, v2.y, cx, cy, bPix, aPix, c.scissor.x0, c.scissor.y0,
                                 c.scissor.x1, c.scissor.y1, static_cast<unsigned long long>(c.test), c.frame.fbmsk, c.tex0.tbp0,
                                 c.tex0.tbw, c.tex0.psm, c.tex0.tw, c.tex0.th, batch.state.prim.fst, c.tex0.tfx, c.tex0.tcc,
                                 c.zbuf.zbp, c.zbuf.psm, c.zbuf.zmask ? 1 : 0);
                }
                sample(0u, 0u, "A(tex)");
                sample(112u, 0u, "B(frame as CT32)");
                sample(112u, 1u, "B(frame as CT24)");
            }
        }
    }
}

void GSCpuBackend::LoadClutNow(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint32_t sourceWidth = tex0.csm == 0u ? 1u : std::max<uint32_t>(texclut.cbw, 1u);
    const uint32_t maxX = tex0.csm == 0u ? 15u : (static_cast<uint32_t>(texclut.cou) << 4u) + 255u;
    const uint32_t maxY = tex0.csm == 0u ? 15u : texclut.cov;
    const PageSpan clutSpan = pageSpan(tex0.cbp, sourceWidth, tex0.cpsm, 0u, 0u, maxX, maxY);
    const std::bitset<512> clutPages = spanMask(clutSpan);
    // Loads that will not read anything (the same checks as the switch below) need no waiting.
    if (!m_vram || (!isFourBitIndexedPsm(tex0.psm) && !isEightBitIndexedPsm(tex0.psm)) || tex0.cld == 0u || tex0.cld >= 6u ||
        (tex0.cld == 4u && m_clutCbp[0] == tex0.cbp) || (tex0.cld == 5u && m_clutCbp[1] == tex0.cbp))
        return;
    // Queued copy strips go to the GPU now, in order, instead of forcing a wait below.
    if (m_metal && !stripGroup().prims.empty())
        DrawStripGroupUnlocked();
    // The load reads VRAM through the texture cache, which a CPU batch in flight still draws and settles.
    // GPU batches in flight only matter when they draw the palette's pages.
    bool overlay = false;
    if (!CanSkipGpuWaitUnlocked(clutPages, {}))
    {
        overlay = ClutReadableFromUploadsUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, clutPages);
        if (!overlay)
            WaitInFlightUnlocked();
    }
    if (!m_pending.empty())
    {
        // Queued primitives captured their palettes, so the load can run now unless it reads memory they
        // will draw, or a stale cached page would make it read differently than after drawing them.
        if (anyPage(m_pendingWritePages, clutSpan) || !m_texturePageCache.MatchesVram(m_vram))
        {
            if (overlay)
            {
                FlushPendingAsyncUnlocked(FlushReason::Clut);
                if (!ClutReadableFromUploadsUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, clutPages))
                {
                    overlay = false;
                    WaitInFlightUnlocked();
                }
            }
            else
                FlushPendingForUnlocked(FlushReason::Clut, clutPages, {});
        }
    }
    struct OverlayScope
    {
        bool &flag;
        OverlayScope(bool &f, bool on) : flag(f) { flag = on; }
        ~OverlayScope() { flag = false; }
    } overlayScope(m_clutOverlay, overlay && m_gpuInFlight);
    if (!m_vram || (!isFourBitIndexedPsm(tex0.psm) && !isEightBitIndexedPsm(tex0.psm)))
        return;

    switch (tex0.cld)
    {
    case 0u:
    case 6u:
    case 7u:
        return;
    case 1u:
        break;
    case 2u:
        m_clutCbp[0] = tex0.cbp;
        break;
    case 3u:
        m_clutCbp[1] = tex0.cbp;
        break;
    case 4u:
        if (m_clutCbp[0] == tex0.cbp)
            return;
        m_clutCbp[0] = tex0.cbp;
        break;
    case 5u:
        if (m_clutCbp[1] == tex0.cbp)
            return;
        m_clutCbp[1] = tex0.cbp;
        break;
    default:
        return;
    }

    // LoadClutUnlocked reads VRAM (moving the texture page cache) only for 16- and 32-bit palettes. A tracked
    // batch accounts for that read when it is drawn by bands (in parallel, or as one band on this thread when
    // small), which it will be while the cache stays a faithful copy; otherwise it is drawn before the load.
    // Drawing small tracked batches before every load ended them after about 4 primitives in 3D scenes.
    const bool readsVram = tex0.cpsm == GS_PSM_CT16 || tex0.cpsm == GS_PSM_CT16S || tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24;
    if (readsVram && m_pendingTracked && !m_texturePageCache.MatchesVram(m_vram))
        FlushPendingForUnlocked(FlushReason::Clut, clutPages, {});
    LoadClutUnlocked(tex0, texclut);
    if (readsVram)
        m_pendingClutReadIndex = m_pending.size();
}

void GSCpuBackend::LoadClutUnlocked(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    const bool fourBit = isFourBitIndexedPsm(tex0.psm);
    const bool sixteenBit = tex0.cpsm == GS_PSM_CT16 || tex0.cpsm == GS_PSM_CT16S;
    const bool thirtyTwoBit = tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24;
    if (!sixteenBit && !thirtyTwoBit)
        return;

    m_clutGeneration = nextClutGeneration();
    const uint32_t entryCount = fourBit ? 16u : 256u;
    const uint32_t csaMask = sixteenBit ? 0x1Fu : 0x0Fu;
    const uint32_t destinationBase = (static_cast<uint32_t>(tex0.csa) & csaMask) << 4u;

    const bool loadCsm1Suffix = tex0.csm == 0u && thirtyTwoBit && !fourBit;
    const uint32_t firstEntry = loadCsm1Suffix ? destinationBase : 0u;

    for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
    {
        uint32_t sourceX = 0u;
        uint32_t sourceY = 0u;
        uint32_t sourceWidth = 1u;

        if (tex0.csm == 0u)
        {
            const uint32_t sourceIndex = swizzleClutIndexCSM1(entry);
            sourceX = sourceIndex & 0x0Fu;
            sourceY = sourceIndex >> 4u;
        }
        else
        {
            sourceWidth = texclut.cbw != 0u ? static_cast<uint32_t>(texclut.cbw) : 1u;
            sourceX = (static_cast<uint32_t>(texclut.cou) << 4u) + entry;
            sourceY = static_cast<uint32_t>(texclut.cov);
        }

        const uint32_t raw = ReadTextureVramUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, sourceX, sourceY); 
        const uint32_t destination = (loadCsm1Suffix ? entry : destinationBase + entry) & (sixteenBit ? 0x1FFu : 0x0FFu);
        if (sixteenBit)
        {
            m_clut[destination] = static_cast<uint16_t>(raw);
        }
        else
        {
            m_clut[destination] = static_cast<uint16_t>(raw & 0xFFFFu);
            m_clut[destination + 256u] = static_cast<uint16_t>(raw >> 16u);
        }
    }
}

void GSCpuBackend::FlushNow()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // Starts what is batched; readers wait for it themselves.
    FlushPendingForUnlocked(FlushReason::Idle, {}, {});
}

void GSCpuBackend::TextureFlushNow()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    // Nothing here reads or writes VRAM: GPU batches may keep drawing. With the GPU rasterizer the queued
    // primitives stay queued too: every VRAM write that could change what they sample (uploads, local
    // copies, other draws) already flushes them first, so a bigger batch draws the same pixels.
    if (!(GSMetal::Enabled() && m_metal && !m_pendingTracked))
        FlushPendingForUnlocked(FlushReason::TextureFlush, {}, {});
    m_texturePageCache.Invalidate();
}

void GSCpuBackend::SyncNow(GSSyncReason)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    FlushPendingUnlocked(FlushReason::Readback);
}

uint32_t GSCpuBackend::ReadVramNow(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Readback);
    return ReadVramUnlocked(psm, base, bw, x, y);
}

uint32_t GSCpuBackend::ReadVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    if (!m_vram)
        return 0u;
    return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);
}

uint32_t GSCpuBackend::ReadTextureVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y)
{
    if (m_clutOverlay)
    {
        // Palette words written by uploads still queued on the GPU come from their CPU copy (newest first);
        // the rest of those pages is not written by anything in flight, so VRAM holds it.
        for (auto it = m_gpuUploads.rbegin(); it != m_gpuUploads.rend(); ++it)
        {
            if (it->psm != psm || it->dbp != base || std::max<uint32_t>(it->dbw, 1u) != bw || x < it->dsax || y < it->dsay)
                continue;
            const uint32_t col = x - it->dsax;
            if (col >= it->rrw)
                continue;
            const uint64_t index = static_cast<uint64_t>(y - it->dsay) * it->rrw + col;
            if (index < it->start || index - it->start >= it->values.size())
                continue;
            const uint32_t v = it->values[static_cast<size_t>(index - it->start)];
            return (psm == GS_PSM_CT24 || psm == GS_PSM_Z24) ? (v & 0x00FFFFFFu)
                   : (psm == GS_PSM_CT16 || psm == GS_PSM_CT16S || psm == GS_PSM_Z16 || psm == GS_PSM_Z16S) ? (v & 0xFFFFu) : v;
        }
        // Not through the texture page cache: GPU uploads in flight write other words of these pages.
        return ReadVramUnlocked(psm, base, bw, x, y);
    }
    if (!m_vram)
        return 0u;

    return GSMem::ReadTexture(m_texturePageCache, m_vram, psm, base, bw, x, y);
}

void GSCpuBackend::WriteVramNow(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Readback);
    WriteVramUnlocked(psm, base, bw, x, y, value);
}

void GSCpuBackend::WriteVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    if (!m_vram)
        return;
    uint32_t livePage = 0u;
    if (m_texturePageCache.LivePage(livePage) &&
        spanHasPage(pageSpan(base, bw, psm, x, y, x, y), livePage / GSMem::TexturePageCache::kPageSize))
        m_texturePageCache.Snapshot(m_vram);
    m_writeVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y, value);
}

void GSCpuBackend::SnapshotVramNow(std::vector<uint8_t> &out) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Readback);
    if (!m_vram || m_vramSize == 0u)
    {
        out.clear();
        return;
    }
    out.resize(m_vramSize);
    std::memcpy(out.data(), m_vram, m_vramSize);
}

void GSCpuBackend::CaptureFrameNow(const GSPresentationRequest &display)
{
    bool published = false;
    GSPresentationRequest publishedDisplay{};
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_vram || m_vramSize == 0u)
            return;
        bool queued = false;
        static const bool asyncCapture = []() { const char *v = std::getenv("PS2X_GPU_ASYNC_CAPTURE"); return !v || v[0] != '0'; }();
        if (m_metal && asyncCapture)
        {
            // Everything drawn so far goes to the GPU, then a GPU copy of VRAM behind it: the GS thread does
            // not wait for the GPU at every vblank. The frame is presented once that copy is done.
            DrawStripGroupUnlocked();
            if (!m_pending.empty())
                FlushPendingAsyncUnlocked(FlushReason::Capture);
            if (!m_gpuInFlight)
                whyCount(5);
            else if (m_inflight.active || !stripGroup().prims.empty() || !m_pending.empty())
                whyCount(6);
            else if (!m_metal->QueueCapture(display.vsyncTick))
                whyCount(7);
            else
            {
                whyCount(4);
                queued = true;
                m_gpuCaptureDisplays[display.vsyncTick % 8u] = display;
                // The copy reads every page: CPU writes must wait for it.
                m_gpuReadPages.set();
            }
        }
        // Finished GPU captures free their slots here, whichever way this vblank is captured.
        {
            uint64_t tag = 0;
            if (m_metal && m_metal->TakeCapture(m_captureScratch, tag) && tag >= m_lastPublishedCaptureTick)
            {
                published = true;
                publishedDisplay = m_gpuCaptureDisplays[tag % 8u];
                m_lastPublishedCaptureTick = tag;
            }
        }
        if (!queued)
        {
            FlushPendingUnlocked(FlushReason::Capture);
            m_captureScratch.resize(m_vramSize);
            std::memcpy(m_captureScratch.data(), m_vram, m_vramSize);
            if (display.vsyncTick >= m_lastPublishedCaptureTick)
            {
                published = true;
                publishedDisplay = display;
                m_lastPublishedCaptureTick = display.vsyncTick;
            }
        }
    }
    if (!published)
        return;
    std::lock_guard<std::mutex> lock(m_captureMutex);
    m_capturedVram.swap(m_captureScratch);
    m_capturedDisplay = publishedDisplay;
}

GSTransferSnapshot GSCpuBackend::GetTransferSnapshotNow() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    GSTransferSnapshot result = m_transferState;
    result.localToHostPendingBytes = m_localToHostReadPos < m_localToHostBuffer.size()
                                         ? m_localToHostBuffer.size() - m_localToHostReadPos
                                         : 0u;
    return result;
}

void GSCpuBackend::PrepareTexturePageCache(const GSDrawState &state)
{
    const auto &ctx = state.context;
    const uint32_t maxX = ctx.scissor.x1;
    const uint32_t maxY = ctx.scissor.y1;
    const uint32_t fbw = std::max<u32>(ctx.frame.fbw, 1u);
    const PageSpan frame = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, ctx.frame.psm, 0u, 0u, maxX, maxY);
    const PageSpan depth = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, ctx.zbuf.psm, 0u, 0u, maxX, maxY);

    uint32_t livePage = 0u;
    if (m_texturePageCache.LivePage(livePage))
    {
        const uint32_t page = livePage / GSMem::TexturePageCache::kPageSize;
        if (spanHasPage(frame, page) || spanHasPage(depth, page))
            m_texturePageCache.Snapshot(m_vram);
    }

    // A primitive sampling pages it also writes must see each page as of its load, so copy on miss.
    bool copyOnMiss = false;
    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
        const uint32_t extentU = (ctx.clamp & 0x2u) != 0u ? 1024u : std::max<uint32_t>(state.textureWidth, 1u);
        const uint32_t extentV = ((ctx.clamp >> 2) & 0x2u) != 0u ? 1024u : std::max<uint32_t>(state.textureHeight, 1u);
        const PageSpan texture = pageSpan(tex.tbp0, tex.tbw, tex.psm, 0u, 0u, extentU - 1u, extentV - 1u);
        copyOnMiss = spansOverlap(texture, frame) || spansOverlap(texture, depth);
    }
    m_texturePageCache.SetCopyOnMiss(copyOnMiss, frame.first, frame.count, depth.first, depth.count);
}

void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch, const uint32_t *clut)
{
    const GSDrawState &state = batch.state;
    const auto &ctx = state.context;
    PS2_IF_AGRESSIVE_LOGS({
        const uint32_t primitiveIndex = s_debugPrimitiveCount.fetch_add(1u, std::memory_order_relaxed);
        if (primitiveIndex < 64u)
        {
            std::cout << "[gs:prim] idx=" << primitiveIndex
                      << " type=" << static_cast<uint32_t>(state.prim.type)
                      << " tme=" << static_cast<uint32_t>(state.prim.tme)
                      << " abe=" << static_cast<uint32_t>(state.prim.abe)
                      << " fst=" << static_cast<uint32_t>(state.prim.fst)
                      << " ctxt=" << static_cast<uint32_t>(state.prim.ctxt)
                      << " fbp=" << ctx.frame.fbp
                      << " fbw=" << ctx.frame.fbw
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.frame.psm) << std::dec
                      << " tex0=("
                      << "tbp0=" << ctx.tex0.tbp0
                      << " tbw=" << static_cast<uint32_t>(ctx.tex0.tbw)
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.psm) << std::dec
                      << " tw=" << static_cast<uint32_t>(ctx.tex0.tw)
                      << " th=" << static_cast<uint32_t>(ctx.tex0.th)
                      << " tcc=" << static_cast<uint32_t>(ctx.tex0.tcc)
                      << " tfx=" << static_cast<uint32_t>(ctx.tex0.tfx)
                      << " cbp=" << ctx.tex0.cbp
                      << " cpsm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.cpsm) << std::dec
                      << " csm=" << static_cast<uint32_t>(ctx.tex0.csm)
                      << " csa=" << static_cast<uint32_t>(ctx.tex0.csa)
                      << ")"
                      << " texclut=("
                      << "cbw=" << static_cast<uint32_t>(state.texclut.cbw)
                      << " cou=" << static_cast<uint32_t>(state.texclut.cou)
                      << " cov=" << state.texclut.cov
                      << ")"
                      << " ofx=" << (ctx.xyoffset.ofx >> 4)
                      << " ofy=" << (ctx.xyoffset.ofy >> 4)
                      << " scissor=(" << ctx.scissor.x0
                      << "," << ctx.scissor.y0
                      << ")-(" << ctx.scissor.x1
                      << "," << ctx.scissor.y1 << ")"
                      << " test=0x" << std::hex << ctx.test
                      << " alpha=0x" << ctx.alpha
                      << std::dec
                      << " v0=(" << batch.vertices[0].x << "," << batch.vertices[0].y << ")"
                      << " uv0=(" << (batch.vertices[0].u >> 4) << "," << (batch.vertices[0].v >> 4) << ")"
                      << " stq0=(" << batch.vertices[0].s << "," << batch.vertices[0].t << "," << batch.vertices[0].q << ")"
                      << " v1=(" << batch.vertices[1].x << "," << batch.vertices[1].y << ")"
                      << " uv1=(" << (batch.vertices[1].u >> 4) << "," << (batch.vertices[1].v >> 4) << ")"
                      << " stq1=(" << batch.vertices[1].s << "," << batch.vertices[1].t << "," << batch.vertices[1].q << ")"
                      << " v2=(" << batch.vertices[2].x << "," << batch.vertices[2].y << ")"
                      << " uv2=(" << (batch.vertices[2].u >> 4) << "," << (batch.vertices[2].v >> 4) << ")"
                      << " stq2=(" << batch.vertices[2].s << "," << batch.vertices[2].t << "," << batch.vertices[2].q << ")"
                      << " rgba0=(" << static_cast<uint32_t>(batch.vertices[0].r) << ","
                      << static_cast<uint32_t>(batch.vertices[0].g) << ","
                      << static_cast<uint32_t>(batch.vertices[0].b) << ","
                      << static_cast<uint32_t>(batch.vertices[0].a) << ")"
                      << " rgba1=(" << static_cast<uint32_t>(batch.vertices[1].r) << ","
                      << static_cast<uint32_t>(batch.vertices[1].g) << ","
                      << static_cast<uint32_t>(batch.vertices[1].b) << ","
                      << static_cast<uint32_t>(batch.vertices[1].a) << ")"
                      << " rgba2=(" << static_cast<uint32_t>(batch.vertices[2].r) << ","
                      << static_cast<uint32_t>(batch.vertices[2].g) << ","
                      << static_cast<uint32_t>(batch.vertices[2].b) << ","
                      << static_cast<uint32_t>(batch.vertices[2].a) << ")"
                      << std::endl;
        }
    });

    PS2_IF_AGRESSIVE_LOGS({
        if ((state.prim.ctxt != 0u || ctx.frame.fbp == 150u) &&
            s_debugContext1PrimitiveCount.fetch_add(1u, std::memory_order_relaxed) < 32u)
        {
            std::cout << "[gs:copy-prim]"
                      << " type=" << static_cast<uint32_t>(state.prim.type)
                      << " tme=" << static_cast<uint32_t>(state.prim.tme)
                      << " abe=" << static_cast<uint32_t>(state.prim.abe)
                      << " fst=" << static_cast<uint32_t>(state.prim.fst)
                      << " ctxt=" << static_cast<uint32_t>(state.prim.ctxt)
                      << " fbp=" << ctx.frame.fbp
                      << " fbw=" << ctx.frame.fbw
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.frame.psm) << std::dec
                      << " tex0=("
                      << "tbp0=" << ctx.tex0.tbp0
                      << " tbw=" << static_cast<uint32_t>(ctx.tex0.tbw)
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.psm) << std::dec
                      << " tcc=" << static_cast<uint32_t>(ctx.tex0.tcc)
                      << " tfx=" << static_cast<uint32_t>(ctx.tex0.tfx)
                      << " cbp=" << ctx.tex0.cbp
                      << " cpsm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.cpsm) << std::dec
                      << " csm=" << static_cast<uint32_t>(ctx.tex0.csm)
                      << " csa=" << static_cast<uint32_t>(ctx.tex0.csa)
                      << ")"
                      << " texclut=("
                      << "cbw=" << static_cast<uint32_t>(state.texclut.cbw)
                      << " cou=" << static_cast<uint32_t>(state.texclut.cou)
                      << " cov=" << state.texclut.cov
                      << ")"
                      << " ofx=" << (ctx.xyoffset.ofx >> 4)
                      << " ofy=" << (ctx.xyoffset.ofy >> 4)
                      << " scissor=(" << ctx.scissor.x0
                      << "," << ctx.scissor.y0
                      << ")-(" << ctx.scissor.x1
                      << "," << ctx.scissor.y1 << ")"
                      << " test=0x" << std::hex << ctx.test
                      << " alpha=0x" << ctx.alpha
                      << std::dec << std::endl;
        }
    });

    PrepareTexturePageCache(state);
    struct CopyOnMissReset
    {
        GSMem::TexturePageCache &cache;
        ~CopyOnMissReset() { cache.SetCopyOnMiss(false); }
    } copyOnMissReset{m_texturePageCache};

    RasterContext raster{};
    raster.cache = &m_texturePageCache;
    raster.clut = clut;
    RasterStats stats;
    if (gsStatsEnabled())
        raster.stats = &stats;
    DrawPrimitiveRows(batch, raster);
    if (raster.stats)
        AddRasterStats(stats);
}

void GSCpuBackend::DrawPrimitiveRows(const GSPrimitiveBatch &batch, const RasterContext &raster)
{
    const GSDrawState &state = batch.state;
    switch (state.prim.type)
    {
    case GS_PRIM_SPRITE:
        DrawSprite(batch, raster);
        break;
    case GS_PRIM_TRIANGLE:
    case GS_PRIM_TRISTRIP:
    case GS_PRIM_TRIFAN:
        DrawTriangle(batch, raster);
        break;
    case GS_PRIM_LINE:
    case GS_PRIM_LINESTRIP:
        DrawLine(batch, raster);
        break;
    case GS_PRIM_POINT:
    {
        const GSVertex &v = batch.vertices[0];
        const auto &ctx = state.context;
        int px = static_cast<int>(v.x) - (ctx.xyoffset.ofx >> 4);
        int py = static_cast<int>(v.y) - (ctx.xyoffset.ofy >> 4);
        if (raster.ownsRow(py))
            WritePixel(state, px, py, static_cast<u32>(v.z), v.r, v.g, v.b, v.a, v.fog);
        break;
    }
    default:
        break;
    }
}

namespace
{
    template <uint32_t Value>
    using FormatTag = std::integral_constant<uint32_t, Value>;

    // Calls write(frameTag, depthTag) with the target formats as compile-time constants for the
    // combinations 3D scenes draw with, and as GSCpuBackend::kAnyTarget otherwise.
    template <typename Write>
    __attribute__((always_inline)) inline void dispatchTargetFormats(uint32_t fpsm, uint32_t zpsm, Write &&write)
    {
        constexpr uint32_t kAny = 0xFFu;
        auto withDepth = [&](auto frameTag)
        {
            switch (zpsm)
            {
            case GS_PSM_Z32:
                write(frameTag, FormatTag<GS_PSM_Z32>{});
                return;
            case GS_PSM_Z24:
                write(frameTag, FormatTag<GS_PSM_Z24>{});
                return;
            case GS_PSM_Z16S:
                write(frameTag, FormatTag<GS_PSM_Z16S>{});
                return;
            default:
                write(FormatTag<kAny>{}, FormatTag<kAny>{});
                return;
            }
        };
        switch (fpsm)
        {
        case GS_PSM_CT32:
            withDepth(FormatTag<GS_PSM_CT32>{});
            return;
        case GS_PSM_CT24:
            withDepth(FormatTag<GS_PSM_CT24>{});
            return;
        default:
            write(FormatTag<kAny>{}, FormatTag<kAny>{});
            return;
        }
    }
}

struct GSCpuBackend::PixelPipeline
{
    const GSDrawState *state = nullptr;
    bool fge = false;
    u32 fbp = 0;
    u32 fbw = 1;
    u32 fpsm = 0;
    u32 zbp = 0;
    u32 zpsm = 0;
    uint32_t ztestMethod = 0;
    bool destinationAlphaTestNeedsRead = false;
    bool framebuffer16 = false;
    bool fbaSetsAlpha = false;
    uint8_t asel = 0;
    uint8_t bsel = 0;
    uint8_t csel = 0;
    uint8_t dsel = 0;
    uint8_t fix = 0;
    // Direct addressing for colour and depth; null falls back to the generic VRAM accessors.
    GSMem::PixelOffsetFn frameOffset = nullptr;
    GSMem::PixelOffsetFn depthOffset = nullptr;
    // Set in tracked batches: words overwritten in undoPages are logged for the pixel being drawn.
    std::vector<UndoEntry> *undo = nullptr;
    const std::bitset<512> *undoPages = nullptr;
    uint32_t primitive = 0;
};

void GSCpuBackend::WritePixel(const GSDrawState &state, int x, int y, int z, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t fog)
{
    WritePixel(MakePixelPipeline(state), x, y, z, r, g, b, a, fog);
}

namespace
{
    inline uint32_t readTarget(uint32_t psm, const uint8_t *pixel)
    {
        switch (psm)
        {
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            uint32_t value;
            std::memcpy(&value, pixel, sizeof(value));
            return value & 0x00FFFFFFu;
        }
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
        {
            uint16_t value;
            std::memcpy(&value, pixel, sizeof(value));
            return value;
        }
        default:
        {
            uint32_t value;
            std::memcpy(&value, pixel, sizeof(value));
            return value;
        }
        }
    }

    inline void writeTarget(uint32_t psm, uint8_t *pixel, uint32_t value)
    {
        switch (psm)
        {
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            uint32_t old;
            std::memcpy(&old, pixel, sizeof(old));
            value = (old & 0xFF000000u) | (value & 0x00FFFFFFu);
            std::memcpy(pixel, &value, sizeof(value));
            break;
        }
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
        {
            const uint16_t half = static_cast<uint16_t>(value);
            std::memcpy(pixel, &half, sizeof(half));
            break;
        }
        default:
            std::memcpy(pixel, &value, sizeof(value));
            break;
        }
    }
}

// Runs for most pixels of a tracked batch; as a call it cost about 5% of their raster time.
__attribute__((always_inline)) inline void GSCpuBackend::RecordUndo(const PixelPipeline &pipe, const uint8_t *pixel, int x, int y)
{
    // Only RGB24/Z24 targets write tracked pages, so the whole word is the pixel's.
    const uint32_t offset = static_cast<uint32_t>(pixel - m_vram);
    if (!pipe.undoPages->test(offset / GSMem::TexturePageCache::kPageSize))
        return;
    UndoEntry entry;
    entry.primitive = pipe.primitive;
    entry.y = y;
    entry.x = x;
    entry.offset = offset;
    std::memcpy(&entry.old, pixel, sizeof(entry.old));
    pipe.undo->push_back(entry);
}

__attribute__((always_inline)) inline bool GSCpuBackend::WritePixel(const PixelPipeline &pipe, int x, int y, int z, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t fog)
{
    return WritePixelFor<kAnyTarget, kAnyTarget>(pipe, x, y, z, r, g, b, a, fog);
}

template <uint32_t FramePsm, uint32_t DepthPsm>
__attribute__((always_inline)) inline bool GSCpuBackend::WritePixelFor(const PixelPipeline &pipe, int x, int y, int z, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t fog)
{
    // With the formats fixed, the format switches below fold away and addressing inlines.
    constexpr bool knownFrame = FramePsm != kAnyTarget;
    constexpr bool knownDepth = DepthPsm != kAnyTarget;
    const GSDrawState &state = *pipe.state;
    const auto &ctx = state.context;
    if (x < ctx.scissor.x0 || x > ctx.scissor.x1 || y < ctx.scissor.y0 || y > ctx.scissor.y1)
        return false;

    if (pipe.fge)
    {
        const uint32_t inverseFog = 255u - fog;
        auto applyFog = [&](uint8_t input, uint8_t fogColor) -> uint8_t
        {
            return static_cast<uint8_t>(((static_cast<uint32_t>(fog) * input) >> 8) + ((inverseFog * fogColor) >> 8));
        };

        r = applyFog(r, state.fogR);
        g = applyFog(g, state.fogG);
        b = applyFog(b, state.fogB);
    }

    const u32 fbp = pipe.fbp;
    const u32 fbw = pipe.fbw;
    const u32 fpsm = knownFrame ? FramePsm : pipe.fpsm;
    const u32 zbp = pipe.zbp;
    const u32 zpsm = knownDepth ? DepthPsm : pipe.zpsm;
    auto frameOffset = [&]() -> u32
    {
        if constexpr (knownFrame)
            return GSMem::TargetOffset<static_cast<GSMem::PixelStorageMode>(FramePsm)>(fbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
        else
            return pipe.frameOffset(fbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
    };
    auto depthOffset = [&]() -> u32
    {
        if constexpr (knownDepth)
            return GSMem::TargetOffset<static_cast<GSMem::PixelStorageMode>(DepthPsm)>(zbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
        else
            return pipe.depthOffset(zbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
    };
    const bool hasFrameOffset = knownFrame || pipe.frameOffset != nullptr;
    const bool hasDepthOffset = knownDepth || pipe.depthOffset != nullptr;
    const bool framebuffer16 = knownFrame ? bitsPerPixel(FramePsm) == 16 : pipe.framebuffer16;

    const PixelWriteMask writeMask = classifyAlphaTest(ctx.test, a, static_cast<uint8_t>(fpsm));
    if (!writeMask.writesAnything())
    {
        return false;
    }

    const uint32_t ztestMethod = pipe.ztestMethod;
    const bool alphaBlendEnabled = state.prim.abe;
    const bool preserveDestinationAlpha = writeMask.writeRgb && !writeMask.writeAlpha && fpsm == GS_PSM_CT32;
    const bool destinationAlphaTestNeedsRead = pipe.destinationAlphaTestNeedsRead;

    // small optimization, avoid reading the framebuffer for simple draws
    // TODO: only one address lookup for rmw
    const bool frmw = destinationAlphaTestNeedsRead || (writeMask.writesFramebuffer() && ((ctx.frame.fbmsk != 0) || alphaBlendEnabled || preserveDestinationAlpha));

    u32 rawFramebufferPixel = 0;
    u32 fbrgba = 0;
    uint8_t *framePixel = nullptr;
    if (frmw)
    {
        if (hasFrameOffset)
        {
            framePixel = m_vram + frameOffset();
            rawFramebufferPixel = readTarget(fpsm, framePixel);
        }
        else
        {
            rawFramebufferPixel = ReadVramUnlocked(fpsm, fbp, fbw, x, y);
        }
        fbrgba = rawFramebufferPixel;

        if (framebuffer16)
        {
            fbrgba = Rgba5551ToRgba8888(fbrgba);
        }
        else if (fpsm == GS_PSM_CT24)
        {
            // The GS supplies 0x80 as destination alpha for RGB24 blending.
            fbrgba |= 0x80000000u;
        }
    }

    if (!passesDestinationAlphaTest(ctx.test, static_cast<uint8_t>(fpsm), rawFramebufferPixel))
    {
        return false;
    }

    bool zpass = false;
    uint32_t storedZ = 0u;
    uint8_t *depthPixel = nullptr;
    auto readDepth = [&]() -> uint32_t
    {
        if (!hasDepthOffset)
            return ReadVramUnlocked(zpsm, zbp, fbw, x, y);
        depthPixel = m_vram + depthOffset();
        return readTarget(zpsm, depthPixel);
    };
    switch (ztestMethod)
    {
    case 0:
        zpass = false;
        break;
    case 1:
        zpass = true;
        break;
    case 2:
        storedZ = readDepth();
        zpass = static_cast<uint32_t>(z) >= storedZ;
        break;
    case 3:
        storedZ = readDepth();
        zpass = static_cast<uint32_t>(z) > storedZ;
        break;
    }

    if (!zpass)
    {
        return false;
    }

    if (writeMask.writesFramebuffer())
    {
        const u8 srcR = r;
        const u8 srcG = g;
        const u8 srcB = b;

        if (state.prim.abe)
        {
            uint8_t dr = fbrgba & 0xFF;
            uint8_t dg = (fbrgba >> 8) & 0xFF;
            uint8_t db = (fbrgba >> 16) & 0xFF;
            uint8_t da = (fbrgba >> 24) & 0xFF;

            // PABE disables alpha blending when the source alpha MSB is clear.
            if (!(state.pabe && (a & 0x80u) == 0u))
            {
                const uint8_t asel = pipe.asel;
                const uint8_t bsel = pipe.bsel;
                const uint8_t csel = pipe.csel;
                const uint8_t dsel = pipe.dsel;
                const uint8_t fix = pipe.fix;

                auto pickRGB = [&](uint8_t sel, int cs, int cd) -> int
                {
                    if (sel == 0)
                        return cs;
                    if (sel == 1)
                        return cd;
                    return 0;
                };
                int cAlpha = (csel == 0) ? a : (csel == 1) ? da
                                                           : fix;

                r = clampU8(((pickRGB(asel, r, dr) - pickRGB(bsel, r, dr)) * cAlpha >> 7) + pickRGB(dsel, r, dr));
                g = clampU8(((pickRGB(asel, g, dg) - pickRGB(bsel, g, dg)) * cAlpha >> 7) + pickRGB(dsel, g, dg));
                b = clampU8(((pickRGB(asel, b, db) - pickRGB(bsel, b, db)) * cAlpha >> 7) + pickRGB(dsel, b, db));
            }
            else
            {
                r = srcR;
                g = srcG;
                b = srcB;
            }
        }

        if (writeMask.writeAlpha && pipe.fbaSetsAlpha)
        {
            a = static_cast<uint8_t>(a | 0x80u);
        }

        u32 pixel = pack32(r, g, b, a);

        if (ctx.frame.fbmsk != 0)
        {
            pixel = (pixel & ~ctx.frame.fbmsk) | (fbrgba & ctx.frame.fbmsk);
        }

        if (preserveDestinationAlpha)
        {
            pixel = (pixel & 0x00FFFFFFu) | (fbrgba & 0xFF000000u);
        }

        // format conversion
        if (framebuffer16)
        {
            pixel = Rgba8888ToRgba5551(pixel);
        }

        // PrepareTexturePageCache already made the texture page cache safe for this primitive's writes.
        if (hasFrameOffset)
        {
            if (!framePixel)
                framePixel = m_vram + frameOffset();
            if (pipe.undo)
                RecordUndo(pipe, framePixel, x, y);
            writeTarget(fpsm, framePixel, pixel);
        }
        else
        {
            m_writeVramFuncs[fpsm & 0x3Fu](m_vram, fbp, fbw, x, y, pixel);
        }
    }

    if (writeMask.writeDepth && !ctx.zbuf.zmask)
    {
        if (hasDepthOffset)
        {
            if (!depthPixel)
                depthPixel = m_vram + depthOffset();
            if (pipe.undo)
                RecordUndo(pipe, depthPixel, x, y);
            writeTarget(zpsm, depthPixel, static_cast<uint32_t>(z));
        }
        else
        {
            m_writeVramFuncs[zpsm & 0x3Fu](m_vram, zbp, fbw, x, y, z);
        }
    }
    return true;
}

template <uint32_t FramePsm, uint32_t DepthPsm>
uint32_t GSCpuBackend::WriteSpanFor(const PixelPipeline &pipe, int y, SpanPixels &span)
{
    // WritePixelFor pixel by pixel waits on each pixel's address lookups and loads before the next pixel
    // starts. A batched primitive's pixels in one row are distinct colour and depth words that nothing else
    // in the chunk touches (colour and depth never share pages in a batch), so the addresses and loads of
    // the whole span go first and only the stores keep their order.
    const GSDrawState &state = *pipe.state;
    const auto &ctx = state.context;
    const int n = span.count;
    constexpr uint32_t fpsm = FramePsm;
    constexpr uint32_t zpsm = DepthPsm;
    const u32 fbp = pipe.fbp;
    const u32 fbw = pipe.fbw;
    const u32 zbp = pipe.zbp;
    const bool rowInScissor = y >= ctx.scissor.y0 && y <= ctx.scissor.y1;

    uint32_t frameOff[SpanPixels::kMax];
    uint32_t depthOff[SpanPixels::kMax];
    uint32_t frameRaw[SpanPixels::kMax];
    uint32_t depthRaw[SpanPixels::kMax];
    uint8_t mask[SpanPixels::kMax]; // bit0 rgb, bit1 alpha, bit2 depth; 0 skips the pixel
    for (int i = 0; i < n; ++i)
    {
        const int x = span.x[i];
        if (pipe.fge)
        {
            const uint8_t fog = span.fog[i];
            const uint32_t inverseFog = 255u - fog;
            auto applyFog = [&](uint8_t input, uint8_t fogColor) -> uint8_t
            {
                return static_cast<uint8_t>(((static_cast<uint32_t>(fog) * input) >> 8) + ((inverseFog * fogColor) >> 8));
            };
            span.r[i] = applyFog(span.r[i], state.fogR);
            span.g[i] = applyFog(span.g[i], state.fogG);
            span.b[i] = applyFog(span.b[i], state.fogB);
        }
        const PixelWriteMask writeMask = classifyAlphaTest(ctx.test, span.a[i], static_cast<uint8_t>(fpsm));
        const bool inside = rowInScissor && x >= ctx.scissor.x0 && x <= ctx.scissor.x1;
        mask[i] = inside ? static_cast<uint8_t>((writeMask.writeRgb ? 1u : 0u) | (writeMask.writeAlpha ? 2u : 0u) | (writeMask.writeDepth ? 4u : 0u)) : 0u;
        frameOff[i] = GSMem::TargetOffset<static_cast<GSMem::PixelStorageMode>(FramePsm)>(fbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
        depthOff[i] = GSMem::TargetOffset<static_cast<GSMem::PixelStorageMode>(DepthPsm)>(zbp, fbw, static_cast<u32>(x), static_cast<u32>(y));
    }
    for (int i = 0; i < n; ++i)
    {
        frameRaw[i] = readTarget(fpsm, m_vram + frameOff[i]);
        depthRaw[i] = readTarget(zpsm, m_vram + depthOff[i]);
    }

    // Blended colour for every pixel, as if it passes and blends; the ordered loop below decides which
    // pixels use it. Integer arithmetic only, so lanes compute exactly what the scalar formula does.
    uint8_t blendR[SpanPixels::kMax];
    uint8_t blendG[SpanPixels::kMax];
    uint8_t blendB[SpanPixels::kMax];
    const bool blends = state.prim.abe;
    if (blends)
    {
        int i = 0;
#if defined(__ARM_NEON)
        auto selectMasks = [](uint8_t sel, int32x4_t &source, int32x4_t &dest)
        {
            source = vdupq_n_s32(sel == 0 ? -1 : 0);
            dest = vdupq_n_s32(sel == 1 ? -1 : 0);
        };
        int32x4_t aS, aD, bS, bD, dS, dD;
        selectMasks(pipe.asel, aS, aD);
        selectMasks(pipe.bsel, bS, bD);
        selectMasks(pipe.dsel, dS, dD);
        const int32x4_t zero = vdupq_n_s32(0);
        const int32x4_t max = vdupq_n_s32(255);
        auto pick = [](int32x4_t s, int32x4_t d, int32x4_t cs, int32x4_t cd)
        {
            return vorrq_s32(vandq_s32(s, cs), vandq_s32(d, cd));
        };
        auto widen = [](const uint8_t *p)
        {
            const uint32_t word = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                                  (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
            return vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(word))))));
        };
        for (; i + 4 <= n; i += 4)
        {
            const uint32x4_t fb = vld1q_u32(frameRaw + i);
            // Destination channels as WritePixelFor sees them (RGB24 reads alpha as 0x80).
            const int32x4_t dr = vreinterpretq_s32_u32(vandq_u32(fb, vdupq_n_u32(0xFFu)));
            const int32x4_t dg = vreinterpretq_s32_u32(vandq_u32(vshrq_n_u32(fb, 8), vdupq_n_u32(0xFFu)));
            const int32x4_t db = vreinterpretq_s32_u32(vandq_u32(vshrq_n_u32(fb, 16), vdupq_n_u32(0xFFu)));
            const int32x4_t da = fpsm == GS_PSM_CT24 ? vdupq_n_s32(0x80) : vreinterpretq_s32_u32(vshrq_n_u32(fb, 24));
            const int32x4_t sr = widen(span.r + i);
            const int32x4_t sg = widen(span.g + i);
            const int32x4_t sb = widen(span.b + i);
            const int32x4_t sa = widen(span.a + i);
            const int32x4_t cAlpha = pipe.csel == 0 ? sa : pipe.csel == 1 ? da : vdupq_n_s32(pipe.fix);
            auto channel = [&](int32x4_t cs, int32x4_t cd)
            {
                const int32x4_t a = pick(aS, aD, cs, cd);
                const int32x4_t b = pick(bS, bD, cs, cd);
                const int32x4_t d = pick(dS, dD, cs, cd);
                const int32x4_t v = vaddq_s32(vshrq_n_s32(vmulq_s32(vsubq_s32(a, b), cAlpha), 7), d);
                return vminq_s32(vmaxq_s32(v, zero), max);
            };
            const int32x4_t br = channel(sr, dr);
            const int32x4_t bg = channel(sg, dg);
            const int32x4_t bb = channel(sb, db);
            const uint16x4_t r16 = vmovn_u32(vreinterpretq_u32_s32(br));
            const uint16x4_t g16 = vmovn_u32(vreinterpretq_u32_s32(bg));
            const uint16x4_t b16 = vmovn_u32(vreinterpretq_u32_s32(bb));
            uint16_t rr[4], gg[4], bbv[4];
            vst1_u16(rr, r16);
            vst1_u16(gg, g16);
            vst1_u16(bbv, b16);
            for (int k = 0; k < 4; ++k)
            {
                blendR[i + k] = static_cast<uint8_t>(rr[k]);
                blendG[i + k] = static_cast<uint8_t>(gg[k]);
                blendB[i + k] = static_cast<uint8_t>(bbv[k]);
            }
        }
#endif
        for (; i < n; ++i)
        {
            const u32 fbrgba = fpsm == GS_PSM_CT24 ? (frameRaw[i] | 0x80000000u) : frameRaw[i];
            const int dr = static_cast<int>(fbrgba & 0xFF);
            const int dg = static_cast<int>((fbrgba >> 8) & 0xFF);
            const int db = static_cast<int>((fbrgba >> 16) & 0xFF);
            const int da = static_cast<int>((fbrgba >> 24) & 0xFF);
            auto pickRGB = [](uint8_t sel, int cs, int cd) -> int
            {
                if (sel == 0)
                    return cs;
                if (sel == 1)
                    return cd;
                return 0;
            };
            const int a = span.a[i];
            const int cAlpha = (pipe.csel == 0) ? a : (pipe.csel == 1) ? da : pipe.fix;
            blendR[i] = clampU8(((pickRGB(pipe.asel, span.r[i], dr) - pickRGB(pipe.bsel, span.r[i], dr)) * cAlpha >> 7) + pickRGB(pipe.dsel, span.r[i], dr));
            blendG[i] = clampU8(((pickRGB(pipe.asel, span.g[i], dg) - pickRGB(pipe.bsel, span.g[i], dg)) * cAlpha >> 7) + pickRGB(pipe.dsel, span.g[i], dg));
            blendB[i] = clampU8(((pickRGB(pipe.asel, span.b[i], db) - pickRGB(pipe.bsel, span.b[i], db)) * cAlpha >> 7) + pickRGB(pipe.dsel, span.b[i], db));
        }
    }

    uint32_t written = 0u;
    const uint32_t ztestMethod = pipe.ztestMethod;
    for (int i = 0; i < n; ++i)
    {
        if (mask[i] == 0u)
            continue;
        const bool writeRgb = (mask[i] & 1u) != 0u;
        const bool writeAlpha = (mask[i] & 2u) != 0u;
        const bool writeDepth = (mask[i] & 4u) != 0u;
        const bool writesFramebuffer = writeRgb || writeAlpha;
        const int x = span.x[i];
        const int z = span.z[i];
        uint8_t r = span.r[i], g = span.g[i], b = span.b[i], a = span.a[i];
        const bool preserveDestinationAlpha = writeRgb && !writeAlpha && fpsm == GS_PSM_CT32;
        const bool frmw = pipe.destinationAlphaTestNeedsRead ||
                          (writesFramebuffer && ((ctx.frame.fbmsk != 0) || state.prim.abe || preserveDestinationAlpha));
        u32 rawFramebufferPixel = 0;
        u32 fbrgba = 0;
        if (frmw)
        {
            rawFramebufferPixel = frameRaw[i];
            fbrgba = rawFramebufferPixel;
            if (fpsm == GS_PSM_CT24)
                fbrgba |= 0x80000000u;
        }
        if (!passesDestinationAlphaTest(ctx.test, static_cast<uint8_t>(fpsm), rawFramebufferPixel))
            continue;
        bool zpass = false;
        switch (ztestMethod)
        {
        case 0:
            zpass = false;
            break;
        case 1:
            zpass = true;
            break;
        case 2:
            zpass = static_cast<uint32_t>(z) >= depthRaw[i];
            break;
        case 3:
            zpass = static_cast<uint32_t>(z) > depthRaw[i];
            break;
        }
        if (!zpass)
            continue;

        if (writesFramebuffer)
        {
            // A blending primitive reads the frame (frmw), so the blend above used this pixel's destination.
            if (blends && !(state.pabe && (a & 0x80u) == 0u))
            {
                r = blendR[i];
                g = blendG[i];
                b = blendB[i];
            }
            if (writeAlpha && pipe.fbaSetsAlpha)
                a = static_cast<uint8_t>(a | 0x80u);
            u32 pixel = pack32(r, g, b, a);
            if (ctx.frame.fbmsk != 0)
                pixel = (pixel & ~ctx.frame.fbmsk) | (fbrgba & ctx.frame.fbmsk);
            if (preserveDestinationAlpha)
                pixel = (pixel & 0x00FFFFFFu) | (fbrgba & 0xFF000000u);
            uint8_t *framePixel = m_vram + frameOff[i];
            if (pipe.undo)
                RecordUndo(pipe, framePixel, x, y);
            writeTarget(fpsm, framePixel, pixel);
        }
        if (writeDepth && !ctx.zbuf.zmask)
        {
            uint8_t *depthPixel = m_vram + depthOff[i];
            if (pipe.undo)
                RecordUndo(pipe, depthPixel, x, y);
            writeTarget(zpsm, depthPixel, static_cast<uint32_t>(z));
        }
        ++written;
    }
    return written;
}

GSCpuBackend::PixelPipeline GSCpuBackend::MakePixelPipeline(const GSDrawState &state, const RasterContext &raster)
{
    PixelPipeline pipe = MakePixelPipeline(state);
    pipe.undo = raster.undo;
    pipe.undoPages = raster.undoPages;
    pipe.primitive = raster.primitive;
    return pipe;
}

GSCpuBackend::PixelPipeline GSCpuBackend::MakePixelPipeline(const GSDrawState &state)
{
    const auto &ctx = state.context;
    PixelPipeline pipe{};
    pipe.state = &state;
    pipe.fge = state.prim.fge;
    pipe.fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    pipe.fbw = std::max<u32>(ctx.frame.fbw, 1u);
    pipe.fpsm = ctx.frame.psm;
    pipe.zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    pipe.zpsm = ctx.zbuf.psm;
    // TEST.ZTE (bit 16) off means no depth test, so every pixel passes (Musashi's movie strips set TEST=0 and
    // would otherwise be rejected by ZTST=NEVER and draw nothing).
    pipe.ztestMethod = ((ctx.test >> 16) & 1u) != 0u ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
    pipe.destinationAlphaTestNeedsRead = ((ctx.test >> 14) & 0x1u) != 0u &&
                                         (pipe.fpsm == GS_PSM_CT32 || pipe.fpsm == GS_PSM_CT16 || pipe.fpsm == GS_PSM_CT16S);
    pipe.framebuffer16 = bitsPerPixel(pipe.fpsm) == 16;
    pipe.fbaSetsAlpha = (ctx.fba & 0x1ull) != 0ull && ctx.frame.psm != GS_PSM_CT24;
    const uint64_t alphaReg = ctx.alpha;
    pipe.asel = alphaReg & 3;
    pipe.bsel = (alphaReg >> 2) & 3;
    pipe.csel = (alphaReg >> 4) & 3;
    pipe.dsel = (alphaReg >> 6) & 3;
    pipe.fix = static_cast<uint8_t>((alphaReg >> 32) & 0xFF);
    pipe.frameOffset = GSMem::TargetPixelOffset(pipe.fpsm);
    pipe.depthOffset = GSMem::TargetPixelOffset(pipe.zpsm);
    return pipe;
}

uint32_t GSCpuBackend::LookupCLUT(const GSDrawState &state,
                                  uint8_t index,
                                  uint8_t cpsm,
                                  uint8_t csm,
                                  uint8_t csa,
                                  uint8_t sourcePsm)
{
    const bool sixteenBit = cpsm == GS_PSM_CT16 || cpsm == GS_PSM_CT16S;
    const uint32_t csaMask = sixteenBit ? 0x1Fu : 0x0Fu;
    const uint32_t clutBase = (static_cast<uint32_t>(csa) & csaMask) << 4u;
    const uint32_t sourceIndex = isFourBitIndexedPsm(sourcePsm)
                                     ? (static_cast<uint32_t>(index) & 0x0Fu)
                                     : static_cast<uint32_t>(index);

    uint32_t clutIndex = (clutBase + sourceIndex) & (sixteenBit ? 0x1FFu : 0x0FFu);
    if (!sixteenBit && csm == 0u && isEightBitIndexedPsm(sourcePsm))
    {
        const uint32_t block = std::min((sourceIndex & 0xF0u) + clutBase, 240u);
        clutIndex = block + (sourceIndex & 0x0Fu);
    }

    switch (cpsm)
    {
    case GS_PSM_CT32:
    {
        const uint32_t raw = static_cast<uint32_t>(m_clut[clutIndex]) | (static_cast<uint32_t>(m_clut[clutIndex + 256u]) << 16u);
        return applyTexa(state.texa, cpsm, raw);
    }
    case GS_PSM_CT24:
    {
        const uint32_t raw = static_cast<uint32_t>(m_clut[clutIndex]) | (static_cast<uint32_t>(m_clut[clutIndex + 256u]) << 16u);
        return applyTexa(state.texa, cpsm, raw & 0x00FFFFFFu);
    }
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
        return applyTexa(state.texa, cpsm, Rgba5551ToRgba8888(m_clut[clutIndex]));
    default:
        break;
    }

    return 0xFFFF00FFu;
}

void GSCpuBackend::ExpandClut(const GSDrawState &state, uint32_t *rgba)
{
    const auto &tex = state.context.tex0;
    // The same palette is expanded again and again (one batch after another): keep the last few.
    struct Entry
    {
        bool valid = false;
        uint64_t key = 0;
        std::array<uint16_t, 512> raw{};
        std::array<uint32_t, 256> rgba{};
    };
    static thread_local Entry cache[4];
    static thread_local uint32_t next = 0;
    const uint64_t key = (uint64_t(tex.cpsm) << 0) | (uint64_t(tex.csm) << 8) | (uint64_t(tex.csa) << 16) | (uint64_t(tex.psm) << 24) |
                         (uint64_t(state.texa.ta0) << 32) | (uint64_t(state.texa.ta1) << 40) | (uint64_t(state.texa.aem ? 1u : 0u) << 48);
    // Keyed by the palette memory's contents (it is reloaded far more often than it changes).
    for (const Entry &e : cache)
        if (e.valid && e.key == key && std::memcmp(e.raw.data(), m_clut.data(), sizeof(e.raw)) == 0)
        {
            std::memcpy(rgba, e.rgba.data(), sizeof(e.rgba));
            return;
        }
    // A 4-bit texture only ever indexes the first 16 entries.
    const uint32_t count = isFourBitIndexedPsm(tex.psm) ? 16u : 256u;
    for (uint32_t index = 0; index < count; ++index)
        rgba[index] = LookupCLUT(state, static_cast<u8>(index), tex.cpsm, tex.csm, tex.csa, tex.psm);
    for (uint32_t index = count; index < 256u; ++index)
        rgba[index] = rgba[index & 15u];
    Entry &e = cache[next++ & 3u];
    e.valid = true;
    e.key = key;
    e.raw = m_clut;
    std::memcpy(e.rgba.data(), rgba, sizeof(e.rgba));
}

GSCpuBackend::TextureSampler GSCpuBackend::MakeTextureSampler(const GSDrawState &state, GSMem::TexturePageCache &cache, const uint32_t *clut)
{
    const auto &ctx = state.context;
    const auto &tex = ctx.tex0;
    TextureSampler sampler{};
    sampler.state = &state;
    sampler.psm = tex.psm;
    sampler.tbp0 = tex.tbp0;
    sampler.tbw = tex.tbw;
    sampler.texW = state.textureWidth;
    sampler.texH = state.textureHeight;
    const uint64_t clamp = ctx.clamp;
    sampler.wrapU = static_cast<uint8_t>(clamp & 0x3u);
    sampler.wrapV = static_cast<uint8_t>((clamp >> 2) & 0x3u);
    sampler.minU = static_cast<uint16_t>((clamp >> 4) & 0x3FFu);
    sampler.maxU = static_cast<uint16_t>((clamp >> 14) & 0x3FFu);
    sampler.minV = static_cast<uint16_t>((clamp >> 24) & 0x3FFu);
    sampler.maxV = static_cast<uint16_t>((clamp >> 34) & 0x3FFu);
    sampler.linear = state.linearFilter;
    sampler.cache = &cache;
    sampler.fetch = GSMem::TextureFetcher(tex.psm);
    sampler.fetchQuad = GSMem::TextureQuadFetcher(tex.psm);

    if (clut && (isFourBitIndexedPsm(tex.psm) || isEightBitIndexedPsm(tex.psm)))
    {
        sampler.clut = clut;
    }
    else if (isFourBitIndexedPsm(tex.psm) || isEightBitIndexedPsm(tex.psm))
    {
        // LookupCLUT depends only on these inputs and m_clut; expanding all 256 indices once lets the
        // per-texel path index a table. Kept per thread so concurrent rasterizers never share it.
        struct ExpandedClut
        {
            uint64_t generation = UINT64_MAX;
            uint8_t cpsm = 0, csm = 0, csa = 0, psm = 0, ta0 = 0, ta1 = 0;
            bool aem = false;
            std::array<uint32_t, 256> rgba{};
        };
        thread_local ExpandedClut expanded;
        if (expanded.generation != m_clutGeneration || expanded.cpsm != tex.cpsm ||
            expanded.csm != tex.csm || expanded.csa != tex.csa || expanded.psm != tex.psm ||
            expanded.ta0 != state.texa.ta0 || expanded.ta1 != state.texa.ta1 || expanded.aem != state.texa.aem)
        {
            expanded.generation = m_clutGeneration;
            expanded.cpsm = tex.cpsm;
            expanded.csm = tex.csm;
            expanded.csa = tex.csa;
            expanded.psm = tex.psm;
            expanded.ta0 = state.texa.ta0;
            expanded.ta1 = state.texa.ta1;
            expanded.aem = state.texa.aem;
            ExpandClut(state, expanded.rgba.data());
        }
        sampler.clut = expanded.rgba.data();
    }
    return sampler;
}

uint32_t GSCpuBackend::SampleTexture(const TextureSampler &sampler, float s, float t, float q, uint16_t u, uint16_t v)
{
    const int texW = sampler.texW;
    const int texH = sampler.texH;

    float texUf, texVf;
    if (sampler.state->prim.fst)
    {
        texUf = static_cast<float>(u) / 16.0f;
        texVf = static_cast<float>(v) / 16.0f;
    }
    else
    {
        const float invQ = 1.0f / fabsQ(q);
        texUf = s * invQ * static_cast<float>(texW);
        texVf = t * invQ * static_cast<float>(texH);
    }

    return SampleTextureAxes(sampler,
                             PrepareTextureAxis(texUf, texW, sampler.wrapU, sampler.minU, sampler.maxU, sampler.linear),
                             PrepareTextureAxis(texVf, texH, sampler.wrapV, sampler.minV, sampler.maxV, sampler.linear));
}

GSCpuBackend::TextureAxis GSCpuBackend::PrepareTextureAxis(float coordinate, int size, uint8_t mode, uint16_t regionMin, uint16_t regionMax, bool linear)
{
    TextureAxis axis{};
    if (!linear)
    {
        axis.c0 = wrapTextureCoordinate(static_cast<int>(coordinate), size, mode, regionMin, regionMax);
        return axis;
    }
    const float sample = coordinate - 0.5f;
    const int c0 = static_cast<int>(std::floor(sample));
    axis.frac = sample - static_cast<float>(c0);
    axis.c0 = wrapTextureCoordinate(c0, size, mode, regionMin, regionMax);
    axis.c1 = wrapTextureCoordinate(c0 + 1, size, mode, regionMin, regionMax);
    return axis;
}

__attribute__((always_inline)) inline uint32_t GSCpuBackend::SampleTexel(const TextureSampler &sampler, int u, int v)
{
    return ConvertTexel(sampler, sampler.fetch(*sampler.cache, m_vram, sampler.tbp0, sampler.tbw, static_cast<u32>(u), static_cast<u32>(v)));
}

__attribute__((always_inline)) inline uint32_t GSCpuBackend::ConvertTexel(const TextureSampler &sampler, uint32_t out)
{
    if (sampler.clut)
        return sampler.clut[static_cast<u8>(out)];

    switch (sampler.psm)
    {
    case GS_PSM_CT32:
    case GS_PSM_Z32:
    case GS_PSM_CT24:
    case GS_PSM_Z24:
        return applyTexa(sampler.state->texa, static_cast<uint8_t>(sampler.psm), out);
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
    case GS_PSM_Z16:
    case GS_PSM_Z16S:
        return applyTexa(sampler.state->texa, static_cast<uint8_t>(sampler.psm), Rgba5551ToRgba8888(out));
    }

    return 0xFFFF00FFu;
}

uint32_t GSCpuBackend::SampleTextureAxes(const TextureSampler &sampler, const TextureAxis &u, const TextureAxis &v)
{
    if (!sampler.linear)
    {
        return SampleTexel(sampler, u.c0, v.c0);
    }

    const float fx = u.frac;
    const float fy = v.frac;
    uint32_t quad[4];
    sampler.fetchQuad(*sampler.cache, m_vram, sampler.tbp0, sampler.tbw, static_cast<u32>(u.c0), static_cast<u32>(u.c1),
                      static_cast<u32>(v.c0), static_cast<u32>(v.c1), quad);
    const uint32_t c00 = ConvertTexel(sampler, quad[0]);
    const uint32_t c10 = ConvertTexel(sampler, quad[1]);
    const uint32_t c01 = ConvertTexel(sampler, quad[2]);
    const uint32_t c11 = ConvertTexel(sampler, quad[3]);
    if (fx >= 0.0f && fx <= 1.0f && fy >= 0.0f && fy <= 1.0f)
        return lerpTexels(c00, c10, c01, c11, fx, fy);

    const uint8_t r = lerpChannel(static_cast<uint8_t>(c00 & 0xFFu),
                                  static_cast<uint8_t>(c10 & 0xFFu),
                                  static_cast<uint8_t>(c01 & 0xFFu),
                                  static_cast<uint8_t>(c11 & 0xFFu),
                                  fx, fy);
    const uint8_t g = lerpChannel(static_cast<uint8_t>((c00 >> 8) & 0xFFu),
                                  static_cast<uint8_t>((c10 >> 8) & 0xFFu),
                                  static_cast<uint8_t>((c01 >> 8) & 0xFFu),
                                  static_cast<uint8_t>((c11 >> 8) & 0xFFu),
                                  fx, fy);
    const uint8_t b = lerpChannel(static_cast<uint8_t>((c00 >> 16) & 0xFFu),
                                  static_cast<uint8_t>((c10 >> 16) & 0xFFu),
                                  static_cast<uint8_t>((c01 >> 16) & 0xFFu),
                                  static_cast<uint8_t>((c11 >> 16) & 0xFFu),
                                  fx, fy);
    const uint8_t a = lerpChannel(static_cast<uint8_t>((c00 >> 24) & 0xFFu),
                                  static_cast<uint8_t>((c10 >> 24) & 0xFFu),
                                  static_cast<uint8_t>((c01 >> 24) & 0xFFu),
                                  static_cast<uint8_t>((c11 >> 24) & 0xFFu),
                                  fx, fy);

    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

void GSCpuBackend::DrawSprite(const GSPrimitiveBatch &batch, const RasterContext &raster)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;
    u32 z1 = static_cast<u32>(v1.z);

    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);

    const int unclippedX0 = x0;
    const int unclippedY0 = y0;
    const int spanX = std::max(1, x1 - x0);
    const int spanY = std::max(1, y1 - y0);
    const int unclippedX1 = unclippedX0 + spanX - 1;
    const int unclippedY1 = unclippedY0 + spanY - 1;

    // If the sprite rectangle is fully outside scissor, nothing should render.
    if (unclippedX1 < ctx.scissor.x0 || unclippedX0 > ctx.scissor.x1 ||
        unclippedY1 < ctx.scissor.y0 || unclippedY0 > ctx.scissor.y1)
        return;

    const int drawX0 = clampInt(unclippedX0, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY0 = clampInt(unclippedY0, ctx.scissor.y0, ctx.scissor.y1);
    const int drawX1 = clampInt(unclippedX1, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY1 = clampInt(unclippedY1, ctx.scissor.y0, ctx.scissor.y1);
    if (raster.firstRow(drawY0) > raster.lastRow(drawY1))
        return;

    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;
    uint64_t writtenPixels = 0u;

    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
        const int texW = state.textureWidth;
        const int texH = state.textureHeight;

        float u0f, v0f, u1f, v1f;
        if (state.prim.fst)
        {
            u0f = static_cast<float>(v0.u >> 4);
            v0f = static_cast<float>(v0.v >> 4);
            u1f = static_cast<float>(v1.u >> 4);
            v1f = static_cast<float>(v1.v >> 4);
        }
        else
        {
            const float q0 = fabsQ(v0.q);
            const float q1 = fabsQ(v1.q);
            u0f = (v0.s / q0) * static_cast<float>(texW);
            v0f = (v0.t / q0) * static_cast<float>(texH);
            u1f = (v1.s / q1) * static_cast<float>(texW);
            v1f = (v1.t / q1) * static_cast<float>(texH);
        }

        float spriteW = static_cast<float>(spanX);
        float spriteH = static_cast<float>(spanY);
        if (spriteW < 1.0f)
            spriteW = 1.0f;
        if (spriteH < 1.0f)
            spriteH = 1.0f;

        // Texel coordinates depend only on the column or the row, so wrap them once per axis
        // with exactly the arithmetic SampleTexture applies to each pixel.
        const uint64_t clamp = ctx.clamp;
        const uint8_t wrapU = static_cast<uint8_t>(clamp & 0x3u);
        const uint8_t wrapV = static_cast<uint8_t>((clamp >> 2) & 0x3u);
        const uint16_t minU = static_cast<uint16_t>((clamp >> 4) & 0x3FFu);
        const uint16_t maxU = static_cast<uint16_t>((clamp >> 14) & 0x3FFu);
        const uint16_t minV = static_cast<uint16_t>((clamp >> 24) & 0x3FFu);
        const uint16_t maxV = static_cast<uint16_t>((clamp >> 34) & 0x3FFu);
        auto axisCoordinate = [&](float texF, int size) -> float
        {
            if (state.prim.fst)
            {
                const int fixed = static_cast<int>((texF * 16.0f) + 0.5f);
                const uint16_t sample = static_cast<uint16_t>(clampInt(fixed, 0, 0xFFFF));
                return static_cast<float>(sample) / 16.0f;
            }
            const float normalized = texF / static_cast<float>(size);
            const float invQ = 1.0f / fabsQ(1.0f);
            return normalized * invQ * static_cast<float>(size);
        };

        thread_local std::vector<TextureAxis> columns;
        columns.resize(static_cast<size_t>(drawX1 - drawX0 + 1));
        for (int x = drawX0; x <= drawX1; ++x)
        {
            float tx = (static_cast<float>(x - unclippedX0) + 0.5f) / spriteW;
            float texUf = u0f + (u1f - u0f) * tx;
            columns[static_cast<size_t>(x - drawX0)] =
                PrepareTextureAxis(axisCoordinate(texUf, texW), texW, wrapU, minU, maxU, state.linearFilter);
        }

        const PixelPipeline pipe = MakePixelPipeline(state, raster);
        const TextureSampler sampler = MakeTextureSampler(state, *raster.cache, raster.clut);
        for (int y = raster.firstRow(drawY0); y <= raster.lastRow(drawY1); ++y)
        {
            float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;
            float texVf = v0f + (v1f - v0f) * ty;
            const TextureAxis row = PrepareTextureAxis(axisCoordinate(texVf, texH), texH, wrapV, minV, maxV, state.linearFilter);

            if (raster.batched)
            {
                // As for batched triangles: a chunk is sampled, then written as one span.
                auto writeRow = [&](auto frameFormat, auto depthFormat)
                {
                    constexpr uint32_t kFrame = decltype(frameFormat)::value;
                    constexpr uint32_t kDepth = decltype(depthFormat)::value;
                    SpanPixels span;
                    for (int chunkX = drawX0; chunkX <= drawX1; chunkX += SpanPixels::kMax)
                    {
                        const int count = std::min(SpanPixels::kMax, drawX1 - chunkX + 1);
                        uint32_t texels[SpanPixels::kMax];
                        for (int i = 0; i < count; ++i)
                        {
                            const int x = chunkX + i;
                            raster.beginSample(y, x);
                            texels[i] = SampleTextureAxes(sampler, columns[static_cast<size_t>(x - drawX0)], row);
                            raster.sampled(y, x);
                        }
                        span.count = count;
                        for (int i = 0; i < count; ++i)
                        {
                            const uint32_t texel = texels[i];
                            const TextureCombineResult color = combineTexture(tex, r, g, b, a,
                                                                              static_cast<uint8_t>(texel & 0xFF), static_cast<uint8_t>((texel >> 8) & 0xFF),
                                                                              static_cast<uint8_t>((texel >> 16) & 0xFF), static_cast<uint8_t>((texel >> 24) & 0xFF));
                            if constexpr (kFrame != kAnyTarget && kDepth != kAnyTarget)
                            {
                                span.x[i] = chunkX + i;
                                span.z[i] = static_cast<int>(z1);
                                span.r[i] = color.r;
                                span.g[i] = color.g;
                                span.b[i] = color.b;
                                span.a[i] = color.a;
                                span.fog[i] = v1.fog;
                            }
                            else
                            {
                                writtenPixels += WritePixelFor<kFrame, kDepth>(pipe, chunkX + i, y, z1, color.r, color.g, color.b, color.a, v1.fog) ? 1u : 0u;
                            }
                        }
                        if constexpr (kFrame != kAnyTarget && kDepth != kAnyTarget)
                            writtenPixels += WriteSpanFor<kFrame, kDepth>(pipe, y, span);
                    }
                };
                dispatchTargetFormats(pipe.fpsm, pipe.zpsm, writeRow);
                continue;
            }

            for (int x = drawX0; x <= drawX1; ++x)
            {
                raster.beginSample(y, x);
                const uint32_t texel = SampleTextureAxes(sampler, columns[static_cast<size_t>(x - drawX0)], row);
                raster.sampled(y, x);

                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const TextureCombineResult color = combineTexture(tex, r, g, b, a, tr, tg, tb, ta);
                writtenPixels += WritePixel(pipe, x, y, z1, color.r, color.g, color.b, color.a, v1.fog) ? 1u : 0u;
            }
        }
    }
    else
    {
        const PixelPipeline pipe = MakePixelPipeline(state, raster);
        for (int y = raster.firstRow(drawY0); y <= raster.lastRow(drawY1); ++y)
        {
            for (int x = drawX0; x <= drawX1; ++x)
                writtenPixels += WritePixel(pipe, x, y, z1, r, g, b, a, v1.fog) ? 1u : 0u;
        }
    }
    if (raster.stats)
    {
        const uint64_t box = static_cast<uint64_t>(raster.lastRow(drawY1) - raster.firstRow(drawY0) + 1) *
                             static_cast<uint64_t>(drawX1 - drawX0 + 1);
        raster.stats->boxPixels += box;
        raster.stats->insidePixels += box;
        raster.stats->writtenPixels += writtenPixels;
        if (state.prim.tme)
            raster.stats->texSamples += box;
    }
}

void GSCpuBackend::DrawTriangle(const GSPrimitiveBatch &batch, const RasterContext &raster)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    float fx0 = v0.x - static_cast<float>(ofx);
    float fy0 = v0.y - static_cast<float>(ofy);
    float fx1 = v1.x - static_cast<float>(ofx);
    float fy1 = v1.y - static_cast<float>(ofy);
    float fx2 = v2.x - static_cast<float>(ofx);
    float fy2 = v2.y - static_cast<float>(ofy);

    int minX = static_cast<int>(std::floor(std::min({fx0, fx1, fx2})));
    int maxX = static_cast<int>(std::ceil(std::max({fx0, fx1, fx2})));
    int minY = static_cast<int>(std::floor(std::min({fy0, fy1, fy2})));
    int maxY = static_cast<int>(std::ceil(std::max({fy0, fy1, fy2})));

    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);
    maxX = clampInt(maxX, ctx.scissor.x0, ctx.scissor.x1);
    minY = clampInt(minY, ctx.scissor.y0, ctx.scissor.y1);
    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);
    if (raster.firstRow(minY) > raster.lastRow(maxY))
        return;
    const PixelPipeline pipe = MakePixelPipeline(state, raster);
    const TextureSampler sampler = state.prim.tme ? MakeTextureSampler(state, *raster.cache, raster.clut) : TextureSampler{};

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Each weight is linear in px along a row. Solving the three edge tests in double, widened by more than
    // the float evaluation can be off, bounds the columns worth testing; the exact per-pixel test below still
    // decides coverage, so the drawn pixels are unchanged while most of the bounding box is skipped.
    struct EdgeBound
    {
        double a = 0.0;   // weight change per pixel
        double b = 0.0;   // weight at px = 0 for the current row
        double err = 0.0; // bound on the float evaluation error of the weight
    };
    const double scale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
    const double extentX = static_cast<double>(std::max(std::fabs(static_cast<double>(minX) - fx2), std::fabs(static_cast<double>(maxX) + 1.0 - fx2)));
    auto rowEdge = [&](double A, double B, double py) -> EdgeBound
    {
        const double C = B * (py - fy2);
        EdgeBound edge;
        edge.a = A * scale;
        edge.b = (C - A * fx2) * scale;
        edge.err = (std::fabs(A) * extentX + std::fabs(C) + 1.0) * 1.0e-6 * std::fabs(scale) + 1.0e-6;
        return edge;
    };
    // Narrows [lo, hi] to the columns where a*px + b >= -eps could hold, px = x + 0.5.
    auto clipToEdge = [&](const EdgeBound &edge, int &lo, int &hi)
    {
        const double threshold = -static_cast<double>(kEdgeEpsilon) - edge.err - edge.b;
        if (std::fabs(edge.a) < 1.0e-12)
        {
            if (threshold > 0.0)
                hi = lo - 1;
            return;
        }
        const double boundary = threshold / edge.a - 0.5;
        if (!(std::fabs(boundary) < 1.0e9))
        {
            // Beyond any column: the whole row is on one side of this edge.
            if ((edge.a > 0.0) == (boundary > 0.0))
                hi = lo - 1;
            return;
        }
        const double margin = 2.0;
        if (edge.a > 0.0)
            lo = std::max(lo, static_cast<int>(std::floor(boundary - margin)));
        else
            hi = std::min(hi, static_cast<int>(std::ceil(boundary + margin)));
    };

    uint64_t insidePixels = 0u;
    uint64_t writtenPixels = 0u;
    uint64_t testedPixels = 0u;
    for (int y = raster.firstRow(minY); y <= raster.lastRow(maxY); ++y)
    {
        float py = static_cast<float>(y) + 0.5f;
        int spanX0 = minX;
        int spanX1 = maxX;
        {
            const double pyd = static_cast<double>(py);
            const EdgeBound e0 = rowEdge(static_cast<double>(fy1 - fy2), static_cast<double>(fx2 - fx1), pyd);
            const EdgeBound e1 = rowEdge(static_cast<double>(fy2 - fy0), static_cast<double>(fx0 - fx2), pyd);
            EdgeBound e2;
            e2.a = -(e0.a + e1.a);
            e2.b = 1.0 - e0.b - e1.b;
            e2.err = e0.err + e1.err + 1.0e-6;
            clipToEdge(e0, spanX0, spanX1);
            clipToEdge(e1, spanX0, spanX1);
            clipToEdge(e2, spanX0, spanX1);
        }
        if (spanX0 > spanX1)
            continue;
        testedPixels += static_cast<uint64_t>(spanX1 - spanX0 + 1);
        if (raster.batched && state.prim.tme)
        {
            // Pixel by pixel, every texel waits on its own interpolation, division and fetch, and the write
            // waits on the texel: one long dependency chain per pixel. Running each stage over a chunk of the
            // row lets independent pixels overlap. Batched primitives never sample anything their batch's
            // writes change, so sampling a chunk before writing it reads the same texels, in the same order.
            constexpr int kChunk = 32;
            int xs[kChunk];
            float w0s[kChunk];
            float w1s[kChunk];
            float w2s[kChunk];
            uint32_t texels[kChunk];
            TextureAxis axesU[kChunk];
            TextureAxis axesV[kChunk];
            for (int chunkX = spanX0; chunkX <= spanX1; chunkX += kChunk)
            {
                const int chunkEnd = std::min(spanX1, chunkX + kChunk - 1);
                int count = 0;
                for (int x = chunkX; x <= chunkEnd; ++x)
                {
                    float px = static_cast<float>(x) + 0.5f;
                    float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
                    float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
                    float w2 = 1.0f - w0 - w1;
                    xs[count] = x;
                    w0s[count] = w0;
                    w1s[count] = w1;
                    w2s[count] = w2;
                    count += (w0 < -kEdgeEpsilon || w1 < -kEdgeEpsilon || w2 < -kEdgeEpsilon) ? 0 : 1;
                }
                insidePixels += static_cast<uint64_t>(count);
                // Texel coordinates exactly as SampleTexture derives them.
                const float texWf = static_cast<float>(sampler.texW);
                const float texHf = static_cast<float>(sampler.texH);
                for (int i = 0; i < count; ++i)
                {
                    const float w0 = w0s[i], w1 = w1s[i], w2 = w2s[i];
                    float texUf, texVf;
                    if (state.prim.fst)
                    {
                        const uint16_t iu = static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2);
                        const uint16_t iv = static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2);
                        texUf = static_cast<float>(iu) / 16.0f;
                        texVf = static_cast<float>(iv) / 16.0f;
                    }
                    else
                    {
                        const float is = v0.s * w0 + v1.s * w1 + v2.s * w2;
                        const float it = v0.t * w0 + v1.t * w1 + v2.t * w2;
                        const float iq = v0.q * w0 + v1.q * w1 + v2.q * w2;
                        const float invQ = 1.0f / fabsQ(iq);
                        texUf = is * invQ * texWf;
                        texVf = it * invQ * texHf;
                    }
                    axesU[i] = PrepareTextureAxis(texUf, sampler.texW, sampler.wrapU, sampler.minU, sampler.maxU, sampler.linear);
                    axesV[i] = PrepareTextureAxis(texVf, sampler.texH, sampler.wrapV, sampler.minV, sampler.maxV, sampler.linear);
                }
                for (int i = 0; i < count; ++i)
                {
                    raster.beginSample(y, xs[i]);
                    texels[i] = SampleTextureAxes(sampler, axesU[i], axesV[i]);
                    raster.sampled(y, xs[i]);
                }
                auto writeChunk = [&](auto frameFormat, auto depthFormat)
                {
                constexpr uint32_t kFrame = decltype(frameFormat)::value;
                constexpr uint32_t kDepth = decltype(depthFormat)::value;
                constexpr bool staged = kFrame != kAnyTarget && kDepth != kAnyTarget;
                SpanPixels span;
                span.count = 0;
                for (int i = 0; i < count; ++i)
                {
                    const float w0 = w0s[i], w1 = w1s[i], w2 = w2s[i];
                    const double z = v0.z * w0 + v1.z * w1 + v2.z * w2;
                    uint8_t r, g, b, a;
                    if (state.prim.iip)
                    {
                        r = clampU8(static_cast<int>(v0.r * w0 + v1.r * w1 + v2.r * w2));
                        g = clampU8(static_cast<int>(v0.g * w0 + v1.g * w1 + v2.g * w2));
                        b = clampU8(static_cast<int>(v0.b * w0 + v1.b * w1 + v2.b * w2));
                        a = clampU8(static_cast<int>(v0.a * w0 + v1.a * w1 + v2.a * w2));
                    }
                    else
                    {
                        r = v2.r;
                        g = v2.g;
                        b = v2.b;
                        a = v2.a;
                    }
                    const uint32_t texel = texels[i];
                    const TextureCombineResult color = combineTexture(ctx.tex0, r, g, b, a,
                                                                      static_cast<uint8_t>(texel & 0xFF), static_cast<uint8_t>((texel >> 8) & 0xFF),
                                                                      static_cast<uint8_t>((texel >> 16) & 0xFF), static_cast<uint8_t>((texel >> 24) & 0xFF));
                    const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
                    if constexpr (staged)
                    {
                        const int k = span.count++;
                        span.x[k] = xs[i];
                        span.z[k] = static_cast<int>(static_cast<u32>(z + 0.5));
                        span.r[k] = color.r;
                        span.g[k] = color.g;
                        span.b[k] = color.b;
                        span.a[k] = color.a;
                        span.fog[k] = fog;
                    }
                    else
                    {
                        writtenPixels += WritePixelFor<kFrame, kDepth>(pipe, xs[i], y, static_cast<u32>(z + 0.5), color.r, color.g, color.b,
                                                                       color.a, fog) ? 1u : 0u;
                    }
                }
                if constexpr (staged)
                    writtenPixels += WriteSpanFor<kFrame, kDepth>(pipe, y, span);
                };
                dispatchTargetFormats(pipe.fpsm, pipe.zpsm, writeChunk);
            }
            continue;
        }
        for (int x = spanX0; x <= spanX1; ++x)
        {
            float px = static_cast<float>(x) + 0.5f;

            float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
            float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
            float w2 = 1.0f - w0 - w1;

            if (w0 < -kEdgeEpsilon || w1 < -kEdgeEpsilon || w2 < -kEdgeEpsilon)
                continue;
            ++insidePixels;

            double z = v0.z * w0 + v1.z * w1 + v2.z * w2;

            uint8_t r, g, b, a;
            if (state.prim.iip)
            {
                r = clampU8(static_cast<int>(v0.r * w0 + v1.r * w1 + v2.r * w2));
                g = clampU8(static_cast<int>(v0.g * w0 + v1.g * w1 + v2.g * w2));
                b = clampU8(static_cast<int>(v0.b * w0 + v1.b * w1 + v2.b * w2));
                a = clampU8(static_cast<int>(v0.a * w0 + v1.a * w1 + v2.a * w2));
            }
            else
            {
                r = v2.r;
                g = v2.g;
                b = v2.b;
                a = v2.a;
            }

            if (state.prim.tme)
            {
                float is, it, iq;
                uint16_t iu, iv;
                if (state.prim.fst)
                {
                    iu = static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2);
                    iv = static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2);
                    is = 0.0f;
                    it = 0.0f;
                    iq = 1.0f;
                }
                else
                {
                    // The GS DDA interpolates the homogeneous S, T and Q
                    // values. Texel coordinates are calculated from S/Q and
                    // T/Q only after interpolation.
                    is = v0.s * w0 + v1.s * w1 + v2.s * w2;
                    it = v0.t * w0 + v1.t * w1 + v2.t * w2;
                    iq = v0.q * w0 + v1.q * w1 + v2.q * w2;
                    iu = 0;
                    iv = 0;
                }

                raster.beginSample(y, x);
                uint32_t texel = SampleTexture(sampler, is, it, iq, iu, iv);
                raster.sampled(y, x);

                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const auto &tex = ctx.tex0;
                const uint8_t shadeR = r;
                const uint8_t shadeG = g;
                const uint8_t shadeB = b;
                const uint8_t shadeA = a;
                const TextureCombineResult color = combineTexture(tex, shadeR, shadeG, shadeB, shadeA, tr, tg, tb, ta);

                r = color.r;
                g = color.g;
                b = color.b;
                a = color.a;
            }

            const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
            writtenPixels += WritePixel(pipe, x, y, static_cast<u32>(z + 0.5), r, g, b, a, fog) ? 1u : 0u;
        }
    }
    if (raster.stats)
    {
        // Pixels the edge test ran on, after the per-row column bounds.
        const uint64_t box = testedPixels;
        raster.stats->boxPixels += box;
        raster.stats->insidePixels += insidePixels;
        raster.stats->writtenPixels += writtenPixels;
        if (state.prim.tme)
            raster.stats->texSamples += insidePixels;
        if (static_cast<uint64_t>(maxY - minY + 1) * static_cast<uint64_t>(maxX - minX + 1) >= 65536u)
        {
            raster.stats->bigBoxPixels += box;
            raster.stats->bigInsidePixels += insidePixels;
        }
    }
}

void GSCpuBackend::DrawLine(const GSPrimitiveBatch &batch, const RasterContext &raster)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;
    const PixelPipeline pipe = MakePixelPipeline(state, raster);

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;

    int dx = std::abs(x1 - x0);
    int dy = -std::abs(y1 - y0);
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    int totalSteps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
    if (totalSteps == 0)
        totalSteps = 1;
    int step = 0;

    for (;;)
    {
        float t = static_cast<float>(step) / static_cast<float>(totalSteps);
        uint8_t r, g, b, a;
        if (state.prim.iip)
        {
            r = clampU8(static_cast<int>(v0.r + (v1.r - v0.r) * t));
            g = clampU8(static_cast<int>(v0.g + (v1.g - v0.g) * t));
            b = clampU8(static_cast<int>(v0.b + (v1.b - v0.b) * t));
            a = clampU8(static_cast<int>(v0.a + (v1.a - v0.a) * t));
        }
        else
        {
            r = v1.r;
            g = v1.g;
            b = v1.b;
            a = v1.a;
        }

        double z = (v0.z + (v1.z - v0.z) * t);
        const uint8_t fog = clampU8(static_cast<int>(v0.fog + (v1.fog - v0.fog) * t));
        if (raster.ownsRow(y0))
            WritePixel(pipe, x0, y0, static_cast<u32>(z), r, g, b, a, fog);

        if (x0 == x1 && y0 == y1)
            break;

        int e2 = 2 * err;
        if (e2 >= dy)
        {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx)
        {
            err += dx;
            y0 += sy;
        }
        ++step;
    }
}

namespace
{
    // Movie presentation fallback. Musashi's movie player uploads the decoded picture macroblock by macroblock
    // (16x16, PSMCT32, DBW=8) to the GS but never programs PMODE/DISPFB/DISPLAY: the emulator's boot-default
    // display (FBW 10, 640 px) then reads the 512 px wide picture with the wrong stride and shears it. While the
    // game has not programmed the display, the last large host->local upload is presented instead.
    std::atomic<bool> g_screenUploadValid{false};
    std::atomic<uint32_t> g_screenUploadDbp{0u};
    std::atomic<uint32_t> g_screenUploadDbw{0u};
    std::atomic<uint32_t> g_screenUploadPsm{0u};
    std::atomic<uint32_t> g_screenUploadWidth{0u};
    std::atomic<uint32_t> g_screenUploadHeight{0u};
    std::atomic<bool> g_displayProgrammed{false};
    std::atomic<int64_t> g_screenUploadLastMs{0};
}

void GSCpuBackend::BeginTransferNow(const GSTransferCommand &command)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    evLog("X dir=%u dbp=%u dbw=%u psm=%u sbp=%u size=%ux%u", command.direction, command.bitbltbuf.dbp,
          command.bitbltbuf.dbw, command.bitbltbuf.dpsm, command.bitbltbuf.sbp, command.trxreg.rrw, command.trxreg.rrh);
    {
        static const bool perfLogXfer = []() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }();
        struct XferStat
        {
            uint32_t dir = 0, dbp = 0, dbw = 0, psm = 0, count = 0, maxX = 0, maxY = 0, sbp = 0;
        };
        static XferStat s_stats[24];
        static uint32_t s_statCount = 0u;
        static uint32_t s_xferSeen = 0u;
        if (perfLogXfer && g_displayProgrammed.load(std::memory_order_relaxed))
        {
            const uint32_t dir = command.direction;
            const uint32_t dbp = command.bitbltbuf.dbp;
            const uint32_t sbp = dir == 0u ? 0u : command.bitbltbuf.sbp;
            XferStat *hit = nullptr;
            for (uint32_t k = 0; k < s_statCount; ++k)
                if (s_stats[k].dir == dir && s_stats[k].dbp == dbp && s_stats[k].dbw == command.bitbltbuf.dbw &&
                    s_stats[k].psm == command.bitbltbuf.dpsm && s_stats[k].sbp == sbp)
                {
                    hit = &s_stats[k];
                    break;
                }
            if (!hit && s_statCount < 24u)
            {
                hit = &s_stats[s_statCount++];
                hit->dir = dir;
                hit->dbp = dbp;
                hit->dbw = command.bitbltbuf.dbw;
                hit->psm = command.bitbltbuf.dpsm;
                hit->sbp = sbp;
            }
            if (hit)
            {
                ++hit->count;
                hit->maxX = std::max<uint32_t>(hit->maxX, static_cast<uint32_t>(command.trxpos.dsax) + command.trxreg.rrw);
                hit->maxY = std::max<uint32_t>(hit->maxY, static_cast<uint32_t>(command.trxpos.dsay) + command.trxreg.rrh);
            }
            if ((++s_xferSeen % 100u) == 0u)
            {
                for (uint32_t k = 0; k < s_statCount; ++k)
                    std::fprintf(stderr, "[gsxfer] total=%u dir=%u dbp=%u dbw=%u psm=%u sbp=%u count=%u extent=%ux%u\n", s_xferSeen,
                                 s_stats[k].dir, s_stats[k].dbp, s_stats[k].dbw, s_stats[k].psm, s_stats[k].sbp, s_stats[k].count,
                                 s_stats[k].maxX, s_stats[k].maxY);
            }
        }
    }
    if (command.direction == 0u && command.bitbltbuf.dpsm == GS_PSM_CT32 && command.bitbltbuf.dbw != 0u)
    {
        static uint32_t s_trackDbp = 0xFFFFFFFFu;
        static uint32_t s_trackDbw = 0u;
        static uint32_t s_trackW = 0u;
        static uint32_t s_trackH = 0u;
        const uint32_t dbp = command.bitbltbuf.dbp;
        const uint32_t dbw = command.bitbltbuf.dbw;
        if (dbp != s_trackDbp || dbw != s_trackDbw)
        {
            s_trackDbp = dbp;
            s_trackDbw = dbw;
            s_trackW = 0u;
            s_trackH = 0u;
        }
        s_trackW = std::max<uint32_t>(s_trackW, static_cast<uint32_t>(command.trxpos.dsax) + command.trxreg.rrw);
        s_trackH = std::max<uint32_t>(s_trackH, static_cast<uint32_t>(command.trxpos.dsay) + command.trxreg.rrh);
        if (s_trackW >= 384u && s_trackH >= 224u && s_trackW <= dbw * 64u && s_trackW <= kHostFrameWidth &&
            s_trackH <= kHostFrameHeight && (dbp % 32u) == 0u)
        {
            g_screenUploadDbp.store(dbp, std::memory_order_relaxed);
            g_screenUploadDbw.store(dbw, std::memory_order_relaxed);
            g_screenUploadPsm.store(static_cast<uint32_t>(command.bitbltbuf.dpsm), std::memory_order_relaxed);
            g_screenUploadWidth.store(s_trackW, std::memory_order_relaxed);
            g_screenUploadHeight.store(s_trackH, std::memory_order_relaxed);
            g_screenUploadLastMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count(),
                                       std::memory_order_relaxed);
            const bool wasValid = g_screenUploadValid.exchange(true, std::memory_order_release);
            static const bool perfLog = []() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }();
            static uint32_t s_published = 0u;
            if (perfLog && (!wasValid || s_published < 3u))
            {
                std::fprintf(stderr, "[moviedisp] upload candidate dbp=%u dbw=%u size=%ux%u (valid before=%d)\n",
                             dbp, dbw, s_trackW, s_trackH, wasValid ? 1 : 0);
                ++s_published;
            }
        }
    }
    {
        static const bool upLog = std::getenv("PS2X_UPLOAD_LOG") != nullptr;
        static uint32_t s_n = 0u;
        if (upLog && command.bitbltbuf.dbp >= 10000u && command.bitbltbuf.dbp < 14400u && s_n < 120u)
        {
            ++s_n;
            std::fprintf(stderr, "[upbegin] dir=%u dbp=%u dbw=%u psm=%u pos=(%u,%u) size=%ux%u prevLeft=%u\n", command.direction,
                         command.bitbltbuf.dbp, command.bitbltbuf.dbw, command.bitbltbuf.dpsm, command.trxpos.dsax,
                         command.trxpos.dsay, command.trxreg.rrw, command.trxreg.rrh,
                         m_transferState.totalPixels - std::min(m_transferState.totalPixels, m_transferState.copiedPixels));
        }
    }
    {
        // Only the transfer's own rectangles need GPU work on them to be finished.
        std::bitset<512> reads, writes;
        const uint32_t w = command.trxreg.rrw, h = command.trxreg.rrh;
        if (w != 0u && h != 0u)
        {
            const GSBitBltBuf &b = command.bitbltbuf;
            // Host->local writes nothing here: UploadImageNow writes (and waits, or goes to the GPU) itself.
            if (command.direction == 2u)
                writes = spanMask(pageSpan(b.dbp, std::max<uint32_t>(b.dbw, 1u), b.dpsm, command.trxpos.dsax, command.trxpos.dsay,
                                           command.trxpos.dsax + w - 1u, command.trxpos.dsay + h - 1u));
            if (command.direction == 1u || command.direction == 2u)
                reads = spanMask(pageSpan(b.sbp, std::max<uint32_t>(b.sbw, 1u), b.spsm, command.trxpos.ssax, command.trxpos.ssay,
                                          command.trxpos.ssax + w - 1u, command.trxpos.ssay + h - 1u));
        }
        FlushPendingForUnlocked(FlushReason::Transfer, reads, writes);
    }
    m_transfer = command;
    m_transferState.x = command.trxpos.dsax;
    m_transferState.y = command.trxpos.dsay;
    m_transferState.totalPixels = static_cast<uint32_t>(command.trxreg.rrw) * static_cast<uint32_t>(command.trxreg.rrh);
    m_transferState.copiedPixels = 0u;
    m_transferState.direction = command.direction;
    m_transferState.localToHostPendingBytes = 0u;
    m_uploadCarryBytes = 0u;

    if (command.direction == 2u)
        PerformLocalToLocalTransfer();
    else if (command.direction == 1u)
        PerformLocalToHostTransfer();
}

void GSCpuBackend::UploadImageNow(const uint8_t *data, uint32_t sizeBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    bool gpuUpload = false;
    std::bitset<512> gpuUploadPages;
    {
        std::bitset<512> writes;
        const GSTransferCommand &command = m_transfer;
        if (command.trxreg.rrw != 0u && command.trxreg.rrh != 0u)
        {
            const GSBitBltBuf &b = command.bitbltbuf;
            writes = spanMask(pageSpan(b.dbp, std::max<uint32_t>(b.dbw, 1u), b.dpsm, command.trxpos.dsax, command.trxpos.dsay,
                                       command.trxpos.dsax + command.trxreg.rrw - 1u, command.trxpos.dsay + command.trxreg.rrh - 1u));
        }
        else
        {
            writes.set();
        }
        if (!m_pending.empty())
            FlushPendingAsyncUnlocked(FlushReason::Transfer);
        if (!CanSkipGpuWaitUnlocked({}, writes))
        {
            // GPU batches in flight sample (or draw) what this upload overwrites. Rather than wait for
            // them, queue the upload behind them on the GPU; the pages count as GPU-written until then.
            gpuUpload = m_gpuInFlight && !m_inflight.active && stripGroup().prims.empty() && m_transferState.direction == 0u;
            if (gpuUpload)
                gpuUploadPages = writes;
            else
            {
                GpuWaitReason why(static_cast<int>(FlushReason::Transfer));
                WaitInFlightUnlocked();
            }
        }
    }
    {
        static const bool upLog = std::getenv("PS2X_UPLOAD_LOG") != nullptr;
        if (upLog)
        {
            static uint32_t s_drop = 0u, s_n = 0u;
            const bool dropped = !data || sizeBytes == 0u || !m_vram || m_transferState.direction != 0u ||
                                 m_transfer.trxreg.rrw == 0u || m_transfer.trxreg.rrh == 0u || m_transferState.totalPixels == 0u;
            if (dropped && s_drop < 60u)
            {
                ++s_drop;
                std::fprintf(stderr, "[updrop] %u bytes dropped: dir=%u total=%u copied=%u last dbp=%u size=%ux%u\n", sizeBytes,
                             m_transferState.direction, m_transferState.totalPixels, m_transferState.copiedPixels,
                             m_transfer.bitbltbuf.dbp, m_transfer.trxreg.rrw, m_transfer.trxreg.rrh);
            }
            else if (!dropped && m_transfer.bitbltbuf.dbp >= 10000u && m_transfer.bitbltbuf.dbp < 14400u && s_n < 200u)
            {
                ++s_n;
                std::fprintf(stderr, "[updata] dbp=%u %u bytes copied=%u/%u\n", m_transfer.bitbltbuf.dbp, sizeBytes,
                             m_transferState.copiedPixels, m_transferState.totalPixels);
            }
        }
    }
    if (!data || sizeBytes == 0u || !m_vram || m_transferState.direction != 0u)
        return;
    if (m_transfer.trxreg.rrw == 0u || m_transfer.trxreg.rrh == 0u || m_transferState.totalPixels == 0u)
        return;

    const uint32_t dbp = m_transfer.bitbltbuf.dbp;
    const uint32_t dbw = std::max<uint32_t>(m_transfer.bitbltbuf.dbw, 1u);
    const uint8_t dpsm = m_transfer.bitbltbuf.dpsm;
    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t dsax = m_transfer.trxpos.dsax;
    uint32_t offset = 0u;
    // GPU upload: the pixel values in transfer order, written by the GPU after the batches before them.
    const uint32_t gpuStartPixel = m_transferState.copiedPixels;
    thread_local std::vector<uint32_t> gpuValues;
    gpuValues.clear();
    auto writePixel = [&](uint32_t x, uint32_t y, uint32_t value)
    {
        if (gpuUpload)
            gpuValues.push_back(value);
        else
            WriteVramUnlocked(dpsm, dbp, dbw, x, y, value);
    };
    struct GpuUploadFlush
    {
        std::function<void()> fn;
        ~GpuUploadFlush() { fn(); }
    } gpuUploadFlush{[&]()
                     {
                         if (!gpuUpload || gpuValues.empty())
                             return;
                         m_metal->Upload(dbp, dbw, dpsm, dsax, m_transfer.trxpos.dsay, rrw, gpuStartPixel, gpuValues);
                         m_gpuWritePages |= gpuUploadPages;
                         GpuUploadRec rec;
                         rec.dbp = dbp;
                         rec.dbw = dbw;
                         rec.psm = dpsm;
                         rec.dsax = dsax;
                         rec.dsay = m_transfer.trxpos.dsay;
                         rec.rrw = rrw;
                         rec.start = gpuStartPixel;
                         rec.values = gpuValues;
                         rec.pages = gpuUploadPages;
                         m_gpuUploads.push_back(std::move(rec));
                         m_texturePageCache.Invalidate();
                     }};
    // Track the column/row of copiedPixels incrementally; a divide per uploaded pixel showed up in movie playback.
    uint32_t column = m_transferState.copiedPixels % rrw;
    uint32_t row = m_transferState.copiedPixels / rrw;

    auto advancePixel = [&](uint32_t count)
    {
        const uint32_t totalPixels = m_transferState.totalPixels;
        m_transferState.copiedPixels =
            std::min<uint32_t>(totalPixels, m_transferState.copiedPixels + count);

        if (m_transferState.copiedPixels >= totalPixels)
        {
            m_transferState.direction = 3u;
            m_transferState.totalPixels = 0u;
            return;
        }

        column += count;
        while (column >= rrw)
        {
            column -= rrw;
            ++row;
        }
        m_transferState.x = dsax + column;
        m_transferState.y = m_transfer.trxpos.dsay + row;
    };

    uint32_t bytesPerPixel = 0u;
    switch (dpsm)
    {
    case GS_PSM_CT32:
    case GS_PSM_Z32:
        bytesPerPixel = 4u;
        break;
    case GS_PSM_CT24:
    case GS_PSM_Z24:
        bytesPerPixel = 3u;
        break;
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
    case GS_PSM_Z16:
    case GS_PSM_Z16S:
        bytesPerPixel = 2u;
        break;
    default:
        break;
    }

    if (bytesPerPixel != 0u)
    {
        auto writeDirectPixel = [&](const uint8_t *bytes)
        {
            uint32_t value = 0u;
            std::memcpy(&value, bytes, bytesPerPixel);
            writePixel(m_transferState.x, m_transferState.y, value);
            advancePixel(1u);
        };

        if (m_uploadCarryBytes != 0u)
        {
            const uint32_t take = std::min<uint32_t>(bytesPerPixel - m_uploadCarryBytes, sizeBytes);
            std::memcpy(m_uploadCarry.data() + m_uploadCarryBytes, data, take);
            m_uploadCarryBytes += take;
            offset = take;
            if (m_uploadCarryBytes < bytesPerPixel)
                return;
            m_uploadCarryBytes = 0u;
            writeDirectPixel(m_uploadCarry.data());
        }

        while (m_transferState.direction == 0u && sizeBytes - offset >= bytesPerPixel)
        {
            writeDirectPixel(data + offset);
            offset += bytesPerPixel;
        }

        if (m_transferState.direction == 0u && offset < sizeBytes)
        {
            m_uploadCarryBytes = sizeBytes - offset;
            std::memcpy(m_uploadCarry.data(), data + offset, m_uploadCarryBytes);
        }
        return;
    }

    while (offset < sizeBytes && m_transferState.direction == 0u)
    {
        switch (dpsm)
        {
        case GS_PSM_T8:
        case GS_PSM_T8H:
            writePixel(m_transferState.x, m_transferState.y, data[offset++]);
            advancePixel(1u);
            break;
        case GS_PSM_T4:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
        {
            const uint8_t packed = data[offset++];
            const uint32_t firstPixel = m_transferState.copiedPixels;
            writePixel(dsax + column, m_transfer.trxpos.dsay + row, packed & 0x0Fu);
            if (firstPixel + 1u < m_transferState.totalPixels)
            {
                const bool wraps = column + 1u >= rrw;
                writePixel(dsax + (wraps ? column + 1u - rrw : column + 1u), m_transfer.trxpos.dsay + (wraps ? row + 1u : row),
                           (packed >> 4u) & 0x0Fu);
            }
            advancePixel(std::min<uint32_t>(2u, m_transferState.totalPixels - firstPixel));
            break;
        }
        default:
            return;
        }
    }
}

void GSCpuBackend::PerformLocalToLocalTransfer()
{
    if (!m_vram)
        return;

    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t rrh = m_transfer.trxreg.rrh;
    const uint32_t total = rrw * rrh;
    if (total == 0u)
    {
        m_transferState.direction = 3u;
        return;
    }

    for (uint32_t pixel = 0; pixel < total; ++pixel)
    {
        uint32_t x = pixel % rrw;
        uint32_t y = pixel / rrw;
        if ((m_transfer.trxpos.dir & 0x2u) != 0u)
            x = rrw - x - 1u;
        if ((m_transfer.trxpos.dir & 0x1u) != 0u)
            y = rrh - y - 1u;

        const uint32_t value = ReadVramUnlocked(m_transfer.bitbltbuf.spsm,
                                                m_transfer.bitbltbuf.sbp,
                                                std::max<uint32_t>(m_transfer.bitbltbuf.sbw, 1u),
                                                x + m_transfer.trxpos.ssax,
                                                y + m_transfer.trxpos.ssay);
        WriteVramUnlocked(m_transfer.bitbltbuf.dpsm,
                          m_transfer.bitbltbuf.dbp,
                          std::max<uint32_t>(m_transfer.bitbltbuf.dbw, 1u),
                          x + m_transfer.trxpos.dsax,
                          y + m_transfer.trxpos.dsay,
                          value);
    }

    m_transferState.copiedPixels = total;
    m_transferState.direction = 3u;
}

void GSCpuBackend::PerformLocalToHostTransfer()
{
    m_localToHostBuffer.clear();
    m_localToHostReadPos = 0u;
    if (!m_vram)
        return;

    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t rrh = m_transfer.trxreg.rrh;
    const uint32_t sbw = std::max<uint32_t>(m_transfer.bitbltbuf.sbw, 1u);
    const uint8_t spsm = m_transfer.bitbltbuf.spsm;
    const uint32_t bpp = static_cast<uint32_t>(GSMem::BitsPerPixel(static_cast<GSMem::PixelStorageMode>(spsm)));
    const uint32_t total = rrw * rrh;
    m_localToHostBuffer.reserve((static_cast<size_t>(total) * bpp + 7u) / 8u);

    for (uint32_t pixel = 0u; pixel < total; ++pixel)
    {
        const uint32_t x = pixel % rrw;
        const uint32_t y = pixel / rrw;
        const uint32_t value = ReadVramUnlocked(spsm,
                                                m_transfer.bitbltbuf.sbp,
                                                sbw,
                                                x + m_transfer.trxpos.ssax,
                                                y + m_transfer.trxpos.ssay);
        switch (bpp)
        {
        case 32:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 16u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 24u));
            break;
        case 24:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 16u));
            break;
        case 16:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            break;
        case 8:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            break;
        case 4:
        {
            if ((pixel & 1u) != 0u)
                break;
            uint32_t next = 0u;
            if (pixel + 1u < total)
            {
                const uint32_t nextPixel = pixel + 1u;
                const uint32_t nextX = nextPixel % rrw;
                const uint32_t nextY = nextPixel / rrw;
                next = ReadVramUnlocked(spsm, m_transfer.bitbltbuf.sbp, sbw,
                                        nextX + m_transfer.trxpos.ssax,
                                        nextY + m_transfer.trxpos.ssay);
            }
            m_localToHostBuffer.push_back(static_cast<uint8_t>((value & 0x0Fu) | ((next & 0x0Fu) << 4u)));
            break;
        }
        default:
            break;
        }
    }

    m_transferState.copiedPixels = total;
    m_transferState.localToHostPendingBytes = m_localToHostBuffer.size();
}

uint32_t GSCpuBackend::ConsumeLocalToHostBytesNow(uint8_t *dst, uint32_t maxBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Readback);
    if (!dst || maxBytes == 0u || m_localToHostReadPos >= m_localToHostBuffer.size())
        return 0u;
    const size_t count = std::min<size_t>(maxBytes, m_localToHostBuffer.size() - m_localToHostReadPos);
    std::memcpy(dst, m_localToHostBuffer.data() + m_localToHostReadPos, count);
    m_localToHostReadPos += count;
    m_transferState.localToHostPendingBytes = m_localToHostBuffer.size() - m_localToHostReadPos;
    return static_cast<uint32_t>(count);
}

bool GSCpuBackend::ClearFramebufferNow(const GSContext &context, uint32_t rgba)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const_cast<GSCpuBackend *>(this)->FlushPendingUnlocked(FlushReason::Other);
    if (!m_vram || context.frame.fbw == 0u)
        return false;

    const uint32_t x0 = context.scissor.x0;
    const uint32_t x1 = std::max<uint32_t>(x0, context.scissor.x1);
    const uint32_t y0 = context.scissor.y0;
    const uint32_t y1 = std::max<uint32_t>(y0, context.scissor.y1);
    uint8_t r = static_cast<uint8_t>(rgba);
    uint8_t g = static_cast<uint8_t>(rgba >> 8u);
    uint8_t b = static_cast<uint8_t>(rgba >> 16u);
    uint8_t a = static_cast<uint8_t>(rgba >> 24u);
    if ((context.fba & 1ull) != 0ull && context.frame.psm != GS_PSM_CT24)
        a |= 0x80u;

    const uint32_t fbp = GSInternal::framePageBaseToBlock(context.frame.fbp);
    const uint32_t fbw = std::max<uint32_t>(context.frame.fbw, 1u);
    if (context.frame.psm != GS_PSM_CT32 && context.frame.psm != GS_PSM_CT24 && context.frame.psm != GS_PSM_CT16 &&
        context.frame.psm != GS_PSM_CT16S)
        return false;
    // WriteVramUnlocked snapshots the texture cache's live page before the first write to it. A row writes
    // exactly the pages of its span and the live page keeps its bytes until then, so checking every row up
    // front is the same, and leaves the rows free to be written directly and in parallel.
    for (uint32_t y = y0; y <= y1; ++y)
    {
        uint32_t livePage = 0u;
        if (!m_texturePageCache.LivePage(livePage))
            break;
        if (spanHasPage(pageSpan(fbp, fbw, context.frame.psm, x0, y, x1, y), livePage / GSMem::TexturePageCache::kPageSize))
            m_texturePageCache.Snapshot(m_vram);
    }
    const WriteVramFunc write = m_writeVramFuncs[context.frame.psm & 0x3Fu];
    const ReadVramFunc read = m_readVramFuncs[context.frame.psm & 0x3Fu];
    const bool sixteen = context.frame.psm == GS_PSM_CT16 || context.frame.psm == GS_PSM_CT16S;
    const uint32_t mask = sixteen ? static_cast<uint16_t>(context.frame.fbmsk) : context.frame.fbmsk;
    const uint32_t source = sixteen ? encodeFramePixelPSMCT16(r, g, b, a)
                                    : static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8u) |
                                          (static_cast<uint32_t>(b) << 16u) | (static_cast<uint32_t>(a) << 24u);
    auto clearRows = [&](uint32_t first, uint32_t last)
    {
        for (uint32_t y = first; y <= last; ++y)
            for (uint32_t x = x0; x <= x1; ++x)
            {
                uint32_t pixel = source;
                if (mask != 0u)
                    pixel = (pixel & ~mask) | (read(m_vram, fbp, fbw, x, y) & mask);
                write(m_vram, fbp, fbw, x, y, sixteen ? (pixel & 0xFFFFu) : pixel);
            }
    };
    const uint64_t pixels = static_cast<uint64_t>(y1 - y0 + 1u) * static_cast<uint64_t>(x1 - x0 + 1u);
    if (pixels < kMinParallelPixels || RasterParticipants() <= 1u)
    {
        clearRows(y0, y1);
        return true;
    }
    // A pixel's bytes belong to its row alone, so rows clear independently.
    if (!m_workers || m_workers->participants() != RasterParticipants())
        m_workers = std::make_unique<RasterWorkers>(RasterParticipants());
    const uint32_t chunks = (y1 - y0) / 8u + 1u;
    m_workers->runBands(chunks, [&](uint32_t chunk)
                        { clearRows(y0 + chunk * 8u, std::min(y1, y0 + chunk * 8u + 7u)); });
    return true;
}

bool GSCpuBackend::CopyFrameToHostRgba(const GSFrameReg &frame,
                                       uint32_t width,
                                       uint32_t height,
                                       std::vector<uint8_t> &outPixels,
                                       bool preserveAlpha,
                                       bool useLocalMemoryLayout,
                                       bool frameBaseIsPages,
                                       uint32_t sourceOriginX,
                                       uint32_t sourceOriginY) const
{
    if (!m_vram || m_vramSize == 0u)
        return false;

    outPixels.assign(kHostFrameWidth * kHostFrameHeight * 4u, 0u);
    const uint32_t baseBytes = frameBaseIsPages ? frame.fbp * 8192u : frame.fbp * 256u;
    const uint32_t basePtr = frameBaseIsPages ? GSInternal::framePageBaseToBlock(frame.fbp) : frame.fbp;
    const uint32_t fbw = frame.fbw ? frame.fbw : kHostFrameWidth / 64u;
    const uint32_t bytesPerPixel = (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S) ? 2u : 4u;
    const uint32_t stride = fbw * 64u * bytesPerPixel;

    for (uint32_t y = 0; y < height; ++y)
    {
        uint8_t *dst = outPixels.data() + y * kHostFrameWidth * 4u;
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t sx = sourceOriginX + x;
            const uint32_t sy = sourceOriginY + y;
            if (frame.psm == GS_PSM_CT32 || frame.psm == GS_PSM_CT24)
            {
                uint32_t color = 0u;
                if (useLocalMemoryLayout)
                    color = ReadVramUnlocked(frame.psm, basePtr, fbw, sx, sy);
                else
                {
                    const uint32_t pixelBytes = frame.psm == GS_PSM_CT24 ? 3u : 4u;
                    const uint64_t offset = static_cast<uint64_t>(baseBytes) + static_cast<uint64_t>(sy) * stride + static_cast<uint64_t>(sx) * pixelBytes;
                    if (offset + pixelBytes > m_vramSize)
                        return false;
                    color = m_vram[offset] | (static_cast<uint32_t>(m_vram[offset + 1u]) << 8u) |
                            (static_cast<uint32_t>(m_vram[offset + 2u]) << 16u);
                    if (pixelBytes == 4u)
                        color |= static_cast<uint32_t>(m_vram[offset + 3u]) << 24u;
                }
                dst[x * 4u] = static_cast<uint8_t>(color);
                dst[x * 4u + 1u] = static_cast<uint8_t>(color >> 8u);
                dst[x * 4u + 2u] = static_cast<uint8_t>(color >> 16u);
                dst[x * 4u + 3u] = preserveAlpha && frame.psm != GS_PSM_CT24 ? static_cast<uint8_t>(color >> 24u) : 255u;
            }
            else if (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S)
            {
                uint16_t color = 0u;
                if (useLocalMemoryLayout)
                    color = static_cast<uint16_t>(ReadVramUnlocked(frame.psm, basePtr, fbw, sx, sy));
                else
                {
                    const uint64_t offset = static_cast<uint64_t>(baseBytes) + static_cast<uint64_t>(sy) * stride + static_cast<uint64_t>(sx) * 2u;
                    if (offset + 2u > m_vramSize)
                        return false;
                    std::memcpy(&color, m_vram + offset, sizeof(color));
                }
                const uint32_t r = color & 31u;
                const uint32_t g = (color >> 5u) & 31u;
                const uint32_t b = (color >> 10u) & 31u;
                dst[x * 4u] = static_cast<uint8_t>((r << 3u) | (r >> 2u));
                dst[x * 4u + 1u] = static_cast<uint8_t>((g << 3u) | (g >> 2u));
                dst[x * 4u + 2u] = static_cast<uint8_t>((b << 3u) | (b >> 2u));
                dst[x * 4u + 3u] = preserveAlpha ? ((color & 0x8000u) ? 0x80u : 0u) : 255u;
            }
            else
            {
                outPixels.clear();
                return false;
            }
        }
    }
    return true;
}

PresentationFrame GSCpuBackend::Present(const GSPresentationRequest &request)
{
    // Snapshot local memory under the backend lock, then perform the expensive
    // display conversion without holding the producer-side raster lock.
    thread_local std::vector<uint8_t> snapshot;
    GSPresentationRequest shown = request;
    bool behind = false;
    if (m_async)
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        behind = m_queueCompleted.load(std::memory_order_acquire) < m_queueSubmitted;
    }
    bool captured = false;
    {
        // The capture taken at this vblank pairs the display registers with the memory the game had
        // finished drawing by then. Live memory races the EE: between building the request and copying
        // VRAM, the game can clear the buffer DISPFB still names (it clears the next draw buffer before
        // moving DISPFB off it), which showed as a black frame every few seconds in Mana Khemia's maps.
        // Only when nothing was queued since the vblank is live memory still the vblank state, unless
        // the GS thread is behind, in which case the previous capture is the newest consistent frame.
        std::lock_guard<std::mutex> lock(m_captureMutex);
        const bool captureIsCurrent = !m_capturedVram.empty() && m_capturedDisplay.vsyncTick == request.vsyncTick;
        // GPU captures land a frame or so after their vblank: a recent one is still the newest consistent frame.
        const bool captureIsRecent = !m_capturedVram.empty() && request.vsyncTick >= m_capturedDisplay.vsyncTick &&
                                     request.vsyncTick - m_capturedDisplay.vsyncTick <= 4u;
        if (!m_capturedVram.empty() && (captureIsCurrent || behind || captureIsRecent))
        {
            snapshot = m_capturedVram;
            shown.pmode = m_capturedDisplay.pmode;
            shown.smode2 = m_capturedDisplay.smode2;
            shown.dispfb1 = m_capturedDisplay.dispfb1;
            shown.display1 = m_capturedDisplay.display1;
            shown.dispfb2 = m_capturedDisplay.dispfb2;
            shown.display2 = m_capturedDisplay.display2;
            shown.bgcolor = m_capturedDisplay.bgcolor;
            shown.vsyncTick = m_capturedDisplay.vsyncTick;
            captured = true;
        }
    }
    if (!captured)
        SnapshotVramNow(snapshot);
    if (snapshot.empty())
        return {};

    thread_local GSCpuBackend snapshotBackend;
    snapshotBackend.Initialize(snapshot.data(), static_cast<uint32_t>(snapshot.size()));
    return snapshotBackend.PresentFromLocalMemory(shown);
}

PresentationFrame GSCpuBackend::PresentFromLocalMemory(const GSPresentationRequest &request)
{
    PresentationFrame result{};
    const GSPmodeState pmode = decodePmode(request.pmode);
    evLog("PRESENT tick=%llu pmode=%llx dispfb1=%llx", static_cast<unsigned long long>(request.vsyncTick),
          static_cast<unsigned long long>(request.pmode), static_cast<unsigned long long>(request.dispfb1));
    const GSSmode2State smode2 = decodeSMode2(request.smode2);
    // In interlaced field mode (SMODE2 INT=1, FFMD=0) each field reads alternate lines of the same
    // full-height buffer and a TV shows both, so the host presents the whole buffer instead of
    // line-doubling one field, which halved the vertical resolution.
    (void)smode2;
    static const bool movieDisplay = []()
    {
        const char *value = std::getenv("PS2X_MOVIE_DISPLAY");
        return !(value != nullptr && std::strcmp(value, "off") == 0);
    }();
    // Movie frames are uploaded as image transfers straight to a buffer the display registers never point at
    // (Musashi: uploads at dbp 0, display at FBP 0x70, zero primitives). This presents that upload buffer.
    auto presentUploadFrame = [&](PresentationFrame &result) -> bool
    {
        if (!g_screenUploadValid.load(std::memory_order_acquire))
            return false;
        {
            const uint32_t srcW = g_screenUploadWidth.load(std::memory_order_relaxed);
            const uint32_t srcH = g_screenUploadHeight.load(std::memory_order_relaxed);
            GSFrameReg frame{};
            frame.fbp = g_screenUploadDbp.load(std::memory_order_relaxed) / 32u;
            frame.fbw = g_screenUploadDbw.load(std::memory_order_relaxed);
            frame.psm = static_cast<uint8_t>(g_screenUploadPsm.load(std::memory_order_relaxed));
            std::vector<uint8_t> raw;
            if (srcW != 0u && srcH != 0u && srcW <= kHostFrameWidth && srcH <= kHostFrameHeight &&
                CopyFrameToHostRgba(frame, srcW, srcH, raw, false, true, true, 0u, 0u))
            {
                result.width = kHostFrameWidth;
                result.height = srcH;
                result.pixels.assign(kHostFrameWidth * kHostFrameHeight * 4u, 0u);
                for (uint32_t y = 0; y < srcH; ++y)
                {
                    const uint8_t *srcRow = raw.data() + y * kHostFrameWidth * 4u;
                    uint8_t *dstRow = result.pixels.data() + y * kHostFrameWidth * 4u;
                    for (uint32_t x = 0; x < kHostFrameWidth; ++x)
                    {
                        const uint32_t sx = x * srcW / kHostFrameWidth;
                        std::memcpy(dstRow + x * 4u, srcRow + sx * 4u, 4u);
                    }
                }
                if ([]() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }())
                {
                    static uint32_t s_used = 0u;
                    static uint32_t s_dumped = 0u;
                    if ((s_used++ % 120u) == 0u)
                    {
                        uint64_t sumR = 0, sumG = 0, sumB = 0;
                        uint32_t maxV = 0u;
                        for (uint32_t y = 0; y < srcH; ++y)
                            for (uint32_t x = 0; x < kHostFrameWidth; ++x)
                            {
                                const uint8_t *p = result.pixels.data() + (y * kHostFrameWidth + x) * 4u;
                                sumR += p[0];
                                sumG += p[1];
                                sumB += p[2];
                                maxV = std::max<uint32_t>(maxV, std::max<uint32_t>(p[0], std::max<uint32_t>(p[1], p[2])));
                            }
                        const double n = static_cast<double>(kHostFrameWidth) * srcH;
                        std::fprintf(stderr, "[moviedisp] presenting upload fbp=%u fbw=%u src=%ux%u nonblack=%u mean_rgb=%.1f,%.1f,%.1f max=%u (use #%u)\n",
                                     frame.fbp, frame.fbw, srcW, srcH,
                                     countNonBlackPixels(result.pixels, result.width, result.height),
                                     sumR / n, sumG / n, sumB / n, maxV, s_used);
                        const char *dumpDir = std::getenv("PS2X_MOVIE_DUMP");
                        if (dumpDir != nullptr && s_dumped < 16u)
                        {
                            char name[512];
                            std::snprintf(name, sizeof(name), "%s/movie_%02u.ppm", dumpDir, s_dumped++);
                            if (FILE *f = std::fopen(name, "wb"))
                            {
                                std::fprintf(f, "P6\n%u %u\n255\n", kHostFrameWidth, srcH);
                                for (uint32_t y = 0; y < srcH; ++y)
                                    for (uint32_t x = 0; x < kHostFrameWidth; ++x)
                                        std::fwrite(result.pixels.data() + (y * kHostFrameWidth + x) * 4u, 1, 3, f);
                                std::fclose(f);
                            }
                        }
                    }
                }
                normalizePresentationAlpha(result.pixels, result.width, result.height);
                result.displayFbp = frame.fbp;
                result.sourceFbp = frame.fbp;
                return true;
            }
        }
        return false;
    };
    // Once the game has programmed the display, the upload buffer is only shown while the displayed buffer is blank,
    // image uploads are still streaming in, and it keeps following the PMODE alpha (fades).
    auto movieFallback = [&](PresentationFrame &res) -> PresentationFrame
    {
        // Opt-in safety net (PS2X_MOVIE_FALLBACK=1): the strips that copy movie frames to the display buffer used
        // to draw nothing (ZTE=0 bug), so the raw upload buffer was shown instead. It flickers with the game's
        // buffer clears, so it stays off now that the real draw path works.
        static const bool fallbackOn = std::getenv("PS2X_MOVIE_FALLBACK") != nullptr;
        if (!movieDisplay || !g_displayProgrammed.load(std::memory_order_relaxed) || res.pixels.empty())
            return res;
        if (!fallbackOn && std::getenv("PS2X_MDTL") == nullptr)
            return res;
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
        static const bool timeline = std::getenv("PS2X_MDTL") != nullptr;
        auto sampleState = [](const PresentationFrame &f) -> char
        {
            if (f.pixels.empty() || f.width == 0u || f.height == 0u)
                return '?';
            uint32_t black = 0u, white = 0u, total = 0u;
            for (uint32_t y = 0; y < f.height; y += 16u)
                for (uint32_t x = 0; x < f.width; x += 16u)
                {
                    const uint8_t *p = f.pixels.data() + (static_cast<size_t>(y) * kHostFrameWidth + x) * 4u;
                    ++total;
                    if (p[0] == 0u && p[1] == 0u && p[2] == 0u)
                        ++black;
                    else if (p[0] >= 250u && p[1] >= 250u && p[2] >= 250u)
                        ++white;
                }
            return black == total ? 'b' : (white == total ? 'W' : (white * 4u > total * 3u ? 'w' : 'p'));
        };
        const bool fresh = (nowMs - g_screenUploadLastMs.load(std::memory_order_relaxed)) <= 250;
        if (timeline)
        {
            static std::string s_normal, s_upload;
            s_normal.push_back(sampleState(res));
            char u = '-';
            if (fresh)
            {
                PresentationFrame probe{};
                u = presentUploadFrame(probe) ? sampleState(probe) : 'x';
            }
            s_upload.push_back(u);
            if (s_normal.size() >= 60u)
            {
                std::fprintf(stderr, "[mdtl] alp=%u mmod=%d bg=%llx normal=%s upload=%s\n", pmode.alp, pmode.mmod ? 1 : 0,
                             static_cast<unsigned long long>(request.bgcolor), s_normal.c_str(), s_upload.c_str());
                s_normal.clear();
                s_upload.clear();
            }
        }
        if (!fresh || !fallbackOn)
            return res;
        if (countNonBlackPixels(res.pixels, res.width, res.height) != 0u)
            return res;
        PresentationFrame up{};
        if (!presentUploadFrame(up))
            return res;
        if (pmode.mmod && pmode.alp < 255u)
        {
            const uint8_t bgR = static_cast<uint8_t>(request.bgcolor);
            const uint8_t bgG = static_cast<uint8_t>(request.bgcolor >> 8u);
            const uint8_t bgB = static_cast<uint8_t>(request.bgcolor >> 16u);
            for (size_t k = 0; k + 3 < up.pixels.size(); k += 4)
            {
                up.pixels[k + 0] = blendPresentationChannel(up.pixels[k + 0], bgR, pmode.alp);
                up.pixels[k + 1] = blendPresentationChannel(up.pixels[k + 1], bgG, pmode.alp);
                up.pixels[k + 2] = blendPresentationChannel(up.pixels[k + 2], bgB, pmode.alp);
            }
        }
        return up;
    };
    {
        constexpr uint64_t kBootDispfb = 10ull << 9;
        constexpr uint64_t kBootDisplay = (639ull << 32) | (447ull << 44);
        if (request.pmode > 1u || request.dispfb1 != kBootDispfb || request.dispfb2 != kBootDispfb ||
            request.display1 != kBootDisplay || request.display2 != kBootDisplay)
        {
            if (!g_displayProgrammed.exchange(true, std::memory_order_relaxed) && []() { const char *v = std::getenv("PS2X_PERF_LOG"); return v && v[0] == '2'; }())
                std::fprintf(stderr, "[moviedisp] display programmed: pmode=0x%llx dispfb1=0x%llx display1=0x%llx dispfb2=0x%llx display2=0x%llx\n",
                             static_cast<unsigned long long>(request.pmode), static_cast<unsigned long long>(request.dispfb1),
                             static_cast<unsigned long long>(request.display1), static_cast<unsigned long long>(request.dispfb2),
                             static_cast<unsigned long long>(request.display2));
        }
        if (movieDisplay && !g_displayProgrammed.load(std::memory_order_relaxed) && presentUploadFrame(result))
            return result;
    }
    const GSFrameReg displayFrame1 = decodeDisplayFrame(request.dispfb1);
    const GSFrameReg displayFrame2 = decodeDisplayFrame(request.dispfb2);
    const GSDisplayReadOrigin origin1 = decodeDisplayReadOrigin(request.dispfb1);
    const GSDisplayReadOrigin origin2 = decodeDisplayReadOrigin(request.dispfb2);
    uint32_t width1 = 0u, height1 = 0u, width2 = 0u, height2 = 0u;
    decodeDisplaySize(request.display1, width1, height1);
    decodeDisplaySize(request.display2, width2, height2);
    const bool valid1 = pmode.enableCrt1 && hasDisplaySetup(request.display1, displayFrame1);
    const bool valid2 = pmode.enableCrt2 && hasDisplaySetup(request.display2, displayFrame2);
    if (!valid1 && !valid2)
        return result;

    auto copySource = [&](const GSFrameReg &displayFrame,
                          const GSDisplayReadOrigin &origin,
                          uint32_t width,
                          uint32_t height,
                          bool allowPreferred,
                          bool preserveAlpha,
                          GSFrameReg &selected,
                          std::vector<uint8_t> &pixels,
                          bool &usedPreferred) -> bool
    {
        selected = displayFrame;
        pixels.clear();
        usedPreferred = false;
        if (allowPreferred && request.hasPreferredSource && request.preferredDestFbp == displayFrame.fbp &&
            (request.preferredSource.fbw != 0u || request.preferredSource.fbp != displayFrame.fbp) &&
            CopyFrameToHostRgba(request.preferredSource, width, height, pixels, preserveAlpha, true, false, 0u, 0u))
        {
            selected = request.preferredSource;
            usedPreferred = true;
        }
        if (pixels.empty() && !CopyFrameToHostRgba(displayFrame, width, height, pixels, preserveAlpha, true, true, origin.x, origin.y))
            return false;

        if (!usedPreferred && displayFrame.fbp == 0u && countNonBlackPixels(pixels, width, height) == 0u)
        {
            for (const GSFrameReg &candidate : request.contextFrames)
            {
                if (candidate.fbp == selected.fbp && candidate.fbw == selected.fbw && candidate.psm == selected.psm)
                    continue;
                std::vector<uint8_t> candidatePixels;
                if (!CopyFrameToHostRgba(candidate, width, height, candidatePixels, preserveAlpha, true, true, 0u, 0u))
                    continue;
                if (countNonBlackPixels(candidatePixels, width, height) == 0u)
                    continue;
                selected = candidate;
                pixels.swap(candidatePixels);
                break;
            }
        }
        return true;
    };

    if (valid1 && valid2)
    {
        GSFrameReg selected1{}, selected2{};
        std::vector<uint8_t> crt1, crt2;
        bool preferred1 = false, preferred2 = false;
        if (copySource(displayFrame1, origin1, width1, height1, false, true, selected1, crt1, preferred1) &&
            copySource(displayFrame2, origin2, width2, height2, false, true, selected2, crt2, preferred2))
        {
            result.width = std::max(width1, width2);
            result.height = std::max(height1, height2);
            result.pixels.assign(kHostFrameWidth * kHostFrameHeight * 4u, 0u);
            const uint8_t bgR = static_cast<uint8_t>(request.bgcolor);
            const uint8_t bgG = static_cast<uint8_t>(request.bgcolor >> 8u);
            const uint8_t bgB = static_cast<uint8_t>(request.bgcolor >> 16u);
            for (uint32_t y = 0; y < result.height; ++y)
                for (uint32_t x = 0; x < result.width; ++x)
                {
                    uint8_t *dst = result.pixels.data() + (y * kHostFrameWidth + x) * 4u;
                    dst[0] = bgR;
                    dst[1] = bgG;
                    dst[2] = bgB;
                    dst[3] = pmode.alp;
                }
            if (!pmode.slbg)
                for (uint32_t y = 0; y < height2; ++y)
                    std::memcpy(result.pixels.data() + y * kHostFrameWidth * 4u, crt2.data() + y * kHostFrameWidth * 4u, width2 * 4u);
            for (uint32_t y = 0; y < height1; ++y)
                for (uint32_t x = 0; x < width1; ++x)
                {
                    const uint8_t *src = crt1.data() + (y * kHostFrameWidth + x) * 4u;
                    uint8_t *dst = result.pixels.data() + (y * kHostFrameWidth + x) * 4u;
                    const uint32_t factor = pmode.mmod ? pmode.alp : std::min<uint32_t>(255u, static_cast<uint32_t>(src[3]) * 2u);
                    dst[0] = blendPresentationChannel(src[0], dst[0], factor);
                    dst[1] = blendPresentationChannel(src[1], dst[1], factor);
                    dst[2] = blendPresentationChannel(src[2], dst[2], factor);
                    dst[3] = pmode.amod ? dst[3] : src[3];
                }
            normalizePresentationAlpha(result.pixels, result.width, result.height);
            result.displayFbp = displayFrame1.fbp;
            result.sourceFbp = selected1.fbp;
            return movieFallback(result);
        }
    }

    const GSFrameReg &displayFrame = valid1 ? displayFrame1 : displayFrame2;
    const GSDisplayReadOrigin &origin = valid1 ? origin1 : origin2;
    result.width = valid1 ? width1 : width2;
    result.height = valid1 ? height1 : height2;
    GSFrameReg selected = displayFrame;
    if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))
        return {};
    normalizePresentationAlpha(result.pixels, result.width, result.height);
    result.displayFbp = displayFrame.fbp;
    result.sourceFbp = selected.fbp;
    return movieFallback(result);
}
