// Mods made for the PS2 (changed and added machine code), switched on and off while the game runs.
//
// The game's code is translated ahead of time, so a changed instruction in memory would have no effect. But every call goes
// through one table. While a mod is on, the few functions it changes are entered in that table as modRun() below, which
// carries out the machine code as it stands in the game's memory, one instruction after the other: the mod's own words,
// exactly as their author wrote them. These functions run once or a few times per frame, so the cost does not show. While
// a mod is off its functions are the translated ones again.
//
// A new mod: musashi/tools/mods_from_pnach.py, then a name in game_overrides.cpp (kMusashiMods).
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

std::atomic<uint32_t> g_ps2xMods{0u}; // bit i: mod i is wanted (settings)

namespace
{
#include "musashi_mods.inl"
    constexpr int kModCount = static_cast<int>(sizeof(kMods) / sizeof(kMods[0]));
    constexpr int kFunctionCount = static_cast<int>(sizeof(kModFunctions) / sizeof(kModFunctions[0]));
    bool g_run[kFunctionCount] = {}; // this function is carried out here now (game thread only)
    std::vector<PS2Runtime::RecompiledFunction> g_was[kFunctionCount]; // the table's own entries of its addresses, 0: none

    bool ours(uint32_t pc)
    {
        if (pc >= kModSpace.start && pc < kModSpace.end)
            return true;
        for (int i = 0; i < kFunctionCount; ++i)
            if (pc >= kModFunctions[i].start && pc < kModFunctions[i].end)
                return g_run[i] || (!g_was[i].empty() && !g_was[i][(pc - kModFunctions[i].start) >> 2]); // switched off in the middle: on to the next place the translated code can take over
        return false;
    }

    int32_t simm(uint32_t w) { return static_cast<int16_t>(w & 0xFFFFu); }

