#include "gs_temporal.hpp"
#include "gs_fsr4.hpp"
#include "command_buffer.hpp"
#include "volk.h"
#include "FidelityFX/host/ffx_fsr2.h"
#include "FidelityFX/host/ffx_fsr3upscaler.h"
#include "FidelityFX/host/ffx_frameinterpolation.h"
#include "FidelityFX/host/ffx_opticalflow.h"
#include "FidelityFX/host/backends/vk/ffx_vk.h"
#include "shaders.inl"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <algorithm>
#include <unordered_map>
#include <vector>

using namespace Vulkan;

namespace GsTemporal
{
    namespace
    {
        constexpr uint32_t kW = 512, kH = 448; // the game's frame
        using Mat = std::array<double, 16>;    // columns, as the game stores it: (x, y, z, w) of screen = sum m[4 * i + k] * v[i]

        bool Invert(const Mat &a, Mat &out)
        {
            double t[4][8];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                {
                    t[r][c] = a[size_t(c * 4 + r)];
                    t[r][c + 4] = r == c;
                }
            for (int c = 0; c < 4; ++c)
            {
                int p = c;
                for (int r = c + 1; r < 4; ++r)
                    if (std::fabs(t[r][c]) > std::fabs(t[p][c]))
                        p = r;
                if (std::fabs(t[p][c]) < 1e-12)
                    return false;
                std::swap(t[p], t[c]);
                const double k = 1.0 / t[c][c];
                for (double &v : t[c])
                    v *= k;
                for (int r = 0; r < 4; ++r)
                    if (r != c)
                    {
                        const double f = t[r][c];
                        for (int i = 0; i < 8; ++i)
                            t[r][i] -= f * t[c][i];
                    }
            }
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    out[size_t(c * 4 + r)] = t[r][c + 4];
            return true;
        }
        Mat Multiply(const Mat &a, const Mat &b)
        {
            Mat o{};
            for (size_t c = 0; c < 4; ++c)
                for (size_t r = 0; r < 4; ++r)
                    for (size_t i = 0; i < 4; ++i)
                        o[c * 4 + r] += a[i * 4 + r] * b[c * 4 + i];
            return o;
        }
        float Halton(int i, int base)
        {
            float f = 1.0f, r = 0.0f;
            for (; i > 0; i /= base)
            {
                f /= float(base);
                r += f * float(i % base);
            }
            return r;
        }
        // layout: one letter per binding. b storage buffer, t texture, i storage image
        Program *MakeProgram(Device &device, const uint32_t *code, size_t size, const char *bindings, uint32_t push)
        {
            ResourceLayout l = {};
            for (uint32_t i = 0; bindings[i]; ++i)
            {
                l.sets[0].meta[i].array_size = 1;
                (bindings[i] == 'b' ? l.sets[0].storage_buffer_mask : bindings[i] == 't' ? l.sets[0].sampled_image_mask : l.sets[0].storage_image_mask) |= 1u << i;
                if (bindings[i] != 'b')
                    l.sets[0].fp_mask |= 1u << i;
            }
            l.push_constant_size = push;
            return device.request_program(code, size, &l);
        }
        int Input(int wanted) { return wanted >= 4 ? 4 : wanted >= 2 ? 2 : 1; }
        void Message(FfxMsgType type, const wchar_t *text)
        {
            std::fprintf(stderr, "[fsr] %s: %ls\n", type == FFX_MESSAGE_TYPE_ERROR ? "error" : "warning", text);
        }
    }

    struct Engine::Impl
    {
        struct Triangle
        {
            float x[3], y[3], z[3], u[3], v[3];
            uint32_t texture;
        };
        static constexpr uint32_t kPlain = ~0u;
        struct Moved
        {
            int16_t dx, dy; // 1/64 pixels, to where it was
            uint32_t z;     // 0 = nothing here
        };
        Device &device;
        ParallelGS::GSInterface &gs;
        Options want, now;

        struct Frame
        {
            ImageHandle color, depth; // the world without the HUD
            ImageHandle withHud;
            Mat camera{};
            float jx = 0.0f, jy = 0.0f;
            int ofx = 0, ofy = 0;
            bool world = false, hudKnown = false, finished = false;
            std::vector<Triangle> triangles;
        } frame[3];
        std::vector<Moved> field; // what moves by itself: where it was, at which depth
        int dirtyTop = 0, dirtyBottom = 0; // rows of `field` in use
        BufferHandle fieldBuffer;
        int building = 0, shown = 1, last = 2;
        bool haveLast = false, freshShown = false;
        std::array<Mat, 4> cameras{}; // the newest first
        int numCameras = 0;
        int phase = 0;

        Program *grab = nullptr, *motion = nullptr, *hud = nullptr, *still = nullptr;
        int S = 1; // pixels of the pictures below for one of the GS's: Options::input
        ImageHandle color, motionImage, reactive, depth;

        std::vector<uint8_t> scratch;
        FfxInterface ffx{};
        bool ffxReady = false, broken = false;
        std::unique_ptr<FfxFsr2Context> fsr2;
        std::unique_ptr<FfxFsr3UpscalerContext> fsr3;
        std::unique_ptr<Fsr4> fsr4;
        bool noFsr4 = false;
        std::unique_ptr<FfxOpticalflowContext> flow;
        std::unique_ptr<FfxFrameInterpolationContext> between;
        ImageHandle shared[2][3]; // FSR 3 upscaler's, frame generation's: last frame's depth, dilated depth, dilated motion
        ImageHandle flowVectors, flowScene, sameScene; // the last one always says "no cut": Process() knows better
        ImageHandle output, middle;
        uint32_t outW = 0, outH = 0;
        uint64_t frameId = 0;
        bool reset = true;
        int flat = 100; // pictures in a row without a world in them

        Impl(Device &d, ParallelGS::GSInterface &g) : device(d), gs(g) {}

