// Vulkan compute rasterizer for GSCpuBackend's untracked batches (Windows, Linux, and macOS through
// MoltenVK). Same contract as the interface in gs_metal_raster.h: batches are drawn straight into the
// GS VRAM, which is imported into Vulkan as host memory (VK_EXT_external_memory_host), so the CPU and
// GPU share one copy. The Vulkan library is loaded at run time: nothing to link, and no GPU just means
// the CPU draws everything.
#define VK_NO_PROTOTYPES
#include "vulkan/vulkan_core.h"

#include "runtime/gs/gs_metal_raster.h"
#include "runtime/gs/ps2_gs_common.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace
{
#include "gs_vk_shaders.inc" // kGsVk_raster, kGsVk_upload, kGsVk_copy (SPIR-V)
#include "gs_gpu_pack.inc"

    // Push constants of the raster shader (struct Params in gs_vk_raster.comp).
    struct VkRasterParams
    {
        uint32_t tileX0, tileY0, tilesX, tilesY, mode;
        uint32_t offStart, offTilePrims, offCluts, offTileList;
    };
    struct VkUploadParams
    {
        uint32_t dbp, dbw, psm, dsax, dsay, rrw, start, count;
    };

    // ---------------- loader ----------------

    PFN_vkGetInstanceProcAddr loadVulkanLibrary()
    {
        std::vector<std::string> names;
        if (const char *v = std::getenv("PS2X_VULKAN_LIB"))
            names.emplace_back(v);
#if defined(_WIN32)
        names.emplace_back("vulkan-1.dll");
        for (const std::string &n : names)
            if (HMODULE h = LoadLibraryA(n.c_str()))
                if (auto f = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(h, "vkGetInstanceProcAddr")))
                    return f;
#else
#if defined(__APPLE__)
        // MoltenVK straight (it is a complete Vulkan implementation), next to the program first, then the
        // Vulkan loader, then Homebrew.
        names.emplace_back("@executable_path/libMoltenVK.dylib");
        names.emplace_back("libMoltenVK.dylib");
        names.emplace_back("libvulkan.1.dylib");
        names.emplace_back("/opt/homebrew/lib/libMoltenVK.dylib");
        names.emplace_back("/usr/local/lib/libMoltenVK.dylib");
        names.emplace_back("/opt/homebrew/lib/libvulkan.1.dylib");
#else
        names.emplace_back("libvulkan.so.1");
        names.emplace_back("libvulkan.so");
#endif
        for (const std::string &n : names)
            if (void *h = dlopen(n.c_str(), RTLD_NOW | RTLD_LOCAL))
            {
                if (auto f = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(h, "vkGetInstanceProcAddr")))
                {
                    std::fprintf(stderr, "[gsgpu] Vulkan from %s\n", n.c_str());
                    return f;
                }
            }
#endif
        return nullptr;
    }

#define VKFN(name) PFN_##name name = nullptr;
#define VK_INSTANCE_FUNCS(X)                                                                                    \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties)                         \
    X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties)                               \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice)            \
    X(vkGetDeviceProcAddr)
