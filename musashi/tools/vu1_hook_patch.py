import sys
p=sys.argv[1]
s=open(p).read()
# forward decl + helpers before execute()
anchor='void VU1Interpreter::execute(uint8_t *vuCode, uint32_t codeSize,'
assert s.count(anchor)==1
helpers=r'''// ---- Compiled VU1 microprograms (console/tools/vu1gen.py). PS2X_VU_COMPILED=1 runs a translated program when the
// loaded code image is one we have; PS2X_VU_VERIFY=1 also runs the interpreter and compares VU memory and registers.
#include "vu1_compiled_common.h"
using VuCompiledFn = bool (*)(VuCompiledCtx &, uint32_t);
static VuCompiledFn vu1CompiledLookup(uint64_t hash);
namespace
{
    struct VuKickUser
    {
        uint8_t *mem;
        uint32_t size;
        PS2Memory *memory;
        GS *gs;
        bool send;
        uint64_t packets;
        uint64_t hash;
    };
    void vuCompiledKick(void *userPtr, uint32_t qwordAddress)
    {
        VuKickUser &u = *static_cast<VuKickUser *>(userPtr);
        static thread_local std::vector<uint8_t> packet;
        packet.clear();
        uint32_t addr = (qwordAddress * 16u) % u.size;
        for (int guard = 0; guard < 4096; ++guard)
        {
            uint8_t tag[16];
            for (uint32_t k = 0; k < 16u; ++k)
                tag[k] = u.mem[(addr + k) % u.size];
            uint64_t lo;
            std::memcpy(&lo, tag, 8);
            const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
            const uint32_t fmt = static_cast<uint32_t>((lo >> 58) & 3u);
            uint32_t nreg = static_cast<uint32_t>((lo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;
            uint64_t bytes = 16u;
            if (fmt == 0u)
                bytes += static_cast<uint64_t>(nloop) * nreg * 16u;
            else if (fmt == 1u)
                bytes += ((static_cast<uint64_t>(nloop) * nreg + 1u) & ~1ull) * 8u;
            else
                bytes += static_cast<uint64_t>(nloop) * 16u;
            if (packet.size() + bytes > 0x10000u)
                break;
            for (uint64_t k = 0; k < bytes; ++k)
                packet.push_back(u.mem[(addr + k) % u.size]);
            addr = static_cast<uint32_t>((addr + bytes) % u.size);
            if ((lo >> 15) & 1u)
                break;
        }
        ++u.packets;
        for (uint8_t b : packet)
            u.hash = (u.hash ^ b) * 1099511628211ull;
        if (!u.send || packet.empty())
            return;
        if (u.memory)
            u.memory->submitGifPacket(GifPathId::Path1, packet.data(), static_cast<uint32_t>(packet.size()));
        else if (u.gs)
            u.gs->processGIFPacket(packet.data(), static_cast<uint32_t>(packet.size()));
    }
}

'''
s=s.replace(anchor,helpers+anchor,1)
# hook inside execute(): before the final run(...) call of execute
fs=s.index(anchor)
fe=s.index('\n}\n',fs)
body=s[fs:fe]
old='    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);'
assert body.count(old)==1
hook=r'''    static const bool compiledOn = []() { const char *v = std::getenv("PS2X_VU_COMPILED"); return v && v[0] == '1'; }();
    static const bool verifyOn = []() { const char *v = std::getenv("PS2X_VU_VERIFY"); return v && v[0] == '1'; }();
    if ((compiledOn || verifyOn) && m_unit == Unit::VU1 && memory && vuCode && codeSize >= 8u)
    {
        static uint64_t lastGen = ~0ull;
        static VuCompiledFn fn = nullptr;
        static uint64_t fnHash = 0;
        const uint64_t gen = memory->getVU1CodeGeneration();
        if (gen != lastGen)
        {
            lastGen = gen;
            uint64_t h = 1469598103934665603ull;
            for (uint32_t k = 0; k < codeSize; ++k)
                h = (h ^ vuCode[k]) * 1099511628211ull;
            fnHash = h;
            fn = vu1CompiledLookup(h);
            if (std::getenv("PS2X_PERF_LOG"))
                std::fprintf(stderr, "[vucompiled] code image %016llx -> %s\n", static_cast<unsigned long long>(h), fn ? "compiled" : "interpreter");
        }
        if (fn && !verifyOn)
        {
            const int prevRound = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            VuKickUser user{vuData, dataSize, memory, &gs, true, 0, 0};
            VuCompiledCtx ctx;
            ctx.state = &m_state;
            ctx.mem = vuData;
            ctx.kick = &vuCompiledKick;
            ctx.user = &user;
            const bool done = fn(ctx, m_state.pc);
            if (prevRound != -1)
                std::fesetround(prevRound);
            m_cycle += ctx.pairs;
            m_state.cycles = m_cycle;
            if (done)
            {
                m_state.ebit = false;
                return;
            }
            static int fails = 0;
            if (fails++ < 20)
                std::fprintf(stderr, "[vucompiled] fell back to the interpreter at pc=0x%x (start 0x%x)\n", ctx.failPc, startPC);
            m_state.pc = ctx.failPc;
        }
        else if (fn && verifyOn)
        {
            // Compiled run on copies (no GIF output), then the interpreter for real, then compare.
            static std::vector<uint8_t> memCopy;
            memCopy.assign(vuData, vuData + dataSize);
            VU1State cst = m_state;
            const int prevRound = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            VuKickUser user{memCopy.data(), dataSize, memory, &gs, false, 0, 0};
            VuCompiledCtx ctx;
            ctx.state = &cst;
            ctx.mem = memCopy.data();
            ctx.kick = &vuCompiledKick;
            ctx.user = &user;
            const bool done = fn(ctx, m_state.pc);
            if (prevRound != -1)
                std::fesetround(prevRound);
            const uint64_t startCycle = m_cycle;
            run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
            const bool interpDone = (m_cycle - startCycle) < maxCycles;
            static uint64_t calls = 0, bad = 0;
            ++calls;
            if (done && interpDone)
            {
                int memDiff = -1;
                for (uint32_t k = 0; k < dataSize; k += 4)
                    if (std::memcmp(memCopy.data() + k, vuData + k, 4) != 0) { memDiff = static_cast<int>(k); break; }
                int vfDiff = -1, viDiff = -1;
                for (int r = 1; r < 32 && vfDiff < 0; ++r)
                    if (std::memcmp(cst.vf[r], m_state.vf[r], 16) != 0) vfDiff = r;
                for (int r = 1; r < 16 && viDiff < 0; ++r)
                    if ((cst.vi[r] & 0xFFFF) != (m_state.vi[r] & 0xFFFF)) viDiff = r;
                const bool accDiff = std::memcmp(cst.acc, m_state.acc, 16) != 0;
                const bool clipDiff = (cst.clip & 0xFFFFFFu) != (m_state.clip & 0xFFFFFFu);
                if (memDiff >= 0 || vfDiff >= 0 || viDiff >= 0 || accDiff || clipDiff)
                {
                    ++bad;
                    if (bad <= 40)
                    {
                        std::fprintf(stderr, "[vuverify] MISMATCH start=0x%x pairs=%llu mem@0x%x vf%d vi%d acc=%d clip=%d\n", startPC,
                                     static_cast<unsigned long long>(ctx.pairs), memDiff, vfDiff, viDiff, accDiff ? 1 : 0, clipDiff ? 1 : 0);
                        if (memDiff >= 0)
                        {
                            uint32_t a, b;
                            std::memcpy(&a, memCopy.data() + memDiff, 4);
                            std::memcpy(&b, vuData + memDiff, 4);
                            std::fprintf(stderr, "[vuverify]   mem compiled=%08x interp=%08x\n", a, b);
                        }
                        if (vfDiff >= 0)
                            std::fprintf(stderr, "[vuverify]   vf%d compiled=(%g %g %g %g) interp=(%g %g %g %g)\n", vfDiff, cst.vf[vfDiff][0], cst.vf[vfDiff][1], cst.vf[vfDiff][2], cst.vf[vfDiff][3], m_state.vf[vfDiff][0], m_state.vf[vfDiff][1], m_state.vf[vfDiff][2], m_state.vf[vfDiff][3]);
                        if (viDiff >= 0)
                            std::fprintf(stderr, "[vuverify]   vi%d compiled=%d interp=%d\n", viDiff, cst.vi[viDiff], m_state.vi[viDiff]);
                    }
                }
            }
            else if (!done)
            {
                static int nf = 0;
                if (nf++ < 20)
                    std::fprintf(stderr, "[vuverify] compiled stopped at pc=0x%x (start 0x%x)\n", ctx.failPc, startPC);
            }
            if ((calls % 20000u) == 0u)
                std::fprintf(stderr, "[vuverify] %llu calls, %llu mismatches\n", static_cast<unsigned long long>(calls), static_cast<unsigned long long>(bad));
            return;
        }
    }
'''
body=body.replace(old,hook+old)
s=s[:fs]+body+s[fe:]
# lookup + includes at file end
s+=r'''
// ---- generated VU1 programs
#include "vu1c_b28250a155671b4f.inc"
static VuCompiledFn vu1CompiledLookup(uint64_t hash)
{
    if (hash == 0xb28250a155671b4full)
        return &vu1c_b28250a155671b4f::run;
    return nullptr;
}
'''
for inc in ('#include <vector>','#include <cfenv>','#include <cstdlib>','#include <cstdio>'):
    if inc not in s: s=inc+'\n'+s
open(p,'w').write(s)
print('ok')