    // Everything but jumps and branches. False: not known here.
    bool step(uint32_t w, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t op = w >> 26, rs = (w >> 21) & 31u, rt = (w >> 16) & 31u, rd = (w >> 11) & 31u, sa = (w >> 6) & 31u, imm = w & 0xFFFFu;
        const auto at = [&]() { return GPR_U32(ctx, rs) + static_cast<uint32_t>(simm(w)); };
        const auto load = [&](float &f, uint32_t bits) { std::memcpy(&f, &bits, 4); };
        const auto bitsOf = [](float f) { uint32_t b; std::memcpy(&b, &f, 4); return b; };
        if (w == 0u)
            return true;
        switch (op)
        {
        case 0x00:
            switch (w & 63u)
            {
            case 0x00: SET_GPR_S32(ctx, rd, static_cast<int32_t>(GPR_U32(ctx, rt) << sa)); return true;
            case 0x02: SET_GPR_S32(ctx, rd, static_cast<int32_t>(GPR_U32(ctx, rt) >> sa)); return true;
            case 0x03: SET_GPR_S32(ctx, rd, GPR_S32(ctx, rt) >> sa); return true;
            case 0x0A: if (GPR_U64(ctx, rt) == 0u) SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs)); return true;
            case 0x0B: if (GPR_U64(ctx, rt) != 0u) SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs)); return true;
            case 0x0D: runtime->handleBreak(rdram, ctx); return true;
            case 0x10: SET_GPR_U64(ctx, rd, ctx->hi); return true;
            case 0x12: SET_GPR_U64(ctx, rd, ctx->lo); return true;
            case 0x1A:
            {
                const int32_t a = GPR_S32(ctx, rs), b = GPR_S32(ctx, rt);
                if (b == 0) { ctx->lo = a < 0 ? 1ull : ~0ull; ctx->hi = static_cast<uint64_t>(static_cast<int64_t>(a)); }
                else if (b == -1 && a == INT32_MIN) { ctx->lo = static_cast<uint64_t>(static_cast<int64_t>(INT32_MIN)); ctx->hi = 0; }
                else { ctx->lo = static_cast<uint64_t>(static_cast<int64_t>(a / b)); ctx->hi = static_cast<uint64_t>(static_cast<int64_t>(a % b)); }
                return true;
            }
            case 0x21: SET_GPR_S32(ctx, rd, static_cast<int32_t>(GPR_U32(ctx, rs) + GPR_U32(ctx, rt))); return true;
            case 0x23: SET_GPR_S32(ctx, rd, static_cast<int32_t>(GPR_U32(ctx, rs) - GPR_U32(ctx, rt))); return true;
            case 0x24: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) & GPR_U64(ctx, rt)); return true;
            case 0x25: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) | GPR_U64(ctx, rt)); return true;
            case 0x26: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) ^ GPR_U64(ctx, rt)); return true;
            case 0x27: SET_GPR_U64(ctx, rd, ~(GPR_U64(ctx, rs) | GPR_U64(ctx, rt))); return true;
            case 0x2A: SET_GPR_U64(ctx, rd, GPR_S64(ctx, rs) < GPR_S64(ctx, rt) ? 1u : 0u); return true;
            case 0x2B: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) < GPR_U64(ctx, rt) ? 1u : 0u); return true;
            case 0x2D: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) + GPR_U64(ctx, rt)); return true;
            case 0x38: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << sa); return true;
            case 0x3A: SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> sa); return true;
            default: return false;
            }
        case 0x09: SET_GPR_S32(ctx, rt, static_cast<int32_t>(at())); return true;
        case 0x0A: SET_GPR_U64(ctx, rt, GPR_S64(ctx, rs) < static_cast<int64_t>(simm(w)) ? 1u : 0u); return true;
        case 0x0B: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) < static_cast<uint64_t>(static_cast<int64_t>(simm(w))) ? 1u : 0u); return true;
        case 0x0C: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) & imm); return true;
        case 0x0D: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) | imm); return true;
        case 0x0E: SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) ^ imm); return true;
        case 0x0F: SET_GPR_S32(ctx, rt, static_cast<int32_t>(imm << 16)); return true;
        case 0x11:
            switch (rs)
            {
            case 0x00: SET_GPR_S32(ctx, rt, static_cast<int32_t>(bitsOf(ctx->f[rd]))); return true;
            case 0x04: load(ctx->f[rd], GPR_U32(ctx, rt)); return true;
            case 0x10:
            {
                const float a = ctx->f[rd], b = ctx->f[rt];
                switch (w & 63u)
                {
                case 0x00: ctx->f[sa] = FPU_ADD_S(a, b); return true;
                case 0x01: ctx->f[sa] = FPU_SUB_S(a, b); return true;
                case 0x02: ctx->f[sa] = FPU_MUL_S(a, b); return true;
                case 0x05: ctx->f[sa] = FPU_ABS_S(a); return true;
                case 0x06: ctx->f[sa] = FPU_MOV_S(a); return true;
                case 0x07: ctx->f[sa] = FPU_NEG_S(a); return true;
                case 0x32: case 0x34: case 0x36: case 0x3C: case 0x3E:
                {
                    const uint32_t kind = w & 63u;
                    const bool yes = kind == 0x32 ? a == b : (kind == 0x34 || kind == 0x3C) ? a < b : a <= b;
                    ctx->fcr31 = yes ? ctx->fcr31 | 0x800000u : ctx->fcr31 & ~0x800000u;
                    return true;
                }
                default: return false;
                }
            }
            default: return false;
            }
        case 0x1E: { const uint32_t a = at(); SET_GPR_VEC(ctx, rt, READ128(a)); return true; }
        case 0x1F: { const uint32_t a = at(); WRITE128(a, GPR_VEC(ctx, rt)); return true; }
        case 0x20: SET_GPR_S32(ctx, rt, static_cast<int8_t>(READ8(at()))); return true;
        case 0x21: SET_GPR_S32(ctx, rt, static_cast<int16_t>(READ16(at()))); return true;
        case 0x23: SET_GPR_S32(ctx, rt, static_cast<int32_t>(READ32(at()))); return true;
        case 0x24: SET_GPR_U32(ctx, rt, READ8(at())); return true;
        case 0x25: SET_GPR_U32(ctx, rt, READ16(at())); return true;
        case 0x28: WRITE8(at(), static_cast<uint8_t>(GPR_U32(ctx, rt))); return true;
        case 0x29: WRITE16(at(), static_cast<uint16_t>(GPR_U32(ctx, rt))); return true;
        case 0x2B: WRITE32(at(), GPR_U32(ctx, rt)); return true;
        case 0x31: load(ctx->f[rt], READ32(at())); return true;
        case 0x37: SET_GPR_U64(ctx, rt, READ64(at())); return true;
        case 0x39: WRITE32(at(), bitsOf(ctx->f[rt])); return true;
        case 0x3F: WRITE64(at(), GPR_U64(ctx, rt)); return true;
        default: return false;
        }
    }

    bool jumps(uint32_t w)
    {
        const uint32_t op = w >> 26, rs = (w >> 21) & 31u, fn = w & 63u;
        return op == 0x01 || (op >= 0x02 && op <= 0x07) || (op >= 0x14 && op <= 0x17) || (op == 0 && (fn == 0x08 || fn == 0x09)) || (op == 0x11 && rs == 0x08);
    }
}