#define VK_DEVICE_FUNCS(X)                                                                                      \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory)                  \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateShaderModule) X(vkCreateDescriptorSetLayout)                 \
    X(vkCreatePipelineLayout) X(vkCreateComputePipelines) X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) \
    X(vkUpdateDescriptorSets) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer)        \
    X(vkEndCommandBuffer) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants)                 \
    X(vkCmdDispatch) X(vkCmdPipelineBarrier) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences)               \
    X(vkQueueSubmit) X(vkCreateQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp)                         \
    X(vkGetQueryPoolResults) X(vkResetCommandBuffer) X(vkCmdCopyBuffer) X(vkGetFenceStatus) X(vkCreatePipelineCache) X(vkGetPipelineCacheData)

    struct VkApi
    {
        PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
        PFN_vkCreateInstance vkCreateInstance = nullptr;
        PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
        VK_INSTANCE_FUNCS(VKFN)
        VK_DEVICE_FUNCS(VKFN)
        PFN_vkGetMemoryHostPointerPropertiesEXT vkGetMemoryHostPointerPropertiesEXT = nullptr;
    };

    bool hasExtension(const std::vector<VkExtensionProperties> &exts, const char *name)
    {
        for (const VkExtensionProperties &e : exts)
            if (std::strcmp(e.extensionName, name) == 0)
                return true;
        return false;
    }

    // Whether any pixel centre of the 8x8 tile at (tx, ty) can pass the triangle's edge tests (conservative:
    // same barycentric arithmetic as the shader, evaluated at the tile's corner pixel centres).
    inline bool triangleTouchesTile(const GpuPrim &p, int tx, int ty)
    {
        if (p.kind != 2u)
            return true;
        const float s = p.winding * p.invAbsDenom;
        const float xs[2] = {float(tx * kTile) + 0.5f, float(tx * kTile + kTile - 1) + 0.5f};
        const float ys[2] = {float(ty * kTile) + 0.5f, float(ty * kTile + kTile - 1) + 0.5f};
        float max0 = -1e30f, max1 = -1e30f, min01 = 1e30f;
        for (float x : xs)
            for (float y : ys)
            {
                const float w0 = (p.A0 * (x - p.fx2) + p.B0 * (y - p.fy2)) * s;
                const float w1 = (p.A1 * (x - p.fx2) + p.B1 * (y - p.fy2)) * s;
                max0 = std::max(max0, w0);
                max1 = std::max(max1, w1);
                min01 = std::min(min01, w0 + w1);
            }
        const float eps = 1.0e-3f; // looser than the shader's 1e-4: never drop a tile the shader would draw
        return max0 >= -eps && max1 >= -eps && (1.0f - min01) >= -eps;
    }

    class VulkanRaster final : public GSMetal::Raster
    {
    public:
        ~VulkanRaster() override
        {
            {
                std::lock_guard<std::mutex> lock(m_specMutex);
                m_specStop = true;
            }
            m_specCv.notify_all();
            if (m_specThread.joinable())
                m_specThread.join();
            SavePipelineCache();
        }

        bool Init(uint8_t *vram, size_t bytes)
        {
#if defined(__APPLE__)
            // MoltenVK compiles the shaders with fast math by default; the depth arithmetic needs IEEE floats.
            setenv("MVK_CONFIG_FAST_MATH_ENABLED", "0", 0);
#endif
            VkApi &a = m_api;
            a.vkGetInstanceProcAddr = loadVulkanLibrary();
            if (!a.vkGetInstanceProcAddr)
            {
                std::fprintf(stderr, "[gsgpu] no Vulkan library found (set PS2X_VULKAN_LIB)\n");
                return false;
            }
            a.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(a.vkGetInstanceProcAddr(nullptr, "vkCreateInstance"));
            a.vkEnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
                a.vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceExtensionProperties"));
            if (!a.vkCreateInstance || !a.vkEnumerateInstanceExtensionProperties)
                return false;

            uint32_t count = 0;
            a.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
            std::vector<VkExtensionProperties> iexts(count);
            a.vkEnumerateInstanceExtensionProperties(nullptr, &count, iexts.data());
            std::vector<const char *> enabled;
            VkInstanceCreateFlags iflags = 0;
            if (hasExtension(iexts, "VK_KHR_portability_enumeration"))
            {
                enabled.push_back("VK_KHR_portability_enumeration");
                iflags |= 0x00000001; // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
            }
            if (hasExtension(iexts, "VK_KHR_get_physical_device_properties2"))
                enabled.push_back("VK_KHR_get_physical_device_properties2");
            VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            app.pApplicationName = "ps2xRuntime";
            app.apiVersion = VK_MAKE_API_VERSION(0, 1, 1, 0);
            VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            ici.flags = iflags;
            ici.pApplicationInfo = &app;
            ici.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
            ici.ppEnabledExtensionNames = enabled.data();
            if (a.vkCreateInstance(&ici, nullptr, &m_instance) != VK_SUCCESS)
            {
                std::fprintf(stderr, "[gsgpu] vkCreateInstance failed\n");
                return false;
            }
#define LOADI(name) a.name = reinterpret_cast<PFN_##name>(a.vkGetInstanceProcAddr(m_instance, #name));
            VK_INSTANCE_FUNCS(LOADI)
#undef LOADI
            if (!a.vkGetPhysicalDeviceProperties2)
                a.vkGetPhysicalDeviceProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
                    a.vkGetInstanceProcAddr(m_instance, "vkGetPhysicalDeviceProperties2KHR"));

            // Physical device: the first with a compute queue and host-memory import, discrete GPUs first.
            a.vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
            std::vector<VkPhysicalDevice> gpus(count);
            a.vkEnumeratePhysicalDevices(m_instance, &count, gpus.data());
            std::stable_sort(gpus.begin(), gpus.end(), [&](VkPhysicalDevice x, VkPhysicalDevice y) {
                VkPhysicalDeviceProperties px, py;
                a.vkGetPhysicalDeviceProperties(x, &px);
                a.vkGetPhysicalDeviceProperties(y, &py);
                return (px.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) > (py.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
            });
            std::vector<VkExtensionProperties> dexts;
            for (VkPhysicalDevice gpu : gpus)
            {
                a.vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
                dexts.resize(count);
                a.vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, dexts.data());
                if (!hasExtension(dexts, "VK_EXT_external_memory_host"))
                    continue;
                uint32_t qn = 0;
                a.vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, nullptr);
                std::vector<VkQueueFamilyProperties> qf(qn);
                a.vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, qf.data());
                for (uint32_t i = 0; i < qn; ++i)
                    if ((qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0u)
                    {
                        m_gpu = gpu;
                        m_queueFamily = i;
                        m_timestampBits = qf[i].timestampValidBits;
                        break;
                    }
                if (m_gpu)
                    break;
            }
            if (!m_gpu)
            {
                std::fprintf(stderr, "[gsgpu] no Vulkan device with compute and VK_EXT_external_memory_host\n");
                return false;
            }
            VkPhysicalDeviceProperties props;
            a.vkGetPhysicalDeviceProperties(m_gpu, &props);
            m_timestampPeriod = props.limits.timestampPeriod;
            m_storageAlign = std::max<VkDeviceSize>(props.limits.minStorageBufferOffsetAlignment, 16u);
            if (m_storageAlign > 256u || props.limits.maxPushConstantsSize < 64u ||
                props.limits.maxDescriptorSetStorageBuffersDynamic < 2u)
            {
                std::fprintf(stderr, "[gsgpu] Vulkan device limits too small\n");
                return false;
            }
            VkDeviceSize hostAlign = 4096u;
            if (a.vkGetPhysicalDeviceProperties2)
            {
                VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
                VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
                p2.pNext = &hp;
                a.vkGetPhysicalDeviceProperties2(m_gpu, &p2);
                hostAlign = std::max<VkDeviceSize>(hp.minImportedHostPointerAlignment, 1u);
            }
            if ((reinterpret_cast<uintptr_t>(vram) % hostAlign) != 0u || (bytes % hostAlign) != 0u)
            {
                std::fprintf(stderr, "[gsgpu] VRAM %p is not aligned to %llu for import\n", static_cast<void *>(vram),
                             static_cast<unsigned long long>(hostAlign));
                return false;
            }

            // Device and queue.
            std::vector<const char *> dEnabled{"VK_EXT_external_memory_host"};
            if (hasExtension(dexts, "VK_KHR_external_memory"))
                dEnabled.push_back("VK_KHR_external_memory");
            if (hasExtension(dexts, "VK_KHR_portability_subset"))
                dEnabled.push_back("VK_KHR_portability_subset");
            const float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            qci.queueFamilyIndex = m_queueFamily;
            qci.queueCount = 1;
            qci.pQueuePriorities = &prio;
            VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = static_cast<uint32_t>(dEnabled.size());
            dci.ppEnabledExtensionNames = dEnabled.data();
            if (a.vkCreateDevice(m_gpu, &dci, nullptr, &m_device) != VK_SUCCESS)
            {
                std::fprintf(stderr, "[gsgpu] vkCreateDevice failed\n");
                return false;
            }
#define LOADD(name) a.name = reinterpret_cast<PFN_##name>(a.vkGetDeviceProcAddr(m_device, #name));
            VK_DEVICE_FUNCS(LOADD)