        ImageHandle Make(uint32_t w, uint32_t h, VkFormat format)
        {
            ImageCreateInfo info = ImageCreateInfo::immutable_2d_image(w, h, format);
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;
            info.layout = ImageLayout::General;
            return device.create_image(info);
        }
        static VkFormat Format(FfxSurfaceFormat f)
        {
            switch (f)
            {
            case FFX_SURFACE_FORMAT_R32_UINT: return VK_FORMAT_R32_UINT;
            case FFX_SURFACE_FORMAT_R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
            case FFX_SURFACE_FORMAT_R16G16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
            case FFX_SURFACE_FORMAT_R16G16_SINT: return VK_FORMAT_R16G16_SINT;
            default: std::fprintf(stderr, "[fsr] format %d not expected\n", int(f)); return VK_FORMAT_R32_UINT;
            }
        }
        ImageHandle Make(const FfxCreateResourceDescription &d) { return Make(d.resourceDescription.width, d.resourceDescription.height, Format(d.resourceDescription.format)); }

        static FfxResource Res(const ImageHandle &image)
        {
            if (!image)
                return {};
            VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ci.imageType = VK_IMAGE_TYPE_2D;
            ci.format = image->get_format();
            ci.extent = {image->get_width(), image->get_height(), 1};
            ci.mipLevels = ci.arrayLayers = 1;
            ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
            return ffxGetResourceVK(reinterpret_cast<void *>(image->get_image()), ffxGetImageResourceDescriptionVK(image->get_image(), ci, FFX_RESOURCE_USAGE_UAV),
                                    nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        bool Check(FfxErrorCode e, const char *what)
        {
            if (e == FFX_OK)
                return true;
            std::fprintf(stderr, "[fsr] %s failed: 0x%x\n", what, unsigned(e));
            broken = true;
            return false;
        }

        void Drop()
        {
            if (!fsr2 && !fsr3 && !fsr4 && !flow && !between)
                return;
            device.wait_idle();
            if (fsr2)
                ffxFsr2ContextDestroy(fsr2.get());
            if (fsr3)
                ffxFsr3UpscalerContextDestroy(fsr3.get());
            if (between)
                ffxFrameInterpolationContextDestroy(between.get());
            if (flow)
                ffxOpticalflowContextDestroy(flow.get());
            fsr2.reset();
            fsr3.reset();
            fsr4.reset();
            between.reset();
            flow.reset();
        }

        bool Prepare(uint32_t w, uint32_t h)
        {
            if (broken)
                return false;
            if (!grab)
            {
                grab = MakeProgram(device, k_grab, sizeof(k_grab), "bii", 36);
                motion = MakeProgram(device, k_motion, sizeof(k_motion), "tttbtiii", 96);
                hud = MakeProgram(device, k_hud, sizeof(k_hud), "tti", 8);
                still = MakeProgram(device, k_still, sizeof(k_still), "tti", 8);
            }
            const int input = want.upscaler != Upscaler::None ? Input(want.input) : 1;
            if (!color || S != input)
            {
                Drop();
                S = input;
                haveLast = freshShown = false;
                reset = true;
                const uint32_t kW = GsTemporal::kW * uint32_t(S), kH = GsTemporal::kH * uint32_t(S);
                for (auto &f : frame)
                {
                    f.color = Make(kW, kH, VK_FORMAT_R8G8B8A8_UNORM);
                    f.depth = Make(kW, kH, VK_FORMAT_R32_SFLOAT);
                    f.withHud = Make(kW, kH, VK_FORMAT_R8G8B8A8_UNORM);
                    f.world = f.hudKnown = f.finished = false;
                }
                color = Make(kW, kH, VK_FORMAT_R8G8B8A8_UNORM);
                motionImage = Make(kW, kH, VK_FORMAT_R16G16_SFLOAT);
                reactive = Make(kW, kH, VK_FORMAT_R8G8_UNORM); // second channel: the HUD
                depth = Make(kW, kH, VK_FORMAT_R32_SFLOAT);
            }
            if (!ffxReady)
            {
                VkDeviceContext dc = {device.get_device(), device.get_physical_device(), vkGetDeviceProcAddr};
                constexpr size_t kContexts = 4;
                scratch.assign(ffxGetScratchMemorySizeVK(dc.vkPhysicalDevice, kContexts), 0);
                if (!Check(ffxGetInterfaceVK(&ffx, ffxGetDeviceVK(&dc), scratch.data(), scratch.size(), kContexts), "Vulkan interface"))
                    return false;
                ffxReady = true;
            }
            const bool same = now.upscaler == want.upscaler && now.generate == want.generate && outW == w && outH == h;
            if (same && (fsr2 || fsr3 || fsr4 || between || (want.upscaler == Upscaler::None && !want.generate)))
            {
                now = want;
                return true;
            }
            Drop();
            now = want;
            outW = w;
            outH = h;
            reset = true;
            const uint32_t kW = GsTemporal::kW * uint32_t(S), kH = GsTemporal::kH * uint32_t(S);
            const FfxDimensions2D render = {kW, kH}, display = {w, h};
            if (now.upscaler == Upscaler::Fsr2)
            {
                FfxFsr2ContextDescription d = {};
                d.flags = FFX_FSR2_ENABLE_DEPTH_INVERTED;
                d.maxRenderSize = render;
                d.displaySize = display;
                d.fpMessage = Message;
                d.backendInterface = ffx;
                fsr2 = std::make_unique<FfxFsr2Context>();
                if (!Check(ffxFsr2ContextCreate(fsr2.get(), &d), "FSR 2"))
                    return fsr2.reset(), false;
            }
            else if (now.upscaler == Upscaler::Fsr4 && !noFsr4)
            {
                fsr4 = std::make_unique<Fsr4>();
                if (!fsr4->Open(device.get_device(), device.get_physical_device(), kW, kH, w, h))
                {
                    fsr4.reset();
                    noFsr4 = true;
                }
            }
            if (now.upscaler == Upscaler::Fsr3 || (now.upscaler == Upscaler::Fsr4 && !fsr4))
            {
                FfxFsr3UpscalerContextDescription d = {};
                d.flags = FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED;
                d.maxRenderSize = render;
                d.maxUpscaleSize = display;
                d.fpMessage = Message;
                d.backendInterface = ffx;
                fsr3 = std::make_unique<FfxFsr3UpscalerContext>();
                if (!Check(ffxFsr3UpscalerContextCreate(fsr3.get(), &d), "FSR 3"))
                    return fsr3.reset(), false;
                FfxFsr3UpscalerSharedResourceDescriptions s = {};
                if (!Check(ffxFsr3UpscalerGetSharedResourceDescriptions(fsr3.get(), &s), "FSR 3"))
                    return false;
                shared[0][0] = Make(s.reconstructedPrevNearestDepth);
                shared[0][1] = Make(s.dilatedDepth);
                shared[0][2] = Make(s.dilatedMotionVectors);
            }
            if (now.upscaler != Upscaler::None)
                output = Make(w, h, VK_FORMAT_R8G8B8A8_UNORM);
            if (now.generate)
            {
                FfxOpticalflowContextDescription o = {};
                o.backendInterface = ffx;
                o.resolution = display;
                flow = std::make_unique<FfxOpticalflowContext>();
                if (!Check(ffxOpticalflowContextCreate(flow.get(), &o), "optical flow"))
                    return flow.reset(), false;
                FfxOpticalflowSharedResourceDescriptions os = {};
                if (!Check(ffxOpticalflowGetSharedResourceDescriptions(flow.get(), &os), "optical flow"))
                    return false;
                flowVectors = Make(os.opticalFlowVector);
                flowScene = Make(os.opticalFlowSCD);
                sameScene = Make(os.opticalFlowSCD);
                FfxFrameInterpolationContextDescription f = {};
                f.flags = FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED;
                f.maxRenderSize = render;
                f.displaySize = display;
                f.backBufferFormat = f.previousInterpolationSourceFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
                f.backendInterface = ffx;
                between = std::make_unique<FfxFrameInterpolationContext>();
                if (!Check(ffxFrameInterpolationContextCreate(between.get(), &f), "frame generation"))
                    return between.reset(), false;
                FfxFrameInterpolationSharedResourceDescriptions s = {};
                if (!Check(ffxFrameInterpolationGetSharedResourceDescriptions(between.get(), &s), "frame generation"))
                    return false;
                shared[1][0] = Make(s.reconstructedPrevNearestDepth);
                shared[1][1] = Make(s.dilatedDepth);
                shared[1][2] = Make(s.dilatedMotionVectors);
                middle = Make(w, h, VK_FORMAT_R8G8B8A8_UNORM);
                if (now.upscaler == Upscaler::None)
                    output = Make(w, h, VK_FORMAT_R8G8B8A8_UNORM); // a copy of the picture that can be read
            }
            std::fprintf(stderr, "[fsr] %s, frame generation %s, %ux%u\n", fsr2 ? "FSR 2" : fsr3 ? "FSR 3" : fsr4 ? fsr4->Version() : "no upscaling",
                         now.generate ? "on" : "off", w, h);
            return true;
        }

        // Finds each triangle of this frame in the last one (same texture, same place on the texture, same order) and writes down
        // the motion of those that did not just move with the camera: people, animals, doors.
        void FindMoved(const Frame &now_, const Frame &then, const Mat &toPrev)
        {
            if (field.empty())
                field.assign(size_t(kW) * kH, Moved{});
            else if (dirtyBottom > dirtyTop)
                std::fill(field.begin() + ptrdiff_t(size_t(dirtyTop) * kW), field.begin() + ptrdiff_t(size_t(dirtyBottom) * kW), Moved{});
            dirtyTop = int(kH);
            dirtyBottom = 0;
            const auto &a = now_.triangles;
            const auto &b = then.triangles;
            if (a.empty() || b.empty())
                return;
            // The last frame's triangles by texture, in their order.
            order.clear();
            for (uint32_t i = 0; i < b.size(); ++i)
                order.push_back(uint64_t(b[i].texture) << 32 | i);
            std::sort(order.begin(), order.end());
            next.clear();
            match.assign(a.size(), -1);
            constexpr float kSame = 1.0f / 512.0f;
            float plainX = 0.0f, plainY = 0.0f;
            for (size_t i = 0; i < a.size(); ++i)
            {
                const auto &t = a[i];
                auto it = next.find(t.texture);
                if (it == next.end())
                {
                    const uint32_t from = uint32_t(std::lower_bound(order.begin(), order.end(), uint64_t(t.texture) << 32) - order.begin());
                    it = next.emplace(t.texture, from).first;
                }
                if (t.texture == kPlain)
                {
                    // Outlines have no texture to go by: the triangle of the same shape, near where the ones before it went.
                    float best = 2.5f;
                    uint32_t at = 0;
                    for (uint32_t k = it->second > 8u ? it->second - 8u : 0u, n = 0; k < order.size() && n < 40u && uint32_t(order[k] >> 32) == t.texture; ++k, ++n)
                    {
                        const auto &o = b[uint32_t(order[k])];
                        const float dx = o.x[0] - t.x[0], dy = o.y[0] - t.y[0];
                        const float shape = std::max({std::fabs(o.x[1] - t.x[1] - dx), std::fabs(o.y[1] - t.y[1] - dy), std::fabs(o.x[2] - t.x[2] - dx), std::fabs(o.y[2] - t.y[2] - dy)});
                        const float c = shape + 0.1f * (std::fabs(dx - plainX) + std::fabs(dy - plainY));
                        if (c < best)
                        {
                            best = c;
                            at = k;
                        }
                    }
                    if (best < 2.5f)
                    {
                        match[i] = int32_t(uint32_t(order[at]));
                        const auto &o = b[uint32_t(order[at])];
                        plainX = o.x[0] - t.x[0];
                        plainY = o.y[0] - t.y[0];
                        it->second = at + 1;
                    }
                    else
                        it->second++;
                    continue;
                }
                for (uint32_t k = it->second, n = 0; k < order.size() && n < 96u && uint32_t(order[k] >> 32) == t.texture; ++k, ++n)
                {
                    const auto &o = b[uint32_t(order[k])];
                    float d = 0.0f;
                    for (int c = 0; c < 3; ++c)
                        d = std::max(d, std::max(std::fabs(t.u[c] - o.u[c]), std::fabs(t.v[c] - o.v[c])));
                    if (d < kSame && std::fabs(t.x[0] - o.x[0]) < 120.0f && std::fabs(t.y[0] - o.y[0]) < 120.0f)
                    {
                        match[i] = int32_t(uint32_t(order[k]));
                        it->second = k + 1;
                        break;
                    }
                }
            }
            // By groups: one that has a good part moving with the camera is scenery.
            for (size_t i = 0; i < a.size();)
            {
                size_t e = i + 1;
                while (e < a.size() && e - i < 48 && a[e].texture == a[i].texture)
                    ++e;
                int found = 0, still = 0;
                float mx = 0.0f, my = 0.0f;
                for (size_t k = i; k < e; ++k)
                {
                    if (match[k] < 0)
                        continue;
                    const auto &t = a[k];
                    const auto &o = b[size_t(match[k])];
                    ++found;
                    const double q = toPrev[3] * t.x[0] + toPrev[7] * t.y[0] + toPrev[11] * t.z[0] / 65536.0 + toPrev[15];
                    const double x = (toPrev[0] * t.x[0] + toPrev[4] * t.y[0] + toPrev[8] * t.z[0] / 65536.0 + toPrev[12]) / q;
                    const double y = (toPrev[1] * t.x[0] + toPrev[5] * t.y[0] + toPrev[9] * t.z[0] / 65536.0 + toPrev[13]) / q;
                    still += std::fabs(x - o.x[0]) < 0.35 && std::fabs(y - o.y[0]) < 0.35;
                    mx += o.x[0] - t.x[0];
                    my += o.y[0] - t.y[0];
                }
                if (found * 3 >= int(e - i) && still * 2 < found)
                {
                    mx /= float(found);
                    my /= float(found);
                    for (size_t k = i; k < e; ++k)
                    {
                        const auto &t = a[k];
                        float dx[3] = {mx, mx, mx}, dy[3] = {my, my, my};
                        if (match[k] >= 0)
                            for (int c = 0; c < 3; ++c)
                            {
                                dx[c] = b[size_t(match[k])].x[c] - t.x[c];
                                dy[c] = b[size_t(match[k])].y[c] - t.y[c];
                            }
                        Draw(t, dx, dy, now_.jx, now_.jy);
                    }
                }
                i = e;
            }
        }

        void Draw(const Triangle &t, const float *dx, const float *dy, float jx, float jy)
        {
            const float x0 = t.x[0] + jx, y0 = t.y[0] + jy, x1 = t.x[1] + jx, y1 = t.y[1] + jy, x2 = t.x[2] + jx, y2 = t.y[2] + jy;
            const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            if (std::fabs(area) < 1e-3f)
                return;
            const int l = std::max(0, int(std::floor(std::min({x0, x1, x2})))), r = std::min(int(kW) - 1, int(std::ceil(std::max({x0, x1, x2}))));
            const int u = std::max(0, int(std::floor(std::min({y0, y1, y2})))), d = std::min(int(kH) - 1, int(std::ceil(std::max({y0, y1, y2}))));
            if (l > r || u > d || (r - l) > 400 || (d - u) > 400)
                return;
            dirtyTop = std::min(dirtyTop, u);
            dirtyBottom = std::max(dirtyBottom, d + 1);
            const float k = 1.0f / area;
            // A little over the edge: the outline is drawn around the figure and the GS may round otherwise.
            const float slack = 0.5f * std::max({std::fabs(x1 - x0) + std::fabs(y1 - y0), std::fabs(x2 - x1) + std::fabs(y2 - y1), std::fabs(x0 - x2) + std::fabs(y0 - y2)}) * std::fabs(k);
            const float min = -std::min(slack, 2.0f);
            for (int y = u; y <= d; ++y)
                for (int x = l; x <= r; ++x)
                {
                    const float px = float(x), py = float(y);
                    const float w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) * k, w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) * k, w0 = 1.0f - w1 - w2;
                    if (w0 < min || w1 < min || w2 < min)
                        continue;
                    const float z = w0 * t.z[0] + w1 * t.z[1] + w2 * t.z[2];
                    auto &m = field[size_t(y) * kW + size_t(x)];
                    if (z < 1.0f || uint32_t(z) < m.z)
                        continue;
                    const auto pack = [](float v) { return int16_t(std::lround(std::max(-500.0f, std::min(500.0f, v)) * 64.0f)); };
                    m = {pack(w0 * dx[0] + w1 * dx[1] + w2 * dx[2]), pack(w0 * dy[0] + w1 * dy[1] + w2 * dy[2]), uint32_t(z)};
                }
        }
        std::vector<uint64_t> order;
        std::unordered_map<uint32_t, uint32_t> next;
        std::vector<int32_t> match;