// Carries out machine code from ctx->pc on, until it leaves the functions of the mods. Same contract as a translated
// function: calls go through the runtime, and it returns with ctx->pc where the game goes on.
void ps2xModRun(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    uint32_t pc = ctx->pc;
    const auto word = [&](uint32_t a) { uint32_t w; std::memcpy(&w, rdram + (a & 0x1FFFFFFu), 4); return w; };
    const auto one = [&](uint32_t a)
    {
        ctx->pc = a;
        if (!step(word(a), rdram, ctx, runtime))
            std::fprintf(stderr, "[mods] unknown instruction %08x at %x\n", word(a), a);
    };
    while (ours(pc))
    {
        const uint32_t w = word(pc);
        if (!jumps(w))
        {
            one(pc);
            pc += 4u;
            continue;
        }
        const uint32_t op = w >> 26, rs = (w >> 21) & 31u, rt = (w >> 16) & 31u, rd = (w >> 11) & 31u;
        const uint32_t branch = pc + 4u + (static_cast<uint32_t>(simm(w)) << 2), region = ((pc + 4u) & 0xF0000000u) | ((w & 0x3FFFFFFu) << 2);
        uint32_t to = branch;
        bool taken = true, likely = false, call = false, back = false;
        switch (op)
        {
        case 0x00: to = GPR_U32(ctx, rs); call = (w & 63u) == 0x09; back = !call && rs == 31u; if (call) SET_GPR_U32(ctx, rd, pc + 8u); break;
        case 0x01: taken = (rt & 1u) ? GPR_S64(ctx, rs) >= 0 : GPR_S64(ctx, rs) < 0; likely = (rt & 2u) != 0u; break;
        case 0x02: to = region; break;
        case 0x03: to = region; call = true; SET_GPR_U32(ctx, 31, pc + 8u); break;
        case 0x04: case 0x14: taken = GPR_U64(ctx, rs) == GPR_U64(ctx, rt); likely = op == 0x14; break;
        case 0x05: case 0x15: taken = GPR_U64(ctx, rs) != GPR_U64(ctx, rt); likely = op == 0x15; break;
        case 0x06: case 0x16: taken = GPR_S64(ctx, rs) <= 0; likely = op == 0x16; break;
        case 0x07: case 0x17: taken = GPR_S64(ctx, rs) > 0; likely = op == 0x17; break;
        case 0x11: taken = ((ctx->fcr31 & 0x800000u) != 0u) == ((rt & 1u) != 0u); likely = (rt & 2u) != 0u; break;
        }
        if (taken || !likely)
        {
            ctx->in_delay_slot = true;
            ctx->branch_pc = pc;
            one(pc + 4u);
            ctx->in_delay_slot = false;
        }
        if (call)
        {
            if (!runtime->dispatchGuestBranch(rdram, ctx, to, pc, pc + 8u, op == 0u ? PS2Runtime::GuestBranchKind::IndirectCall : PS2Runtime::GuestBranchKind::DirectCall, "MOD"))
                return;
            pc += 8u;
            continue;
        }
        const bool backward = taken && to <= pc;
        pc = taken ? to : pc + 8u;
        if (back)
            break;
        if (backward && ours(pc) && runtime->eeCheckpointDue()) // a loop: others get their turn, it goes on from here later
            break;
    }
    ctx->pc = pc;
}

