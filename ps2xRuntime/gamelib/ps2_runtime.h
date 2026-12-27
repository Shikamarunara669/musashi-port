// The runtime as the game library sees it: the CPU's registers and calls into the program (game_api.h).
// ps2x_context.inl is cut out of include/ps2_runtime.h by musashi/tools/make_game.py.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <utility>
#if defined(USE_SSE2NEON)
#include "sse2neon.h"
#else
#include <immintrin.h>
#endif
#include "game_api.h"
#include "runtime/ps2_address.h"
#include "ps2x_context.inl"

extern const Ps2xHostApi *g_host;

class PS2Runtime
{
public:
    using RecompiledFunction = Ps2xGuestFn;
    enum class GuestBranchKind { DirectJump, DirectCall, IndirectJump, IndirectCall, Return };
    static inline bool isSpecialAddress(uint32_t a) { return Ps2IsSpecialAddress(a); }
    inline bool dispatchGuestBranch(uint8_t *m, R5900Context *c, uint32_t t, uint32_t s, uint32_t f, GuestBranchKind k, const char *n) { return g_host->dispatch(this, m, c, t, s, f, static_cast<int32_t>(k), n); }
    inline bool eeCheckpointDue(uint32_t n = 32u) { return g_host->checkpoint(this, n); }
    inline void SignalException(R5900Context *c, PS2Exception e) { g_host->exception(this, c, static_cast<int32_t>(e)); }
    inline void handleSyscall(uint8_t *m, R5900Context *c, uint32_t id) { g_host->syscall(this, m, c, id); }
    inline void executeVU0Microprogram(uint8_t *m, R5900Context *c, uint32_t a) { g_host->vu0(this, m, c, a); }
    inline void handleBreak(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 0); }
    inline void handleTrap(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 1); }
    inline void handleTLBR(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 2); }
    inline void handleTLBWI(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 3); }
    inline void handleTLBWR(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 4); }
    inline void handleTLBP(uint8_t *m, R5900Context *c) { g_host->rare(this, m, c, 5); }
    inline void clearLLBit(R5900Context *c) { g_host->rare(this, nullptr, c, 6); }
    inline void unhandled(R5900Context *c, const char *what) { g_host->unhandled(this, c, what); }
    inline uint8_t Load8(uint8_t *m, R5900Context *c, uint32_t a) { return static_cast<uint8_t>(g_host->load(this, m, c, a, 1)); }
    inline uint16_t Load16(uint8_t *m, R5900Context *c, uint32_t a) { return static_cast<uint16_t>(g_host->load(this, m, c, a, 2)); }
    inline uint32_t Load32(uint8_t *m, R5900Context *c, uint32_t a) { return static_cast<uint32_t>(g_host->load(this, m, c, a, 4)); }
    inline uint64_t Load64(uint8_t *m, R5900Context *c, uint32_t a) { return g_host->load(this, m, c, a, 8); }
    inline __m128i Load128(uint8_t *m, R5900Context *c, uint32_t a) { __m128i v; g_host->load128(this, m, c, a, &v); return v; }
    inline void Store8(uint8_t *m, R5900Context *c, uint32_t a, uint8_t v) { g_host->store(this, m, c, a, 1, v); }
    inline void Store16(uint8_t *m, R5900Context *c, uint32_t a, uint16_t v) { g_host->store(this, m, c, a, 2, v); }
    inline void Store32(uint8_t *m, R5900Context *c, uint32_t a, uint32_t v) { g_host->store(this, m, c, a, 4, v); }
    inline void Store64(uint8_t *m, R5900Context *c, uint32_t a, uint64_t v) { g_host->store(this, m, c, a, 8, v); }
    inline void Store128(uint8_t *m, R5900Context *c, uint32_t a, __m128i v) { g_host->store128(this, m, c, a, &v); }
    inline bool replaceFunction(uint32_t a, RecompiledFunction f) { return g_host->replace(this, a, f); }
    struct Memory { PS2Runtime *rt; inline uint8_t *getVU0Data() const { return g_host->vu0Data(rt); } };
    inline Memory memory() { return Memory{this}; }
};
#define PS_LOG_ENTRY(name) ((void)0)
extern const uint32_t g_ps2RecompiledFunctionTableBase, g_ps2RecompiledFunctionTableEnd, g_ps2RecompiledFunctionTableSlotCount;
extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];
