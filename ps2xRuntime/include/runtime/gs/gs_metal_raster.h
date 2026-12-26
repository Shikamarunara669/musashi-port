#pragma once

// GS rasterization on the GPU (Vulkan compute, gs_vk_raster.cpp; MoltenVK on macOS). It draws the batches
// GSCpuBackend queues as "untracked" (one colour/depth target, no texture page that the batch writes)
// straight into the GS VRAM, which is imported into Vulkan as host memory. (The namespace keeps its old
// name from the first, Metal-only version.) Per pixel, primitives are applied
// in submission order, so the result matches drawing them one after another on the CPU.
//
// PS2X_GS_GPU=1 turns it on; PS2X_GS_GPU_VALIDATE=N also draws every Nth GPU batch on the CPU and
// reports the bytes that differ.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "runtime/gs/gs_types.h"

namespace GSMetal
{
    class Raster
    {
    public:
        // Null when no Vulkan device can import vram, or the pipelines cannot be created.
        static std::unique_ptr<Raster> Create(uint8_t *vram, size_t bytes);
        virtual ~Raster() = default;

        // Whether every primitive draws to a target format the GPU path supports.
        virtual bool CanDraw(const std::vector<GSPrimitiveBatch> &prims) const = 0;

        // Starts drawing; returns false (drawing nothing) if the batch could not be encoded.
        // textureFromSnapshot: textures are read from a copy of VRAM taken (on the GPU, in order) just before
        // the batch, for primitives that sample what they draw (copy strips).
        virtual bool Submit(const std::vector<GSPrimitiveBatch> &prims,
                            const std::vector<std::array<uint32_t, 256>> &cluts,
                            const std::vector<int32_t> &clutIndex, bool textureFromSnapshot = false,
                            uint32_t snapshotFirstPage = 0u, uint32_t snapshotPageCount = 512u) = 0;

        // Queues a host->local upload behind the batches already submitted: values[i] is the
        // value of pixel (startPixel + i) of the transfer rectangle, as PixelStorageTraits::Write takes it.
        virtual bool Upload(uint32_t dbp, uint32_t dbw, uint32_t psm, uint32_t dsax, uint32_t dsay, uint32_t rrw,
                            uint32_t startPixel, const std::vector<uint32_t> &values) = 0;

        // Queues a copy of all of VRAM behind the work already submitted (for presentation) and starts the GPU.
        // False when no capture slot is free; the caller then captures synchronously.
        virtual bool QueueCapture(uint64_t tag) { (void)tag; return false; }
        // Without waiting: the newest queued capture the GPU has finished, copied into out (tag as queued).
        virtual bool TakeCapture(std::vector<uint8_t> &out, uint64_t &tag) { (void)out; (void)tag; return false; }

        // Starts the GPU on whatever has been queued so far (batches are committed in groups).
        virtual void Kick() = 0;

        // Blocks until the last submitted batch has been written to VRAM.
        virtual void Wait() = 0;
        virtual bool Busy() const = 0;

        struct Stats
        {
            uint64_t batches = 0, uploads = 0, ringWraps = 0, prims = 0, points = 0, tileRefs = 0, waitNs = 0, encodeNs = 0, gpuNs = 0;
        };
        virtual Stats TakeStats() = 0;
    };

    bool Enabled();
    // PS2X_GS_GPU_VALIDATE=N: redraw every Nth GPU batch on the CPU and compare (0 = never).
    uint32_t ValidateEvery();
}
