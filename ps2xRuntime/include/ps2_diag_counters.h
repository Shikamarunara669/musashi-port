#pragma once

// Cheap process-wide counters for PS2X_PERF_LOG diagnostics (printed with the [perf] line).
// Relaxed atomics: they only ever feed a log line.
#include <atomic>
#include <cstdint>

namespace ps2_diag
{
    struct Counters
    {
        std::atomic<uint64_t> rpcCalls{0};
        std::atomic<uint64_t> rpcWithEnd{0};
        std::atomic<uint64_t> rpcQueued{0};
        std::atomic<uint64_t> rpcQueuedRun{0};
        std::atomic<uint64_t> rpcInline{0};
        std::atomic<uint64_t> mpegGetPicture{0};
        std::atomic<uint64_t> mpegFrames{0};
        std::atomic<uint64_t> mpegWaitExternal{0};
        std::atomic<uint64_t> mpegWaitVSync{0};
        std::atomic<uint64_t> mpegDemux{0};
        std::atomic<uint64_t> mpegAddBs{0};
        std::atomic<uint64_t> mpegIsEnd{0};
        std::atomic<uint64_t> cdStBytes{0};
        std::atomic<uint64_t> cdStReads{0};
        std::atomic<uint64_t> mpegQueueDepth{0};
        std::atomic<uint32_t> lastQClient{0};
        std::atomic<uint32_t> lastQSid{0};
        std::atomic<uint32_t> lastQRpc{0};
        std::atomic<uint32_t> lastQFn{0};
        std::atomic<uint32_t> lastQParam{0};
        std::atomic<uint32_t> lastQParentPc{0};
        std::atomic<uint32_t> lastQParentRa{0};
        std::atomic<uint32_t> lastQParentSp{0};
    };

    inline Counters &counters()
    {
        static Counters c;
        return c;
    }

    inline void bump(std::atomic<uint64_t> &c, uint64_t n = 1u)
    {
        c.fetch_add(n, std::memory_order_relaxed);
    }
}