#undef LOADD
            a.vkGetMemoryHostPointerPropertiesEXT = reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(
                a.vkGetDeviceProcAddr(m_device, "vkGetMemoryHostPointerPropertiesEXT"));
            if (!a.vkGetMemoryHostPointerPropertiesEXT || !a.vkQueueSubmit)
                return false;
            a.vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
            a.vkGetPhysicalDeviceMemoryProperties(m_gpu, &m_memProps);

            // VRAM: the runtime's own allocation, imported.
            {
                VkMemoryHostPointerPropertiesEXT hpp{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
                if (a.vkGetMemoryHostPointerPropertiesEXT(m_device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, vram, &hpp) != VK_SUCCESS)
                {
                    std::fprintf(stderr, "[gsgpu] VRAM cannot be imported\n");
                    return false;
                }
                VkExternalMemoryBufferCreateInfo ebi{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
                ebi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
                VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
                bci.pNext = &ebi;
                bci.size = bytes;
                bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
                if (a.vkCreateBuffer(m_device, &bci, nullptr, &m_vram) != VK_SUCCESS)
                    return false;
                VkMemoryRequirements req;
                a.vkGetBufferMemoryRequirements(m_device, m_vram, &req);
                const uint32_t type = pickMemoryType(hpp.memoryTypeBits & req.memoryTypeBits,
                                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0u);
                if (type == UINT32_MAX)
                {
                    std::fprintf(stderr, "[gsgpu] no memory type for imported VRAM\n");
                    return false;
                }
                VkImportMemoryHostPointerInfoEXT imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
                imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
                imp.pHostPointer = vram;
                VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                mai.pNext = &imp;
                mai.allocationSize = bytes;
                mai.memoryTypeIndex = type;
                if (a.vkAllocateMemory(m_device, &mai, nullptr, &m_vramMem) != VK_SUCCESS ||
                    a.vkBindBufferMemory(m_device, m_vram, m_vramMem, 0) != VK_SUCCESS)
                {
                    std::fprintf(stderr, "[gsgpu] VRAM import failed\n");
                    return false;
                }
                m_vramBytes = bytes;
            }
            // Snapshot (GPU only) and the upload ring (mapped).
            if (!makeBuffer(bytes, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0u, m_snapshot, m_snapshotMem, nullptr))
                return false;
            void *ringMap = nullptr;
            if (!makeBuffer(kRingBytes + kDynRange, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            VK_MEMORY_PROPERTY_HOST_CACHED_BIT, m_ring, m_ringMem, &ringMap))
                return false;
            m_ringBase = static_cast<uint8_t *>(ringMap);
            for (CaptureSlot &c : m_caps)
            {
                void *map = nullptr;
                if (!makeBuffer(bytes, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT, c.buf, c.mem, &map, VK_BUFFER_USAGE_TRANSFER_DST_BIT))
                    return false;
                c.map = static_cast<const uint8_t *>(map);
            }

            // Descriptors: binding 0 VRAM, 1 primitives (dynamic), 2 words (dynamic), 6 texture source,
            // 7 snapshot. Two sets: textures from VRAM, or from the snapshot.
            VkDescriptorSetLayoutBinding lb[5] = {};
            const uint32_t nums[5] = {0, 1, 2, 6, 7};
            for (int i = 0; i < 5; ++i)
            {
                lb[i].binding = nums[i];
                lb[i].descriptorType = (nums[i] == 1u || nums[i] == 2u) ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC
                                                                         : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                lb[i].descriptorCount = 1;
                lb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            }
            VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            dli.bindingCount = 5;
            dli.pBindings = lb;
            if (a.vkCreateDescriptorSetLayout(m_device, &dli, nullptr, &m_setLayout) != VK_SUCCESS)
                return false;
            VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
            VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pli.setLayoutCount = 1;
            pli.pSetLayouts = &m_setLayout;
            pli.pushConstantRangeCount = 1;
            pli.pPushConstantRanges = &pcr;
            if (a.vkCreatePipelineLayout(m_device, &pli, nullptr, &m_pipeLayout) != VK_SUCCESS)
                return false;
            LoadPipelineCache();
            m_raster = makePipeline(kGsVk_raster, sizeof(kGsVk_raster));
            m_upload = makePipeline(kGsVk_upload, sizeof(kGsVk_upload));
            m_copy = makePipeline(kGsVk_copy, sizeof(kGsVk_copy));
            if (!m_raster || !m_upload || !m_copy)
            {
                std::fprintf(stderr, "[gsgpu] Vulkan pipeline creation failed\n");
                return false;
            }
            VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 4}};
            VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dpi.maxSets = 2;
            dpi.poolSizeCount = 2;
            dpi.pPoolSizes = ps;
            if (a.vkCreateDescriptorPool(m_device, &dpi, nullptr, &m_pool) != VK_SUCCESS)
                return false;
            VkDescriptorSetLayout layouts[2] = {m_setLayout, m_setLayout};
            VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dai.descriptorPool = m_pool;
            dai.descriptorSetCount = 2;
            dai.pSetLayouts = layouts;
            if (a.vkAllocateDescriptorSets(m_device, &dai, m_sets) != VK_SUCCESS)
                return false;
            for (int s = 0; s < 2; ++s)
            {
                VkDescriptorBufferInfo bi[5] = {{m_vram, 0, VK_WHOLE_SIZE},
                                                {m_ring, 0, kDynRange},
                                                {m_ring, 0, kDynRange},
                                                {s == 0 ? m_vram : m_snapshot, 0, VK_WHOLE_SIZE},
                                                {m_snapshot, 0, VK_WHOLE_SIZE}};
                VkWriteDescriptorSet w[5] = {};
                for (int i = 0; i < 5; ++i)
                {
                    w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w[i].dstSet = m_sets[s];
                    w[i].dstBinding = nums[i];
                    w[i].descriptorCount = 1;
                    w[i].descriptorType = lb[i].descriptorType;
                    w[i].pBufferInfo = &bi[i];
                }
                a.vkUpdateDescriptorSets(m_device, 5, w, 0, nullptr);
            }

            // Command buffers, fences and timestamp queries, one of each per slot.
            VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            cpi.queueFamilyIndex = m_queueFamily;
            if (a.vkCreateCommandPool(m_device, &cpi, nullptr, &m_cmdPool) != VK_SUCCESS)
                return false;
            VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cai.commandPool = m_cmdPool;
            cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cai.commandBufferCount = kSlots;
            VkCommandBuffer cbs[kSlots];
            if (a.vkAllocateCommandBuffers(m_device, &cai, cbs) != VK_SUCCESS)
                return false;
            for (uint32_t i = 0; i < kSlots; ++i)
            {
                m_slots[i].cmd = cbs[i];
                VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                if (a.vkCreateFence(m_device, &fci, nullptr, &m_slots[i].fence) != VK_SUCCESS)
                    return false;
            }
            if (m_timestampBits != 0u)
            {
                VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
                qpi.queryCount = kSlots * 2u;
                if (a.vkCreateQueryPool(m_device, &qpi, nullptr, &m_queries) != VK_SUCCESS)
                    m_queries = VK_NULL_HANDLE;
            }
            // Specialized pipelines seen in earlier runs are built right away (from the pipeline cache, fast).
            for (uint64_t key : m_knownKeys)
                SpecializedPipeline(key);
            std::fprintf(stderr, "[gsgpu] Vulkan rasterizer on %s (API %u.%u)\n", props.deviceName,
                         VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion));
            return true;
        }

        bool CanDraw(const std::vector<GSPrimitiveBatch> &prims) const override
        {
            for (const GSPrimitiveBatch &b : prims)
            {
                const GSContext &ctx = b.state.context;
                if (!isTarget(ctx.frame.psm))
                    return false;
                const bool depthUnused = ctx.zbuf.zmask && ztestMethodOf(ctx) <= 1u;
                if (!depthUnused && !isTarget(ctx.zbuf.psm))
                    return false;
            }
            return true;
        }

        bool Submit(const std::vector<GSPrimitiveBatch> &prims,
                    const std::vector<std::array<uint32_t, 256>> &cluts,
                    const std::vector<int32_t> &clutIndex, bool textureFromSnapshot, uint32_t snapshotFirstPage,
                    uint32_t snapshotPageCount) override
        {
            const uint64_t t0 = nowNs();
            m_prims.clear();
            for (size_t i = 0; i < prims.size(); ++i)
                packPrimitive(m_prims, prims[i], i < clutIndex.size() ? clutIndex[i] : -1);
            m_stats.prims += prims.size();
            if (m_prims.empty())
                return true;

            // Bin by tile over the batch's bounds, keeping submission order within each tile.
            int tx0 = INT32_MAX, ty0 = INT32_MAX, tx1 = -1, ty1 = -1;
            for (GpuPrim &p : m_prims)
            {
                const int x0 = std::max(p.bx0, 0), y0 = std::max(p.by0, 0);
                const int x1 = std::min(p.bx1, kMaxCoord), y1 = std::min(p.by1, kMaxCoord);
                if (x0 > x1 || y0 > y1)
                {
                    p.pad0 = 1u; // nothing to draw
                    continue;
                }
                p.pad0 = 0u;
                tx0 = std::min(tx0, x0 / kTile);
                ty0 = std::min(ty0, y0 / kTile);
                tx1 = std::max(tx1, x1 / kTile);
                ty1 = std::max(ty1, y1 / kTile);
            }
            if (tx1 < 0)
                return true;
            const uint32_t tilesX = static_cast<uint32_t>(tx1 - tx0 + 1);
            const uint32_t tilesY = static_cast<uint32_t>(ty1 - ty0 + 1);
            const uint32_t tileCount = tilesX * tilesY;
            // Words: [tileStart (tileCount+1)] [tilePrims] [cluts] [tileList]
            // One pass collects each primitive's tiles (edge-culled for triangles), then a counting sort
            // scatters them, keeping submission order within a tile.
            m_refTile.clear();
            m_refPrim.clear();
            m_words.assign(tileCount + 1u, 0u);
            for (uint32_t index = 0; index < m_prims.size(); ++index)
            {
                const GpuPrim &p = m_prims[index];
                if (p.pad0)
                    continue;
                const int ax = std::max(p.bx0, 0) / kTile - tx0, bx = std::min(p.bx1, kMaxCoord) / kTile - tx0;
                const int ay = std::max(p.by0, 0) / kTile - ty0, by = std::min(p.by1, kMaxCoord) / kTile - ty0;
                if (ax == bx && ay == by)
                {
                    const uint32_t t = static_cast<uint32_t>(ay) * tilesX + static_cast<uint32_t>(ax);
                    m_refTile.push_back(t);
                    m_refPrim.push_back(index);
                    ++m_words[t + 1u];
                    continue;
                }
                const bool tri = p.kind == 2u;
                for (int y = ay; y <= by; ++y)
                    for (int x = ax; x <= bx; ++x)
                        if (!tri || triangleTouchesTile(p, x + tx0, y + ty0))
                        {
                            const uint32_t t = static_cast<uint32_t>(y) * tilesX + static_cast<uint32_t>(x);
                            m_refTile.push_back(t);
                            m_refPrim.push_back(index);
                            ++m_words[t + 1u];
                        }
            }
            for (uint32_t i = 0; i < tileCount; ++i)
                m_words[i + 1u] += m_words[i];
            const uint32_t refs = m_words[tileCount];
            if (refs == 0u)
                return true;
            const uint32_t offTilePrims = tileCount + 1u;
            const uint32_t offCluts = offTilePrims + refs;
            const uint32_t offTileList = offCluts + static_cast<uint32_t>(cluts.size() * 256u);
            m_words.resize(offTileList);
            m_fill.assign(m_words.begin(), m_words.begin() + tileCount);
            for (size_t r = 0; r < m_refTile.size(); ++r)
                m_words[offTilePrims + m_fill[m_refTile[r]]++] = m_refPrim[r];
            if (!cluts.empty())
                std::memcpy(m_words.data() + offCluts, cluts.data(), cluts.size() * sizeof(cluts[0]));
            uint32_t groups = 0u;
            for (uint32_t i = 0; i < tileCount; ++i)
                if (m_words[i + 1u] != m_words[i])
                {
                    m_words.push_back(i);
                    ++groups;
                }
            const size_t primBytes = m_prims.size() * sizeof(GpuPrim);
            const size_t wordBytes = m_words.size() * sizeof(uint32_t);
            if (primBytes > kDynRange || wordBytes > kDynRange)
                return false; // too big for one dispatch: the CPU draws it

            const VkDeviceSize primOff = RingPut(m_prims.data(), primBytes);
            const VkDeviceSize wordOff = RingPut(m_words.data(), wordBytes);
            VkCommandBuffer cmd = OpenCommands();
            VkApi &a = m_api;
            if (textureFromSnapshot)
            {
                const uint32_t range[2] = {(snapshotFirstPage % 512u) * 512u, std::min<uint32_t>(snapshotPageCount, 512u) * 512u};
                bindSet(cmd, m_copy, 0, 0, 0);
                a.vkCmdPushConstants(cmd, m_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(range), range);
                a.vkCmdDispatch(cmd, (range[1] + 255u) / 256u, 1, 1);
                barrier(cmd);
            }
            const VkRasterParams params{static_cast<uint32_t>(tx0), static_cast<uint32_t>(ty0), tilesX, tilesY, ExperimentMode(),
                                        0u, offTilePrims, offCluts, offTileList};
            VkPipeline rasterPipe = m_raster;
            {
                uint64_t key = ~0ull;
                bool same = true;
                for (const GpuPrim &p : m_prims)
                {
                    if (p.pad0)
                        continue;
                    const uint64_t k = specKey(p);
                    if (key == ~0ull)
                        key = k;
                    else if (k != key)
                    {
                        same = false;
                        break;
                    }
                }
                if (same && key != ~0ull)
                    if (VkPipeline sp = SpecializedPipeline(key))
                    {
                        rasterPipe = sp;
                        ++m_specBatches;
                    }
            }
            bindSet(cmd, rasterPipe, textureFromSnapshot ? 1 : 0, primOff, wordOff);
            a.vkCmdPushConstants(cmd, m_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
            a.vkCmdDispatch(cmd, groups, 1, 1);
            barrier(cmd);
            if (++m_openCount >= kBatchesPerCommit)
                CommitOpen();
            m_stats.batches += 1u;
            m_stats.points += m_prims.size();
            m_stats.tileRefs += refs;
            m_expTileRefs += refs;
            m_stats.encodeNs += nowNs() - t0;
            return true;
        }

        bool Upload(uint32_t dbp, uint32_t dbw, uint32_t psm, uint32_t dsax, uint32_t dsay, uint32_t rrw, uint32_t startPixel,
                    const std::vector<uint32_t> &values) override
        {
            if (values.empty())
                return true;
            if (values.size() * sizeof(uint32_t) > kDynRange)
                return false;
            const VkUploadParams u{dbp, dbw, psm, dsax, dsay, rrw, startPixel, static_cast<uint32_t>(values.size())};
            const VkDeviceSize off = RingPut(values.data(), values.size() * sizeof(uint32_t));
            VkCommandBuffer cmd = OpenCommands();
            bindSet(cmd, m_upload, 0, 0, off);
            m_api.vkCmdPushConstants(cmd, m_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(u), &u);
            m_api.vkCmdDispatch(cmd, static_cast<uint32_t>((values.size() + 63u) / 64u), 1, 1);
            barrier(cmd);
            m_stats.uploads += 1u;
            return true;
        }

        // Copies VRAM, behind everything queued, into a host-visible slot; TakeCapture hands it over once the
        // GPU is done, so a vblank capture does not stall the GS thread on the GPU.
        bool QueueCapture(uint64_t tag) override
        {
            CaptureSlot *slot = nullptr;
            for (CaptureSlot &c : m_caps)
                if (!c.pending)
                {
                    slot = &c;
                    break;
                }
            if (!slot)
                return false;
            VkCommandBuffer cmd = OpenCommands();
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            m_api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                                       nullptr, 0, nullptr);
            VkBufferCopy region{0, 0, m_vramBytes};
            m_api.vkCmdCopyBuffer(cmd, m_vram, slot->buf, 1, &region);
            VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            m_api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0,
                                       nullptr);
            CommitOpen();
            slot->pending = true;
            slot->seq = m_submitSeq;
            slot->tag = tag;
            return true;
        }

        bool TakeCapture(std::vector<uint8_t> &out, uint64_t &tag) override
        {
            Poll();
            CaptureSlot *best = nullptr;
            for (CaptureSlot &c : m_caps)
                if (c.pending && c.seq <= m_doneSeq && (!best || c.seq > best->seq))
                    best = &c;
            if (!best)
                return false;
            // Older finished captures are superseded.
            for (CaptureSlot &c : m_caps)
                if (c.pending && c.seq <= best->seq)
                    c.pending = false;
            out.resize(m_vramBytes);
            std::memcpy(out.data(), best->map, m_vramBytes);
            tag = best->tag;
            return true;
        }

        void Kick() override
        {
            CommitOpen();
        }

        void Wait() override
        {
            CommitOpen();
            if (m_inflight.empty())
                return;
            const uint64_t t0 = nowNs();
            while (!m_inflight.empty())
                WaitOldest();
            m_stats.waitNs += nowNs() - t0;
        }

        bool Busy() const override
        {
            return m_open >= 0 || !m_inflight.empty();
        }

        Stats TakeStats() override
        {
            if (classStats() && !m_classRefs.empty())
            {
                std::vector<std::pair<uint64_t, uint64_t>> v(m_classRefs.begin(), m_classRefs.end());
                std::sort(v.begin(), v.end(), [](const auto &x, const auto &y) { return x.second > y.second; });
                uint64_t total = 0;
                for (const auto &e : v)
                    total += e.second;
                std::string line;
                char buf[160];
                for (size_t i = 0; i < v.size() && i < 8; ++i)
                {
                    const uint64_t k = v[i].first;
                    std::snprintf(buf, sizeof(buf), " [kind%llu fl=%03llx f%02llx t%02llx z%llu tfx%llu %.0f%% prims=%llu]",
                                  (unsigned long long)(k >> 40), (unsigned long long)((k >> 28) & 0xFFFu),
                                  (unsigned long long)((k >> 20) & 0xFFu), (unsigned long long)((k >> 12) & 0xFFu),
                                  (unsigned long long)((k >> 8) & 0xFu), (unsigned long long)(k & 0xFFu), 100.0 * v[i].second / total,
                                  (unsigned long long)m_classPrims[k]);
                    line += buf;
                }
                std::fprintf(stderr, "[gsgpu-class] specialized batches=%llu%s\n", (unsigned long long)m_specBatches, line.c_str());
                m_specBatches = 0;
                m_classRefs.clear();
                m_classPrims.clear();
            }
            Stats s = m_stats;
            m_stats = Stats{};
            return s;
        }

    private:
        static constexpr uint32_t kSlots = 24;          // command buffers in flight at most
        static constexpr uint32_t kBatchesPerCommit = 4;
        static constexpr VkDeviceSize kRingBytes = 96ull << 20;
        static constexpr VkDeviceSize kDynRange = 16ull << 20; // largest per-dispatch block

        struct Slot
        {
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
        };

        uint32_t pickMemoryType(uint32_t bits, VkMemoryPropertyFlags need, VkMemoryPropertyFlags want) const
        {
            uint32_t fallback = UINT32_MAX;
            for (uint32_t i = 0; i < m_memProps.memoryTypeCount; ++i)
            {
                if ((bits & (1u << i)) == 0u)
                    continue;
                const VkMemoryPropertyFlags f = m_memProps.memoryTypes[i].propertyFlags;
                if ((f & need) != need)
                    continue;
                if ((f & want) == want)
                    return i;
                if (fallback == UINT32_MAX)
                    fallback = i;
            }
            if (fallback == UINT32_MAX && need != 0u)
            {
                // Imported host memory may not be reported coherent; any visible type will do then.
                for (uint32_t i = 0; i < m_memProps.memoryTypeCount; ++i)
                    if ((bits & (1u << i)) != 0u)
                        return i;
            }
            return fallback;
        }

        bool makeBuffer(VkDeviceSize size, VkMemoryPropertyFlags need, VkMemoryPropertyFlags want, VkBuffer &buf,
                        VkDeviceMemory &mem, void **map, VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
        {
            VkApi &a = m_api;
            VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bci.size = size;
            bci.usage = usage;
            if (a.vkCreateBuffer(m_device, &bci, nullptr, &buf) != VK_SUCCESS)
                return false;
            VkMemoryRequirements req;
            a.vkGetBufferMemoryRequirements(m_device, buf, &req);
            uint32_t type = UINT32_MAX;
            for (uint32_t i = 0; i < m_memProps.memoryTypeCount && type == UINT32_MAX; ++i)
                if ((req.memoryTypeBits & (1u << i)) && (m_memProps.memoryTypes[i].propertyFlags & (need | want)) == (need | want))
                    type = i;
            for (uint32_t i = 0; i < m_memProps.memoryTypeCount && type == UINT32_MAX; ++i)
                if ((req.memoryTypeBits & (1u << i)) && (m_memProps.memoryTypes[i].propertyFlags & need) == need)
                    type = i;
            if (type == UINT32_MAX)
                return false;
            VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = type;
            if (a.vkAllocateMemory(m_device, &mai, nullptr, &mem) != VK_SUCCESS ||
                a.vkBindBufferMemory(m_device, buf, mem, 0) != VK_SUCCESS)
                return false;
            if (map && a.vkMapMemory(m_device, mem, 0, VK_WHOLE_SIZE, 0, map) != VK_SUCCESS)
                return false;
            return true;
        }

        VkPipeline makePipeline(const uint32_t *code, size_t bytes, const VkSpecializationInfo *spec = nullptr)
        {
            VkApi &a = m_api;
            VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            smi.codeSize = bytes;
            smi.pCode = code;
            VkShaderModule module;
            if (a.vkCreateShaderModule(m_device, &smi, nullptr, &module) != VK_SUCCESS)
                return VK_NULL_HANDLE;
            VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            cpi.stage.module = module;
            cpi.stage.pName = "main";
            cpi.stage.pSpecializationInfo = spec;
            cpi.layout = m_pipeLayout;
            VkPipeline pipe = VK_NULL_HANDLE;
            if (a.vkCreateComputePipelines(m_device, m_pipelineCache, 1, &cpi, nullptr, &pipe) != VK_SUCCESS)
                return VK_NULL_HANDLE;
            return pipe;
        }

        // ---- specialized raster pipelines ----
        // A batch whose primitives share kind, flags and formats draws with a pipeline built for exactly those
        // (specialization constants in gs_vk_raster.comp), which the shader compiler strips of every switch on
        // them. They are compiled on a background thread; until one is ready the batch uses the generic one.
        static uint64_t specKey(const GpuPrim &p)
        {
            return uint64_t(p.kind & 3u) | (uint64_t(p.flags & 0xFFFu) << 2) | (uint64_t(p.fpsm & 0x3Fu) << 14) |
                   (uint64_t(p.zpsm & 0x3Fu) << 20) | (uint64_t(p.tpsm & 0x3Fu) << 26) | (uint64_t(p.tfx & 3u) << 32) |
                   (uint64_t(p.ztestMethod & 3u) << 34);
        }

        VkPipeline SpecializedPipeline(uint64_t key)
        {
            static const bool off = []() { const char *v = std::getenv("PS2X_GPU_SPECIALIZE"); return v && v[0] == '0'; }();
            if (off)
                return VK_NULL_HANDLE;
            std::lock_guard<std::mutex> lock(m_specMutex);
            auto it = m_spec.find(key);
            if (it != m_spec.end())
                return it->second;
            if (m_spec.size() >= 512u)
                return VK_NULL_HANDLE;
            m_spec.emplace(key, VK_NULL_HANDLE); // pending
            m_specQueue.push_back(key);
            if (!m_specThread.joinable())
                m_specThread = std::thread([this] { SpecCompileLoop(); });
            m_specCv.notify_one();
            return VK_NULL_HANDLE;
        }

        void SpecCompileLoop()
        {
            for (;;)
            {
                uint64_t key;
                {
                    std::unique_lock<std::mutex> lock(m_specMutex);
                    m_specCv.wait(lock, [&] { return m_specStop || !m_specQueue.empty(); });
                    if (m_specStop)
                        return;
                    key = m_specQueue.front();
                    m_specQueue.pop_front();
                }
                const uint32_t values[8] = {1u,
                                            uint32_t(key & 3u),
                                            uint32_t((key >> 2) & 0xFFFu),
                                            uint32_t((key >> 14) & 0x3Fu),
                                            uint32_t((key >> 20) & 0x3Fu),
                                            uint32_t((key >> 26) & 0x3Fu),
                                            uint32_t((key >> 32) & 3u),
                                            uint32_t((key >> 34) & 3u)};
                VkSpecializationMapEntry entries[8];
                for (uint32_t i = 0; i < 8; ++i)
                    entries[i] = {i, i * 4u, 4u};
                VkSpecializationInfo si{8, entries, sizeof(values), values};
                const uint64_t t0 = nowNs();
                VkPipeline pipe = makePipeline(kGsVk_raster, sizeof(kGsVk_raster), &si);
                static std::atomic<int> logged{0};
                if (logged.fetch_add(1) < 40)
                    std::fprintf(stderr, "[gsgpu] specialized pipeline %09llx %s in %.0f ms\n", (unsigned long long)key,
                                 pipe ? "built" : "FAILED", (nowNs() - t0) / 1e6);
                std::lock_guard<std::mutex> lock(m_specMutex);
                m_spec[key] = pipe;
                if (pipe && std::find(m_knownKeys.begin(), m_knownKeys.end(), key) == m_knownKeys.end())
                {
                    m_knownKeys.push_back(key);
                    m_cacheDirty = true;
                }
                if (m_cacheDirty && m_specQueue.empty())
                {
                    SavePipelineCacheLocked();
                    m_cacheDirty = false;
                }
            }
        }

        // ---- pipeline cache on disk ----
        // PS2X_VK_CACHE (default ps2x_vk_cache.bin in the working directory) holds the driver's pipeline cache
        // and the specialization keys used, so later runs build every variant at start-up, from the cache.
        static std::string CachePath()
        {
            const char *v = std::getenv("PS2X_VK_CACHE");
            return v && *v ? std::string(v) : std::string("ps2x_vk_cache.bin");
        }

        void LoadPipelineCache()
        {
            std::vector<uint8_t> blob;
            if (FILE *f = std::fopen(CachePath().c_str(), "rb"))
            {
                uint32_t magic = 0, nkeys = 0;
                if (std::fread(&magic, 4, 1, f) == 1 && magic == kCacheMagic && std::fread(&nkeys, 4, 1, f) == 1 && nkeys < 4096u)
                {
                    m_knownKeys.resize(nkeys);
                    if (nkeys && std::fread(m_knownKeys.data(), 8, nkeys, f) != nkeys)
                        m_knownKeys.clear();
                    uint8_t buf[65536];
                    size_t n;
                    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
                        blob.insert(blob.end(), buf, buf + n);
                }
                std::fclose(f);
            }
            VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            ci.initialDataSize = blob.size();
            ci.pInitialData = blob.empty() ? nullptr : blob.data();
            if (m_api.vkCreatePipelineCache(m_device, &ci, nullptr, &m_pipelineCache) != VK_SUCCESS)
            {
                ci.initialDataSize = 0;
                ci.pInitialData = nullptr;
                if (m_api.vkCreatePipelineCache(m_device, &ci, nullptr, &m_pipelineCache) != VK_SUCCESS)
                    m_pipelineCache = VK_NULL_HANDLE;
            }
            std::fprintf(stderr, "[gsgpu] pipeline cache %s: %zu bytes, %zu known variants\n", CachePath().c_str(), blob.size(),
                         m_knownKeys.size());
        }

        void SavePipelineCache()
        {
            std::lock_guard<std::mutex> lock(m_specMutex);
            SavePipelineCacheLocked();
        }

        void SavePipelineCacheLocked()
        {
            if (!m_pipelineCache)
                return;
            size_t size = 0;
            if (m_api.vkGetPipelineCacheData(m_device, m_pipelineCache, &size, nullptr) != VK_SUCCESS)
                return;
            std::vector<uint8_t> blob(size);
            if (size && m_api.vkGetPipelineCacheData(m_device, m_pipelineCache, &size, blob.data()) != VK_SUCCESS)
                return;
            const std::string path = CachePath(), tmp = path + ".tmp";
            if (FILE *f = std::fopen(tmp.c_str(), "wb"))
            {
                const uint32_t magic = kCacheMagic, nkeys = static_cast<uint32_t>(m_knownKeys.size());
                std::fwrite(&magic, 4, 1, f);
                std::fwrite(&nkeys, 4, 1, f);
                if (nkeys)
                    std::fwrite(m_knownKeys.data(), 8, nkeys, f);
                if (size)
                    std::fwrite(blob.data(), 1, size, f);
                std::fclose(f);
                std::rename(tmp.c_str(), path.c_str());
            }
        }

        void bindSet(VkCommandBuffer cmd, VkPipeline pipe, int set, VkDeviceSize primOff, VkDeviceSize wordOff)
        {
            const uint32_t dyn[2] = {static_cast<uint32_t>(primOff), static_cast<uint32_t>(wordOff)};
            m_api.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
            m_api.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeLayout, 0, 1, &m_sets[set], 2, dyn);
        }

        // Each dispatch sees the writes of the ones before it.
        void barrier(VkCommandBuffer cmd)
        {
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            m_api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                                       0, nullptr, 0, nullptr);
        }

        // Copies per-batch data into the mapped ring. Wrapping waits for everything older.
        VkDeviceSize RingPut(const void *data, size_t size)
        {
            VkDeviceSize bytes = (size + 255u) & ~VkDeviceSize(255u);
            if (bytes == 0u)
                bytes = 256u;
            if (m_ringHead + bytes > kRingBytes)
            {
                Wait();
                m_ringHead = 0u;
                m_stats.ringWraps += 1u;
            }
            const VkDeviceSize off = m_ringHead;
            if (size != 0u)
                std::memcpy(m_ringBase + off, data, size);
            m_ringHead += bytes;
            return off;
        }

        VkCommandBuffer OpenCommands()
        {
            if (m_open < 0)
            {
                while (m_inflight.size() >= kSlots)
                    WaitOldest();
                const uint32_t s = m_nextSlot;
                m_nextSlot = (m_nextSlot + 1u) % kSlots;
                VkCommandBuffer cmd = m_slots[s].cmd;
                m_api.vkResetCommandBuffer(cmd, 0);
                VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                m_api.vkBeginCommandBuffer(cmd, &bi);
                if (m_queries)
                {
                    m_api.vkCmdResetQueryPool(cmd, m_queries, s * 2u, 2u);
                    m_api.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, s * 2u);
                }
                m_open = static_cast<int>(s);
                m_openCount = 0;
            }
            return m_slots[m_open].cmd;
        }

        void CommitOpen()
        {
            if (m_open < 0)
                return;
            const uint32_t s = static_cast<uint32_t>(m_open);
            VkCommandBuffer cmd = m_slots[s].cmd;
            // The CPU reads VRAM after the fence.
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
            m_api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                                       0, nullptr);
            if (m_queries)
                m_api.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, s * 2u + 1u);
            m_api.vkEndCommandBuffer(cmd);
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            m_api.vkResetFences(m_device, 1, &m_slots[s].fence);
            if (m_api.vkQueueSubmit(m_queue, 1, &si, m_slots[s].fence) != VK_SUCCESS)
            {
                static std::atomic<int> logged{0};
                if (logged.fetch_add(1) < 5)
                    std::fprintf(stderr, "[gsgpu] vkQueueSubmit failed\n");
            }
            ++m_submitSeq;
            m_inflight.push_back({s, m_submitSeq});
            m_open = -1;
            m_openCount = 0;
        }

        // Retires command buffers the GPU has finished, without waiting.
        void Poll()
        {
            while (!m_inflight.empty() && m_api.vkGetFenceStatus(m_device, m_slots[m_inflight.front().first].fence) == VK_SUCCESS)
                WaitOldest();
        }

        void WaitOldest()
        {
            const uint32_t s = m_inflight.front().first;
            m_doneSeq = std::max(m_doneSeq, m_inflight.front().second);
            m_inflight.pop_front();
            m_api.vkWaitForFences(m_device, 1, &m_slots[s].fence, VK_TRUE, UINT64_MAX);
            if (m_queries)
            {
                uint64_t ts[2] = {0, 0};
                if (m_api.vkGetQueryPoolResults(m_device, m_queries, s * 2u, 2u, sizeof(ts), ts, sizeof(uint64_t),
                                                VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
                    ts[1] > ts[0])
                {
                    const uint64_t mask = m_timestampBits >= 64u ? ~0ull : ((1ull << m_timestampBits) - 1ull);
                    const uint64_t ns = static_cast<uint64_t>(static_cast<double>((ts[1] - ts[0]) & mask) * m_timestampPeriod);
                    m_stats.gpuNs += ns;
                    m_expGpuNs += ns;
                }
            }
        }

        // PS2X_GPU_EXPERIMENT=<start seconds>: cycle the shader's timing modes every 10 s and log the GPU
        // time of each window (rendering is wrong in modes 1 and 2).
        uint32_t ExperimentMode()
        {
            static const double start = []() { const char *v = std::getenv("PS2X_GPU_EXPERIMENT"); return v ? std::atof(v) : -1.0; }();
            if (start < 0.0)
                return 0u;
            static const uint64_t t0 = nowNs();
            const double secs = (nowNs() - t0) / 1e9;
            if (secs < start)
                return 0u;
            const uint32_t window = static_cast<uint32_t>((secs - start) / 10.0);
            if (window != m_expWindow)
            {
                if (m_expWindow != ~0u)
                    std::fprintf(stderr, "[gsgpu-exp] mode=%u gpu=%.1f%% batches=%llu tileRefs=%llu\n", m_expWindow % 3u,
                                 m_expGpuNs / 1e7 / 10.0, (unsigned long long)m_expBatches, (unsigned long long)m_expTileRefs);
                m_expWindow = window;
                m_expGpuNs = m_expBatches = m_expTileRefs = 0u;
            }
            ++m_expBatches;
            return window % 3u;
        }

        VkApi m_api;
        VkInstance m_instance = VK_NULL_HANDLE;
        VkPhysicalDevice m_gpu = VK_NULL_HANDLE;
        VkDevice m_device = VK_NULL_HANDLE;
        VkQueue m_queue = VK_NULL_HANDLE;
        uint32_t m_queueFamily = 0, m_timestampBits = 0;
        float m_timestampPeriod = 1.0f;
        VkDeviceSize m_storageAlign = 256u;
        VkPhysicalDeviceMemoryProperties m_memProps{};
        VkBuffer m_vram = VK_NULL_HANDLE, m_snapshot = VK_NULL_HANDLE, m_ring = VK_NULL_HANDLE;
        VkDeviceMemory m_vramMem = VK_NULL_HANDLE, m_snapshotMem = VK_NULL_HANDLE, m_ringMem = VK_NULL_HANDLE;
        size_t m_vramBytes = 0;
        uint8_t *m_ringBase = nullptr;
        VkDeviceSize m_ringHead = 0u;
        VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
        VkPipelineLayout m_pipeLayout = VK_NULL_HANDLE;
        VkPipeline m_raster = VK_NULL_HANDLE, m_upload = VK_NULL_HANDLE, m_copy = VK_NULL_HANDLE;
        VkDescriptorPool m_pool = VK_NULL_HANDLE;
        VkDescriptorSet m_sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkCommandPool m_cmdPool = VK_NULL_HANDLE;
        VkQueryPool m_queries = VK_NULL_HANDLE;
        Slot m_slots[kSlots];
        uint32_t m_nextSlot = 0;
        int m_open = -1;
        uint32_t m_openCount = 0;
        std::deque<std::pair<uint32_t, uint64_t>> m_inflight; // command slot, submission number
        uint64_t m_submitSeq = 0, m_doneSeq = 0;
        struct CaptureSlot
        {
            VkBuffer buf = VK_NULL_HANDLE;
            VkDeviceMemory mem = VK_NULL_HANDLE;
            const uint8_t *map = nullptr;
            uint64_t seq = 0, tag = 0;
            bool pending = false;
        };
        CaptureSlot m_caps[3];
        std::vector<GpuPrim> m_prims;
        std::vector<uint32_t> m_words;
        std::vector<uint32_t> m_fill;
        std::vector<uint32_t> m_refTile, m_refPrim;
        uint32_t m_expWindow = ~0u;
        uint64_t m_expGpuNs = 0, m_expBatches = 0, m_expTileRefs = 0;
        static bool classStats()
        {
            static const bool on = []() { const char *v = std::getenv("PS2X_GPU_CLASS_STATS"); return v && v[0] == '1'; }();
            return on;
        }
        std::unordered_map<uint64_t, uint64_t> m_classRefs, m_classPrims;
        static constexpr uint32_t kCacheMagic = 0x31435650u; // "PVC1"; bump when the shader changes meaningfully
        VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;
        std::vector<uint64_t> m_knownKeys;
        bool m_cacheDirty = false;
        std::mutex m_specMutex;
        std::condition_variable m_specCv;
        std::deque<uint64_t> m_specQueue;
        std::unordered_map<uint64_t, VkPipeline> m_spec;
        std::thread m_specThread;
        bool m_specStop = false;
        uint64_t m_specBatches = 0;
        Stats m_stats{};
    };
}

namespace GSMetal
{
    std::unique_ptr<Raster> Raster::Create(uint8_t *vram, size_t bytes)
    {
        auto raster = std::make_unique<VulkanRaster>();
        if (!raster->Init(vram, bytes))
            return nullptr;
        return raster;
    }

    bool Enabled()
    {
        static const bool on = []()
        {
            const char *v = std::getenv("PS2X_GS_GPU");
            return v && v[0] == '1';
        }();
        return on;
    }

    uint32_t ValidateEvery()
    {
        static const uint32_t every = []() -> uint32_t
        {
            const char *v = std::getenv("PS2X_GS_GPU_VALIDATE");
            return v ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : 0u;
        }();
        return every;
    }
}
