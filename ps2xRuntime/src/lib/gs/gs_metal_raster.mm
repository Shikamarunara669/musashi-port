// Metal compute rasterizer for GSCpuBackend's untracked batches. See gs_metal_raster.h.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "runtime/gs/gs_metal_raster.h"
#include "runtime/gs/ps2_gs_common.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

namespace
{
#include "gs_metal_shader.inc" // kGsMetalSource

#include "gs_gpu_pack.inc"

    class MetalRaster final : public GSMetal::Raster
    {
    public:
        bool Init(uint8_t *vram, size_t bytes)
        {
            @autoreleasepool
            {
                m_device = MTLCreateSystemDefaultDevice();
                if (!m_device)
                {
                    std::fprintf(stderr, "[gsgpu] no Metal device\n");
                    return false;
                }
                if ((reinterpret_cast<uintptr_t>(vram) % 16384u) != 0u || (bytes % 16384u) != 0u)
                {
                    std::fprintf(stderr, "[gsgpu] VRAM %p is not page aligned\n", static_cast<void *>(vram));
                    return false;
                }
                MTLCompileOptions *options = [MTLCompileOptions new];
                options.fastMathEnabled = NO;
                NSError *error = nil;
                id<MTLLibrary> library = [m_device newLibraryWithSource:[NSString stringWithUTF8String:kGsMetalSource]
                                                                options:options
                                                                  error:&error];
                if (!library)
                {
                    std::fprintf(stderr, "[gsgpu] shader compile failed: %s\n", error ? error.localizedDescription.UTF8String : "?");
                    return false;
                }
                id<MTLFunction> fn = [library newFunctionWithName:@"gsRasterTiles"];
                m_pipeline = [m_device newComputePipelineStateWithFunction:fn error:&error];
                if (!m_pipeline)
                {
                    std::fprintf(stderr, "[gsgpu] pipeline failed: %s\n", error ? error.localizedDescription.UTF8String : "?");
                    return false;
                }
                m_copyPipeline = [m_device newComputePipelineStateWithFunction:[library newFunctionWithName:@"gsCopy"] error:&error];
                m_snapshot = [m_device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
                m_vramBytes = bytes;
                if (!m_copyPipeline || !m_snapshot)
                {
                    std::fprintf(stderr, "[gsgpu] snapshot setup failed\n");
                    return false;
                }
                id<MTLFunction> up = [library newFunctionWithName:@"gsUpload"];
                m_uploadPipeline = [m_device newComputePipelineStateWithFunction:up error:&error];
                if (!m_uploadPipeline)
                {
                    std::fprintf(stderr, "[gsgpu] upload pipeline failed: %s\n", error ? error.localizedDescription.UTF8String : "?");
                    return false;
                }
                m_queue = [m_device newCommandQueue];
                m_ring = [m_device newBufferWithLength:kRingBytes options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
                if (!m_ring)
                {
                    std::fprintf(stderr, "[gsgpu] could not allocate the upload ring\n");
                    return false;
                }
                m_ringBase = static_cast<uint8_t *>(m_ring.contents);
                m_vram = [m_device newBufferWithBytesNoCopy:vram length:bytes options:MTLResourceStorageModeShared deallocator:nil];
                if (!m_vram)
                {
                    std::fprintf(stderr, "[gsgpu] could not wrap VRAM\n");
                    return false;
                }
                std::fprintf(stderr, "[gsgpu] Metal rasterizer on %s (threads/group %lu)\n", m_device.name.UTF8String,
                             static_cast<unsigned long>(m_pipeline.maxTotalThreadsPerThreadgroup));
                return true;
            }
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

            // Bin by 16x16 tile over the batch's bounds, keeping submission order within each tile.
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
            m_tileStart.assign(tileCount + 1u, 0u);
            for (const GpuPrim &p : m_prims)
            {
                if (p.pad0)
                    continue;
                const int ax = std::max(p.bx0, 0) / kTile - tx0, bx = std::min(p.bx1, kMaxCoord) / kTile - tx0;
                const int ay = std::max(p.by0, 0) / kTile - ty0, by = std::min(p.by1, kMaxCoord) / kTile - ty0;
                for (int y = ay; y <= by; ++y)
                    for (int x = ax; x <= bx; ++x)
                        ++m_tileStart[static_cast<uint32_t>(y) * tilesX + static_cast<uint32_t>(x) + 1u];
            }
            for (uint32_t i = 0; i < tileCount; ++i)
                m_tileStart[i + 1u] += m_tileStart[i];
            m_tilePrims.resize(m_tileStart[tileCount]);
            m_fill.assign(m_tileStart.begin(), m_tileStart.end() - 1);
            for (uint32_t index = 0; index < m_prims.size(); ++index)
            {
                const GpuPrim &p = m_prims[index];
                if (p.pad0)
                    continue;
                const int ax = std::max(p.bx0, 0) / kTile - tx0, bx = std::min(p.bx1, kMaxCoord) / kTile - tx0;
                const int ay = std::max(p.by0, 0) / kTile - ty0, by = std::min(p.by1, kMaxCoord) / kTile - ty0;
                for (int y = ay; y <= by; ++y)
                    for (int x = ax; x <= bx; ++x)
                        m_tilePrims[m_fill[static_cast<uint32_t>(y) * tilesX + static_cast<uint32_t>(x)]++] = index;
            }
            if (m_tilePrims.empty())
                return true;
            m_tileList.clear();
            for (uint32_t i = 0; i < tileCount; ++i)
                if (m_tileStart[i + 1u] != m_tileStart[i])
                    m_tileList.push_back(i);

            @autoreleasepool
            {
                const size_t primOff = RingPut(m_prims.data(), m_prims.size() * sizeof(GpuPrim));
                const size_t startOff = RingPut(m_tileStart.data(), m_tileStart.size() * sizeof(uint32_t));
                const size_t listOff = RingPut(m_tilePrims.data(), m_tilePrims.size() * sizeof(uint32_t));
                const size_t clutOff = cluts.empty() ? primOff : RingPut(cluts.data(), cluts.size() * sizeof(cluts[0]));
                const size_t tileListOff = RingPut(m_tileList.data(), m_tileList.size() * sizeof(uint32_t));
                GpuParams params{static_cast<uint32_t>(tx0), static_cast<uint32_t>(ty0), tilesX, tilesY, ExperimentMode()};
                // Batches share one command buffer and one serial compute encoder (each dispatch sees the
                // writes of the ones before it) until someone needs VRAM or kBatchesPerCommit pile up.
                id<MTLComputeCommandEncoder> enc = OpenEncoder();
                if (textureFromSnapshot)
                {
                    [enc setComputePipelineState:m_copyPipeline];
                    [enc setBuffer:m_vram offset:0 atIndex:0];
                    [enc setBuffer:m_snapshot offset:0 atIndex:1];
                    // Only the pages the group samples need the copy (8 KB = 512 units per page).
                    const uint32_t range[2] = {(snapshotFirstPage % 512u) * 512u, std::min<uint32_t>(snapshotPageCount, 512u) * 512u};
                    [enc setBytes:range length:sizeof(range) atIndex:2];
                    const NSUInteger n = range[1];
                    [enc dispatchThreadgroups:MTLSizeMake((n + 255u) / 256u, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
                    [enc setBuffer:m_vram offset:0 atIndex:0];
                }
                [enc setComputePipelineState:m_pipeline];
                [enc setBuffer:(textureFromSnapshot ? m_snapshot : m_vram) offset:0 atIndex:7];
                [enc setBuffer:m_ring offset:primOff atIndex:1];
                [enc setBuffer:m_ring offset:startOff atIndex:2];
                [enc setBuffer:m_ring offset:listOff atIndex:3];
                [enc setBuffer:m_ring offset:clutOff atIndex:4];
                [enc setBytes:&params length:sizeof(params) atIndex:5];
                [enc setBuffer:m_ring offset:tileListOff atIndex:6];
                [enc dispatchThreadgroups:MTLSizeMake(m_tileList.size(), 1, 1) threadsPerThreadgroup:MTLSizeMake(kTile, kTile, 1)];
                if (++m_openCount >= kBatchesPerCommit)
                    CommitOpen();
            }
            m_stats.batches += 1u;
            m_stats.points += m_prims.size();
            m_stats.tileRefs += m_tilePrims.size();
            m_expTileRefs += m_tilePrims.size();
            m_stats.encodeNs += nowNs() - t0;
            return true;
        }

        // Copies per-batch data into the shared ring. Space is reused once the command buffers that read
        // it have completed; wrapping waits for everything older (rare: the ring holds ~a second of data).
        size_t RingPut(const void *data, size_t size)
        {
            size_t bytes = (size + 255u) & ~size_t(255u);
            if (bytes == 0u)
                bytes = 256u;
            if (bytes > kRingBytes)
                bytes = kRingBytes; // cannot happen with the batch limits; keeps the arithmetic safe
            if (m_ringHead + bytes > kRingBytes)
            {
                // Everything in flight and the open command buffer may still read the start of the ring.
                Wait();
                m_ringHead = 0u;
                m_stats.ringWraps += 1u;
            }
            const size_t off = m_ringHead;
            if (size != 0u)
                std::memcpy(m_ringBase + off, data, std::min(size, bytes));
            m_ringHead += bytes;
            return off;
        }

        id<MTLComputeCommandEncoder> OpenEncoder()
        {
            if (!m_open)
            {
                while (m_inflight.size() >= kMaxInFlight)
                    WaitOldest();
                m_open = [m_queue commandBuffer];
                m_openEncoder = [m_open computeCommandEncoder];
                [m_openEncoder setBuffer:m_vram offset:0 atIndex:0];
                m_openCount = 0;
            }
            return m_openEncoder;
        }

        bool Upload(uint32_t dbp, uint32_t dbw, uint32_t psm, uint32_t dsax, uint32_t dsay, uint32_t rrw, uint32_t startPixel,
                    const std::vector<uint32_t> &values) override
        {
            if (values.empty())
                return true;
            @autoreleasepool
            {
                struct
                {
                    uint32_t dbp, dbw, psm, dsax, dsay, rrw, start, count;
                } u{dbp, dbw, psm, dsax, dsay, rrw, startPixel, static_cast<uint32_t>(values.size())};
                // Ring space first: making room can commit the open encoder.
                const bool inline_ = values.size() * sizeof(uint32_t) <= 4096u;
                const size_t off = inline_ ? 0u : RingPut(values.data(), values.size() * sizeof(uint32_t));
                id<MTLComputeCommandEncoder> enc = OpenEncoder();
                [enc setComputePipelineState:m_uploadPipeline];
                if (inline_)
                    [enc setBytes:values.data() length:values.size() * sizeof(uint32_t) atIndex:1];
                else
                    [enc setBuffer:m_ring offset:off atIndex:1];
                [enc setBytes:&u length:sizeof(u) atIndex:2];
                const NSUInteger n = values.size();
                [enc dispatchThreadgroups:MTLSizeMake((n + 63u) / 64u, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                // Uploads are small; only raster batches count towards committing the command buffer.
            }
            m_stats.uploads += 1u;
            return true;
        }

        void Kick() override
        {
            CommitOpen();
        }

        void CommitOpen()
        {
            if (!m_open)
                return;
            [m_openEncoder endEncoding];
            [m_open commit];
            m_inflight.push_back(m_open);
            m_open = nil;
            m_openEncoder = nil;
            m_openCount = 0;
        }

        // PS2X_GPU_EXPERIMENT=<start seconds>: from then on, cycle the kernel's timing modes every 10 s and log
        // the GPU time of each window (rendering is wrong in modes 1 and 2).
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
            const uint32_t mode = window % 3u;
            if (window != m_expWindow)
            {
                if (m_expWindow != ~0u)
                    std::fprintf(stderr, "[gsgpu-exp] mode=%u gpu=%.1f%% batches=%llu tileRefs=%llu\n", m_expWindow % 3u,
                                 m_expGpuNs / 1e7 / 10.0, (unsigned long long)m_expBatches, (unsigned long long)m_expTileRefs);
                m_expWindow = window;
                m_expGpuNs = m_expBatches = m_expTileRefs = 0u;
            }
            ++m_expBatches;
            return mode;
        }
        uint32_t m_expWindow = ~0u;
        uint64_t m_expGpuNs = 0, m_expBatches = 0, m_expTileRefs = 0;

        void WaitOldest()
        {
            id<MTLCommandBuffer> cb = m_inflight.front();
            m_inflight.pop_front();
            [cb waitUntilCompleted];
            if (cb.status == MTLCommandBufferStatusError)
            {
                static std::atomic<int> logged{0};
                if (logged.fetch_add(1) < 5)
                    std::fprintf(stderr, "[gsgpu] command buffer failed: %s\n",
                                 cb.error ? cb.error.localizedDescription.UTF8String : "?");
            }
            else
            {
                const double gpu = cb.GPUEndTime - cb.GPUStartTime;
                if (gpu > 0.0)
                {
                    m_stats.gpuNs += static_cast<uint64_t>(gpu * 1e9);
                    m_expGpuNs += static_cast<uint64_t>(gpu * 1e9);
                }
            }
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
            return m_open != nil || !m_inflight.empty();
        }

        Stats TakeStats() override
        {
            Stats s = m_stats;
            m_stats = Stats{};
            return s;
        }

    private:
        id<MTLDevice> m_device = nil;
        id<MTLCommandQueue> m_queue = nil;
        id<MTLComputePipelineState> m_pipeline = nil;
        id<MTLComputePipelineState> m_uploadPipeline = nil;
        id<MTLComputePipelineState> m_copyPipeline = nil;
        id<MTLBuffer> m_snapshot = nil;
        size_t m_vramBytes = 0;
        id<MTLBuffer> m_vram = nil;
        static constexpr size_t kMaxInFlight = 24;
        static constexpr uint32_t kBatchesPerCommit = 4;
        id<MTLCommandBuffer> m_open = nil;
        id<MTLComputeCommandEncoder> m_openEncoder = nil;
        uint32_t m_openCount = 0;
        std::vector<uint32_t> m_tileList;
        std::deque<id<MTLCommandBuffer>> m_inflight;
        static constexpr size_t kRingBytes = 96u << 20;
        id<MTLBuffer> m_ring = nil;
        uint8_t *m_ringBase = nullptr;
        size_t m_ringHead = 0u;
        std::vector<GpuPrim> m_prims;
        std::vector<uint32_t> m_tileStart;
        std::vector<uint32_t> m_tilePrims;
        std::vector<uint32_t> m_fill;
        Stats m_stats{};
    };
}

namespace GSMetal
{
    std::unique_ptr<Raster> Raster::Create(uint8_t *vram, size_t bytes)
    {
        auto raster = std::make_unique<MetalRaster>();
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