// Game thread, between two frames: puts the wanted mods in force.
void ps2xModsApply(uint8_t *rdram, PS2Runtime *runtime)
{
    static uint32_t now = ~0u;
    const uint32_t want = g_ps2xMods.load(std::memory_order_relaxed) & ((1u << kModCount) - 1u);
    if (want == now)
        return;
    static std::vector<uint32_t> first[kModCount]; // the game's own words
    static bool usable = true;
    const auto get = [&](uint32_t a) { uint32_t w; std::memcpy(&w, rdram + a, 4); return w; };
    if (now == ~0u)
    {
        // The new code lies in empty space: it can stay there from now on.
        for (int m = 0; m < kModCount; ++m)
            for (int i = 0; i < kMods[m].count; ++i)
            {
                const ModWord &w = kMods[m].words[i];
                first[m].push_back(get(w.addr));
                if (w.addr >= kModSpace.start && w.addr < kModSpace.end && first[m].back() != 0u)
                    usable = false;
            }
        std::fprintf(stderr, "[mods] %d mods%s\n", kModCount, usable ? "" : ": their space is not empty, they stay off");
        if (usable)
        {
            for (int m = 0; m < kModCount; ++m)
                for (int i = 0; i < kMods[m].count; ++i)
                    if (kMods[m].words[i].addr >= kModSpace.start)
                        std::memcpy(rdram + kMods[m].words[i].addr, &kMods[m].words[i].word, 4);
            for (uint32_t a = kModSpace.start; a < kModSpace.end; a += 4u)
                runtime->replaceFunction(a, &ps2xModRun);
            for (int f = 0; f < kFunctionCount; ++f)
                for (uint32_t a = kModFunctions[f].start; a < kModFunctions[f].end; a += 4u)
                    g_was[f].push_back(runtime->hasFunction(a) ? runtime->lookupFunction(a) : nullptr);
        }
        now = 0u;
    }
    if (!usable)
    {
        now = want;
        return;
    }
    bool run[kFunctionCount] = {};
    for (int m = 0; m < kModCount; ++m)
        for (int i = 0; i < kMods[m].count; ++i)
        {
            const ModWord &w = kMods[m].words[i];
            if (w.addr >= kModSpace.start)
                continue;
            const bool on = (want >> m) & 1u;
            std::memcpy(rdram + w.addr, on ? &w.word : &first[m][static_cast<size_t>(i)], 4);
            for (int f = 0; f < kFunctionCount; ++f)
                run[f] |= on && w.addr >= kModFunctions[f].start && w.addr < kModFunctions[f].end;
        }
    for (int f = 0; f < kFunctionCount; ++f)
    {
        if (run[f] == g_run[f])
            continue;
        g_run[f] = run[f];
        for (size_t i = 0; i < g_was[f].size(); ++i)
            runtime->replaceFunction(kModFunctions[f].start + static_cast<uint32_t>(i) * 4u, run[f] || !g_was[f][i] ? &ps2xModRun : g_was[f][i]);
    }
    if (((now ^ want) >> 2) & 1u) // the sprint's own switch, and Musashi's pace
    {
        const uint32_t zero = 0u, player = get(0x2DC380u);
        const float pace = 1.0f;
        std::memcpy(rdram + 0x3D09C0u, &zero, 4);
        if (player >= 0x100000u && player < 0x1FF0000u && (player & 3u) == 0u)
            std::memcpy(rdram + player + 0x1E0u, &pace, 4);
    }
    std::fprintf(stderr, "[mods] on: %x\n", want);
    now = want;
}
