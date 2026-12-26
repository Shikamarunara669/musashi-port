#pragma once
// paraLLEl-GS bridge (gs_pgs_bridge.cpp). PS2X_GS_PGS=1 hands GS emulation to paraLLEl-GS (Vulkan compute);
// without it, or when the build has no third_party/parallel-gs, everything here is inert.
#include <cstdint>
#include <vector>

struct GSRegisters;

namespace GSPgs
{
    // PS2X_GS_PGS=1.
    bool Requested();
    // Starts paraLLEl-GS (once). False when not requested or it could not start (then the built-in GS draws).
    bool Start(GSRegisters *regs);
    // True once started: the front end forwards GIF data and register writes here instead of drawing.
    bool Active();
    // Raw GIF data of one path, in stream order.
    void Gif(uint32_t path, const uint8_t *data, uint32_t bytes);
    // A GS register written directly (not through a GIF packet).
    void WriteRegister(uint8_t reg, uint64_t value);
    // Local->host transfer data (TRXDIR = 1); waits for everything queued before it. bytes: multiple of 16.
    uint32_t ReadFifo(uint8_t *dst, uint32_t bytes);
    // Batching for one producer thread (the MTVU worker): Gif() calls from it are gathered and handed to
    // paraLLEl-GS in one piece per FlushThreadBatch() (end of each work item) instead of per packet.
    void BeginThreadBatch();
    void FlushThreadBatch();
    // The newest scanned-out frame (RGBA8, width*height*4) if newer than serial (updated).
    bool LatestFrame(std::vector<uint8_t> &rgba, uint32_t &width, uint32_t &height, uint64_t &serial);
}
