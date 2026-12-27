#include "gs_fsr4.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "ffx_upscale.h"
#include "vk/ffx_api_vk.h"

namespace GsTemporal
{
    namespace
    {
        struct Library
        {
            ffxReturnCode_t (*create)(ffxContext *, ffxCreateContextDescHeader *, const void *) = nullptr;
            ffxReturnCode_t (*destroy)(ffxContext *, const void *) = nullptr;
            ffxReturnCode_t (*dispatch)(ffxContext *, const ffxDispatchDescHeader *) = nullptr;
            ffxReturnCode_t (*query)(ffxContext *, ffxQueryDescHeader *) = nullptr;
            bool ok = false;
        };
        const Library &Get()
        {
            static const Library lib = []() {
                Library l;
                wchar_t path[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, path, MAX_PATH);
                std::wstring file(path);
                file = file.substr(0, file.find_last_of(L"\\/") + 1) + L"amd_fidelityfx_upscaler_vk.dll";
                HMODULE h = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!h)
                {
                    std::fprintf(stderr, "[fsr] FSR 4: amd_fidelityfx_upscaler_vk.dll not usable (%lu)\n", GetLastError());
                    return l;
                }
                l.create = reinterpret_cast<decltype(l.create)>(reinterpret_cast<void *>(GetProcAddress(h, "ffxCreateContext")));
                l.destroy = reinterpret_cast<decltype(l.destroy)>(reinterpret_cast<void *>(GetProcAddress(h, "ffxDestroyContext")));
                l.dispatch = reinterpret_cast<decltype(l.dispatch)>(reinterpret_cast<void *>(GetProcAddress(h, "ffxDispatch")));
                l.query = reinterpret_cast<decltype(l.query)>(reinterpret_cast<void *>(GetProcAddress(h, "ffxQuery")));
                l.ok = l.create && l.destroy && l.dispatch && l.query;
                return l;
            }();
            return lib;
        }
        void Message(uint32_t type, const wchar_t *text) { std::fprintf(stderr, "[fsr] FSR 4 %s: %ls\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", text); }
        FfxApiResource Resource(VkImage image, VkFormat format, uint32_t w, uint32_t h)
        {
            VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ci.imageType = VK_IMAGE_TYPE_2D;
            ci.format = format;
            ci.extent = {w, h, 1};
            ci.mipLevels = ci.arrayLayers = 1;
            ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
            return ffxApiGetResourceVK(reinterpret_cast<void *>(image), ffxApiGetImageResourceDescriptionVK(image, ci, FFX_API_RESOURCE_USAGE_UAV), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        }
    }

    bool Fsr4::Open(VkDevice device, VkPhysicalDevice physical, uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH)
    {
        Close();
        const Library &lib = Get();
        if (!lib.ok)
            return false;
        VkDeviceContext dc = {device, physical, vkGetDeviceProcAddr};
        // What this graphics chip can run: the newest first.
        uint64_t count = 0, version = 0;
        ffxQueryDescGetVersions q = {};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = &dc;
        q.outputCount = &count;
        if (lib.query(nullptr, &q.header) == FFX_API_RETURN_OK && count > 0)
        {
            std::vector<uint64_t> ids(count);
            std::vector<const char *> names(count, nullptr);
            q.versionIds = ids.data();
            q.versionNames = names.data();
            lib.query(nullptr, &q.header);
            for (size_t i = 0; i < ids.size(); ++i)
            {
                std::fprintf(stderr, "[fsr] AMD offers %s\n", names[i] ? names[i] : "?");
                if (!version && names[i] && std::strstr(names[i], "4.") == names[i])
                {
                    version = ids[i];
                    std::snprintf(m_version, sizeof(m_version), "%s", names[i]);
                }
            }
        }
        if (!version)
        {
            std::fprintf(stderr, "[fsr] FSR 4 does not run on this graphics chip\n");
            return false;
        }
        ffxOverrideVersion over = {};
        over.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        over.versionId = version;
        ffxCreateBackendVKDesc backend = {};
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backend.header.pNext = &over.header;
        backend.deviceContext = dc;
        ffxCreateContextDescUpscaleVersion api = {};
        api.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        api.header.pNext = &backend.header;
        api.version = FFX_UPSCALER_VERSION;
        ffxCreateContextDescUpscale d = {};
        d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        d.header.pNext = &api.header;
        d.flags = FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        d.maxRenderSize = {renderW, renderH};
        d.maxUpscaleSize = {outW, outH};
        d.fpMessage = Message;
        const ffxReturnCode_t r = lib.create(&m_context, &d.header, nullptr);
        if (r != FFX_API_RETURN_OK)
        {
            std::fprintf(stderr, "[fsr] FSR 4 does not start: %u\n", r);
            m_context = nullptr;
            return false;
        }
        m_rw = renderW;
        m_rh = renderH;
        m_w = outW;
        m_h = outH;
        return true;
    }

    bool Fsr4::Dispatch(const Frame &f)
    {
        if (!m_context)
            return false;
        ffxDispatchDescUpscale d = {};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = f.cmd;
        d.color = Resource(f.color, VK_FORMAT_R8G8B8A8_UNORM, m_rw, m_rh);
        d.depth = Resource(f.depth, VK_FORMAT_R32_SFLOAT, m_rw, m_rh);
        d.motionVectors = Resource(f.motion, VK_FORMAT_R16G16_SFLOAT, m_rw, m_rh);
        d.reactive = Resource(f.reactive, VK_FORMAT_R8G8_UNORM, m_rw, m_rh);
        d.output = Resource(f.output, VK_FORMAT_R8G8B8A8_UNORM, m_w, m_h);
        d.jitterOffset = {f.jitterX, f.jitterY};
        d.motionVectorScale = {1.0f, 1.0f};
        d.renderSize = {m_rw, m_rh};
        d.upscaleSize = {m_w, m_h};
        d.enableSharpening = f.sharpness > 0.0f;
        d.sharpness = f.sharpness;
        d.frameTimeDelta = f.delta;
        d.preExposure = 1.0f;
        d.reset = f.reset;
        d.cameraNear = f.near_;
        d.cameraFar = f.far_;
        d.cameraFovAngleVertical = f.fov;
        d.viewSpaceToMetersFactor = f.metres;
        d.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        const ffxReturnCode_t r = Get().dispatch(&m_context, &d.header);
        if (r != FFX_API_RETURN_OK)
            std::fprintf(stderr, "[fsr] FSR 4 failed: %u\n", r);
        return r == FFX_API_RETURN_OK;
    }

    void Fsr4::Close()
    {
        if (m_context)
            Get().destroy(&m_context, nullptr);
        m_context = nullptr;
    }
}
#else
namespace GsTemporal
{
    bool Fsr4::Open(VkDevice, VkPhysicalDevice, uint32_t, uint32_t, uint32_t, uint32_t) { return false; }
    bool Fsr4::Dispatch(const Frame &) { return false; }
    void Fsr4::Close() {}
}
#endif