        void Grab(const ParallelGS::GameFrameInfo &info, const ImageHandle &to, const ImageHandle &toDepth);
        static void AllBarrier(CommandBuffer &cmd)
        {
            cmd.barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                        VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        }

        struct Push
        {
            float toPrev[16];
            int32_t size[2];
            float jitter[2], prevJitter[2];
            int32_t scale;
            uint32_t flags;
        };
    };

    const Image &Shrinker::Fit(const Image &picture, uint32_t w, uint32_t h, int slot)
    {
        const uint32_t iw = picture.get_width(), ih = picture.get_height();
        if (w == 0 || h == 0 || iw < w || ih < h || uint64_t(iw) * ih * 10u < uint64_t(w) * h * 11u)
            return picture;
        if (!m_program)
            m_program = MakeProgram(m_device, k_shrink, sizeof(k_shrink), "ti", 8);
        const auto make = [&](ImageHandle &image, uint32_t iw_, uint32_t ih_, VkImageUsageFlags usage) {
            if (image && image->get_width() == iw_ && image->get_height() == ih_)
                return;
            ImageCreateInfo info = ImageCreateInfo::immutable_2d_image(iw_, ih_, VK_FORMAT_R8G8B8A8_UNORM);
            info.usage = usage;
            info.initial_layout = VK_IMAGE_LAYOUT_GENERAL;
            info.layout = ImageLayout::General;
            image = m_device.create_image(info);
        };
        make(m_in[slot], iw, ih, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        make(m_out[slot], w, h, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        auto cmd = m_device.request_command_buffer();
        const auto wait = [&] { cmd->barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT); };
        wait();
        cmd->copy_image(*m_in[slot], picture);
        wait();
        cmd->set_program(m_program);
        cmd->set_texture(0, 0, m_in[slot]->get_view(), StockSampler::NearestClamp);
        cmd->set_storage_texture(0, 1, m_out[slot]->get_view());
        const int32_t size[2] = {int32_t(w), int32_t(h)};
        cmd->push_constants(size, 0, sizeof(size));
        cmd->dispatch((w + 7) / 8, (h + 7) / 8, 1);
        wait();
        m_device.submit(cmd);
        return *m_out[slot];
    }

    Engine::Engine(Device &device, ParallelGS::GSInterface &gs) : m(std::make_unique<Impl>(device, gs)) {}
    Engine::~Engine() { m->Drop(); }
    void Engine::SetOptions(const Options &options) { m->want = options; }
    void Engine::Reset() { m->reset = true; }
    bool Engine::Fsr4Works() const { return !m->noFsr4; }

    void Engine::Camera(const float *worldToScreen)
    {
        for (size_t i = m->cameras.size() - 1; i > 0; --i)
            m->cameras[i] = m->cameras[i - 1];
        for (size_t i = 0; i < 16; ++i)
            m->cameras[0][i] = worldToScreen[i];
        m->numCameras = std::min(m->numCameras + 1, 4);
    }

    muglm::ivec2 Engine::frame_begins()
    {
        auto &f = m->frame[m->building];
        f.world = f.hudKnown = false;
        f.triangles.clear();
        f.jx = f.jy = 0.0f;
        if (m->want.upscaler == Upscaler::None || m->broken)
            return muglm::ivec2(0);
        const int input = Input(m->want.input);
        const int phases = std::max(8, 8 * m->want.scale * m->want.scale / (input * input)); // AMD: 8 x the square of the enlargement
        m->phase = m->phase % phases + 1;
        const int x = int(std::lround((Halton(m->phase, 2) - 0.5f) * 16.0f / float(input))), y = int(std::lround((Halton(m->phase, 3) - 0.5f) * 16.0f / float(input)));
        f.jx = float(x) / 16.0f;
        f.jy = float(y) / 16.0f;
        return muglm::ivec2(x, y);
    }

    void Engine::world_triangle(const ParallelGS::VertexPosition *pos, const ParallelGS::VertexAttribute *attr, uint64_t tex0, bool perspective)
    {
        if (!m->grab || m->broken)
            return;
        auto &list = m->frame[m->building].triangles;
        list.emplace_back();
        auto &t = list.back();
        t.texture = tex0 == UINT64_MAX ? Impl::kPlain : uint32_t(tex0 & 0x3fffu) | uint32_t(tex0 >> 37 & 0x3fffu) << 14; // TBP0, CBP
        for (int i = 0; i < 3; ++i)
        {
            t.x[i] = float(pos[i].pos.x) / 16.0f;
            t.y[i] = float(pos[i].pos.y) / 16.0f;
            t.z[i] = float(pos[i].z);
            const float k = perspective && attr[i].q != 0.0f ? 1.0f / attr[i].q : 1.0f;
            t.u[i] = perspective ? attr[i].st.x * k : float(attr[i].uv.x) / 4096.0f;
            t.v[i] = perspective ? attr[i].st.y * k : float(attr[i].uv.y) / 4096.0f;
        }
    }

    void Engine::Impl::Grab(const ParallelGS::GameFrameInfo &info, const ImageHandle &to, const ImageHandle &toDepth)
    {
        const uint32_t kW = GsTemporal::kW * uint32_t(S), kH = GsTemporal::kH * uint32_t(S);
        const struct { int32_t w, h; uint32_t fbp, fbw, psm, zbp, zpsm; int32_t scale, samples; } push = {int32_t(kW), int32_t(kH), info.fbp, info.fbw, info.psm, info.zbp, info.zpsm,
                                                                                                    S == 4 && want.samples == 16 ? 4 : S >= 2 && want.samples >= 4 ? 2 : 1, want.samples};
        auto cmd = device.request_command_buffer();
        AllBarrier(*cmd);
        cmd->set_program(grab);
        cmd->set_storage_buffer(0, 0, gs.get_vram_buffer());
        cmd->set_storage_texture(0, 1, to->get_view());
        cmd->set_storage_texture(0, 2, toDepth->get_view());
        cmd->push_constants(&push, 0, sizeof(push));
        cmd->dispatch(kW / 8, kH / 8, 1);
        AllBarrier(*cmd);
        device.submit(cmd);
    }

    void Engine::world_finished(const ParallelGS::GameFrameInfo &info)
    {
        if (!m->grab || m->broken)
            return;
        auto &f = m->frame[m->building];
        m->Grab(info, f.color, f.depth);
        f.ofx = info.ofx;
        f.ofy = info.ofy;
        f.world = f.hudKnown = true;
        f.finished = false;
    }

    // Frame generation without upscaling: the shown picture can be larger than the frame, so the HUD is found in the frame itself.
    bool Engine::wants_finished_frame()
    {
        return m->grab && !m->broken && m->want.upscaler == Upscaler::None && m->want.generate && m->frame[m->building].hudKnown;
    }
    void Engine::frame_finished(const ParallelGS::GameFrameInfo &info)
    {
        auto &f = m->frame[m->building];
        m->Grab(info, f.withHud, m->depth);
        f.finished = true;
    }

    void Engine::frame_copied()
    {
        auto &f = m->frame[m->building];
        f.camera = m->cameras[0];
        f.world = f.world && m->numCameras > 0;
        std::swap(m->building, m->shown);
        m->freshShown = true;
    }

    Result Engine::Process(const Image &scanout)
    {
        Result r;
        const uint32_t inW = scanout.get_width(), inH = scanout.get_height();
        const uint32_t kW = GsTemporal::kW * uint32_t(Input(m->want.input)), kH = kW / 8u * 7u;
        const bool up = m->want.upscaler != Upscaler::None && inW == kW && inH == kH;
        if ((!up && !m->want.generate) || (!up && m->want.upscaler != Upscaler::None))
        {
            m->haveLast = false;
            m->reset = true;
            return r;
        }
        if (!m->Prepare(up ? GsTemporal::kW * uint32_t(m->want.scale) : inW, up ? GsTemporal::kH * uint32_t(m->want.scale) : inH))
            return r;
        auto &f = m->frame[m->shown];
        auto &p = m->frame[m->last];
        const bool fresh = m->freshShown;
        // Films, title, loading: nothing says what moves there, and gathering such pictures only smears them.
        m->flat = fresh && f.hudKnown ? 0 : std::min(m->flat + 1, 100);
        if (up && m->grab && !m->want.generate && m->flat > 6) // grab: made by Prepare(), nothing is known before
        {
            m->freshShown = false;
            m->haveLast = false;
            m->reset = true;
            return r;
        }
        m->freshShown = false;

        Impl::Push push = {};
        const float S = float(m->S);
        push.size[0] = int32_t(kW);
        push.size[1] = int32_t(kH);
        push.jitter[0] = f.jx * S;
        push.jitter[1] = f.jy * S;
        push.prevJitter[0] = p.jx * S;
        push.prevJitter[1] = p.jy * S;
        push.scale = m->S;
        float fov = 1.0f;
        bool world = fresh && f.world && p.world && m->haveLast;
        if (m->dirtyBottom > m->dirtyTop && !world)
        {
            std::fill(m->field.begin(), m->field.end(), Impl::Moved{});
            m->dirtyBottom = m->dirtyTop = 0;
        }
        if (world)
        {
            // Screen here: pixels, depth 0..1 (the GS's / 65536), 1.
            const auto local = [](const Impl::Frame &fr) {
                Mat s{};
                s[0] = s[5] = 1.0;
                s[10] = 1.0 / 65536.0;
                s[15] = 1.0;
                s[12] = -fr.ofx / 16.0;
                s[13] = -fr.ofy / 16.0;
                return Multiply(s, fr.camera);
            };
            const Mat a = local(p), b = local(f);
            Mat bi;
            world = Invert(b, bi);
            if (world)
            {
                const Mat h = Multiply(a, bi);
                m->FindMoved(f, p, h);
                // The same for the pixels of the pictures, which can be smaller.
                Mat grow{}, shrink{};
                grow[0] = grow[5] = S;
                shrink[0] = shrink[5] = 1.0 / S;
                grow[10] = grow[15] = shrink[10] = shrink[15] = 1.0;
                const Mat fine = Multiply(grow, Multiply(h, shrink));
                for (size_t i = 0; i < 16; ++i)
                    push.toPrev[i] = float(fine[i]);
                const auto &c = f.camera;
                const double wl = c[3] * c[3] + c[7] * c[7] + c[11] * c[11];
                double yl = 0.0;
                for (size_t i = 0; i < 3; ++i)
                    yl += std::pow(c[i * 4 + 1] - 2048.0 * c[i * 4 + 3], 2.0);
                fov = wl > 0.0 && yl > 0.0 ? float(2.0 * std::atan(GsTemporal::kH * 0.5 / std::sqrt(yl / wl))) : 1.0f;
                // A cut: the middle of the picture was somewhere else altogether.
                const double x = 256.0, y = 224.0, z = 1.0 / 800.0;
                const double q = h[3] * x + h[7] * y + h[11] * z + h[15];
                const double dx = (h[0] * x + h[4] * y + h[8] * z + h[12]) / q - x, dy = (h[1] * x + h[5] * y + h[9] * z + h[13]) / q - y;
                if (!(q > 0.0) || std::fabs(dx) > 300.0 || std::fabs(dy) > 260.0)
                    m->reset = true;
            }
        }
        push.flags = (world ? 1u : 0u) | (fresh && f.hudKnown && (up || f.finished) ? 2u : 0u);

        Device &device = m->device;
        if (m->field.empty())
            m->field.assign(size_t(GsTemporal::kW) * GsTemporal::kH, Impl::Moved{});
        auto &fieldBuffer = m->fieldBuffer;
        {
            BufferCreateInfo bi = {};
            bi.size = m->field.size() * sizeof(Impl::Moved);
            bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            bi.domain = BufferDomain::LinkedDeviceHost;
            fieldBuffer = device.create_buffer(bi, m->field.data()); // Granite reuses the memory once the GPU is done with it
        }
        auto cmd = device.request_command_buffer();
        Impl::AllBarrier(*cmd);
        const ImageHandle &source = up ? m->color : m->output;
        cmd->copy_image(*source, scanout);
        if (!fresh || !f.hudKnown) // no world: the picture itself is all there is
        {
            if (up)
                cmd->copy_image(*f.color, scanout);
            cmd->clear_image(*f.depth, {});
        }
        if (!m->haveLast)
            cmd->copy_image(*p.color, *f.color);
        Impl::AllBarrier(*cmd);
        cmd->set_program(m->motion);
        cmd->set_texture(0, 0, f.color->get_view(), StockSampler::LinearClamp);
        cmd->set_texture(0, 1, p.color->get_view(), StockSampler::LinearClamp);
        cmd->set_texture(0, 2, f.depth->get_view(), StockSampler::NearestClamp);
        cmd->set_storage_buffer(0, 3, *fieldBuffer);
        cmd->set_texture(0, 4, (up ? m->color : f.finished ? f.withHud : f.color)->get_view(), StockSampler::NearestClamp);
        cmd->set_storage_texture(0, 5, m->motionImage->get_view());
        cmd->set_storage_texture(0, 6, m->reactive->get_view());
        cmd->set_storage_texture(0, 7, m->depth->get_view());
        cmd->push_constants(&push, 0, sizeof(push));
        cmd->dispatch(kW / 8, kH / 8, 1);
        Impl::AllBarrier(*cmd);

        Impl::AllBarrier(*cmd);
        const FfxCommandList list = ffxGetCommandListVK(cmd->get_command_buffer());
        const FfxDimensions2D render = {kW, kH}, display = {m->outW, m->outH};
        constexpr float kNear = 1.0f, kFar = 60000.0f, kMetres = 0.01f, kDelta = 1000.0f / 60.0f;
        const bool reset = m->reset || !m->haveLast;
        if (m->fsr2)
        {
            FfxFsr2DispatchDescription d = {};
            d.commandList = list;
            d.color = Impl::Res(m->color);
            d.depth = Impl::Res(m->depth);
            d.motionVectors = Impl::Res(m->motionImage);
            d.reactive = Impl::Res(m->reactive);
            d.output = Impl::Res(m->output);
            d.jitterOffset = {f.jx * S, f.jy * S};
            d.motionVectorScale = {1.0f, 1.0f};
            d.renderSize = render;
            d.enableSharpening = m->now.sharpness > 0.0f;
            d.sharpness = m->now.sharpness;
            d.frameTimeDelta = kDelta;
            d.preExposure = 1.0f;
            d.reset = reset;
            d.cameraNear = kNear;
            d.cameraFar = kFar;
            d.cameraFovAngleVertical = fov;
            d.viewSpaceToMetersFactor = kMetres;
            m->Check(ffxFsr2ContextDispatch(m->fsr2.get(), &d), "FSR 2 dispatch");
        }
        else if (m->fsr4)
        {
            const Fsr4::Frame d = {cmd->get_command_buffer(), m->color->get_image(), m->depth->get_image(), m->motionImage->get_image(), m->reactive->get_image(),
                                   m->output->get_image(), f.jx * S, f.jy * S, fov, kNear, kFar, kMetres, kDelta, m->now.sharpness, reset};
            if (!m->fsr4->Dispatch(d))
            {
                m->noFsr4 = true; // FSR 3 from the next picture on
                m->outW = 0;
            }
        }
        else if (m->fsr3)
        {
            FfxFsr3UpscalerDispatchDescription d = {};
            d.commandList = list;
            d.color = Impl::Res(m->color);
            d.depth = Impl::Res(m->depth);
            d.motionVectors = Impl::Res(m->motionImage);
            d.reactive = Impl::Res(m->reactive);
            d.reconstructedPrevNearestDepth = Impl::Res(m->shared[0][0]);
            d.dilatedDepth = Impl::Res(m->shared[0][1]);
            d.dilatedMotionVectors = Impl::Res(m->shared[0][2]);
            d.output = Impl::Res(m->output);
            d.jitterOffset = {f.jx * S, f.jy * S};
            d.motionVectorScale = {1.0f, 1.0f};
            d.renderSize = render;
            d.upscaleSize = display;
            d.enableSharpening = m->now.sharpness > 0.0f;
            d.sharpness = m->now.sharpness;
            d.frameTimeDelta = kDelta;
            d.preExposure = 1.0f;
            d.reset = reset;
            d.cameraNear = kNear;
            d.cameraFar = kFar;
            d.cameraFovAngleVertical = fov;
            d.viewSpaceToMetersFactor = kMetres;
            m->Check(ffxFsr3UpscalerContextDispatch(m->fsr3.get(), &d), "FSR 3 dispatch");
        }
        if (up && m->still)
        {
            Impl::AllBarrier(*cmd);
            const int32_t size[2] = {int32_t(display.width), int32_t(display.height)};
            device.submit(cmd); // AMD's code bound things of its own: a fresh one
            cmd = device.request_command_buffer();
            cmd->set_program(m->still);
            cmd->set_texture(0, 0, m->color->get_view(), StockSampler::NearestClamp);
            cmd->set_texture(0, 1, m->reactive->get_view(), StockSampler::LinearClamp);
            cmd->set_storage_texture(0, 2, m->output->get_view());
            cmd->push_constants(size, 0, sizeof(size));
            cmd->dispatch((display.width + 7) / 8, (display.height + 7) / 8, 1);
            Impl::AllBarrier(*cmd);
        }
        if (m->between)
        {
            const FfxCommandList list = ffxGetCommandListVK(cmd->get_command_buffer());
            if (reset)
                cmd->clear_image(*m->sameScene, {});
            Impl::AllBarrier(*cmd);
            FfxFrameInterpolationPrepareDescription d = {};
            d.commandList = list;
            d.renderSize = render;
            d.jitterOffset = {f.jx * S, f.jy * S};
            d.motionVectorScale = {1.0f, 1.0f};
            d.frameTimeDelta = kDelta;
            d.cameraNear = kNear;
            d.cameraFar = kFar;
            d.viewSpaceToMetersFactor = kMetres;
            d.cameraFovAngleVertical = fov;
            d.depth = Impl::Res(m->depth);
            d.motionVectors = Impl::Res(m->motionImage);
            d.frameID = ++m->frameId;
            d.reconstructedPrevDepth = Impl::Res(m->shared[1][0]);
            d.dilatedDepth = Impl::Res(m->shared[1][1]);
            d.dilatedMotionVectors = Impl::Res(m->shared[1][2]);
            m->Check(ffxFrameInterpolationPrepare(m->between.get(), &d), "frame generation, motion");
            FfxOpticalflowDispatchDescription o = {};
            o.commandList = list;
            o.color = Impl::Res(m->output);
            o.opticalFlowVector = Impl::Res(m->flowVectors);
            o.opticalFlowSCD = Impl::Res(m->flowScene);
            o.reset = reset;
            o.backbufferTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
            o.minMaxLuminance = {0.0f, 1.0f};
            m->Check(ffxOpticalflowContextDispatch(m->flow.get(), &o), "optical flow");
            FfxFrameInterpolationDispatchDescription i = {};
            i.commandList = list;
            i.displaySize = display;
            i.renderSize = render;
            i.currentBackBuffer = Impl::Res(m->output);
            i.output = Impl::Res(m->middle);
            i.interpolationRect = {0, 0, int32_t(display.width), int32_t(display.height)};
            i.opticalFlowVector = Impl::Res(m->flowVectors);
            i.opticalFlowSceneChangeDetection = Impl::Res(m->sameScene);
            i.opticalFlowBufferSize = {m->flowVectors->get_width(), m->flowVectors->get_height()};
            i.opticalFlowScale = {1.0f / float(display.width), 1.0f / float(display.height)};
            i.opticalFlowBlockSize = 8;
            i.cameraNear = kNear;
            i.cameraFar = kFar;
            i.cameraFovAngleVertical = fov;
            i.viewSpaceToMetersFactor = kMetres;
            i.frameTimeDelta = kDelta;
            i.reset = reset;
            i.backBufferTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
            i.minMaxLuminance[1] = 1.0f;
            i.frameID = m->frameId;
            i.reconstructedPrevDepth = Impl::Res(m->shared[1][0]);
            i.dilatedDepth = Impl::Res(m->shared[1][1]);
            i.dilatedMotionVectors = Impl::Res(m->shared[1][2]);
            m->Check(ffxFrameInterpolationDispatch(m->between.get(), &i), "frame generation");
            Impl::AllBarrier(*cmd);
            const int32_t size[2] = {int32_t(display.width), int32_t(display.height)};
            device.submit(cmd); // AMD's code bound things of its own: a fresh one
            cmd = device.request_command_buffer();
            cmd->set_program(m->hud);
            cmd->set_texture(0, 0, m->output->get_view(), StockSampler::NearestClamp);
            cmd->set_texture(0, 1, m->reactive->get_view(), StockSampler::NearestClamp);
            cmd->set_storage_texture(0, 2, m->middle->get_view());
            cmd->push_constants(size, 0, sizeof(size));
            cmd->dispatch((display.width + 7) / 8, (display.height + 7) / 8, 1);
        }
        Impl::AllBarrier(*cmd);
        device.submit(cmd);
        if (m->broken)
            return r;
        m->reset = false;
        m->haveLast = true;
        if (fresh)
            std::swap(m->shown, m->last);
        if (up)
            r.picture = m->output;
        if (m->between && !reset)
            r.between = m->middle;
        return r;
    }

    void Engine::Debug(const char *folder, unsigned index)
    {
        const auto &f = m->frame[m->last];
        const std::pair<const char *, const ImageHandle *> list[] = {{"color", &f.color}, {"depth", &f.depth}, {"motion", &m->motionImage},
                                                                    {"reactive", &m->reactive}, {"out", &m->output}, {"mid", &m->middle}, {"flow", &m->flowVectors}, {"scd", &m->flowScene}};
        for (const auto &[name, image] : list)
        {
            if (!*image)
                continue;
            const uint32_t w = (*image)->get_width(), h = (*image)->get_height();
            const uint32_t bpp = uint32_t(TextureFormatLayout::format_block_size((*image)->get_format(), VK_IMAGE_ASPECT_COLOR_BIT));
            BufferCreateInfo bi = {};
            bi.size = VkDeviceSize(w) * h * bpp;
            bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            bi.domain = BufferDomain::CachedHost;
            auto buf = m->device.create_buffer(bi);
            auto cmd = m->device.request_command_buffer();
            cmd->copy_image_to_buffer(*buf, **image, 0, {}, {w, h, 1}, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
            cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
            Fence fence;
            m->device.submit(cmd, &fence);
            fence->wait();
            if (FILE *o = std::fopen((std::string(folder) + "/" + name + "_" + std::to_string(index) + ".bin").c_str(), "wb"))
            {
                std::fwrite(m->device.map_host_buffer(*buf, MEMORY_ACCESS_READ_BIT), 1, size_t(bi.size), o);
                std::fclose(o);
            }
        }
        if (FILE *o = std::fopen((std::string(folder) + "/info_" + std::to_string(index) + ".txt").c_str(), "w"))
        {
            std::fprintf(o, "%g %g %d %d %d %d\n", f.jx, f.jy, f.ofx, f.ofy, int(f.world), int(f.hudKnown));
            for (const auto &c : m->cameras)
            {
                for (double v : c)
                    std::fprintf(o, "%.9g ", v);
                std::fprintf(o, "\n");
            }
            std::fclose(o);
        }
    }
}
