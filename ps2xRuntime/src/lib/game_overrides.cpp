#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_calls.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "ps2_log.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <optional>
#include <vector>

namespace
{
    std::mutex &registryMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    std::vector<ps2_game_overrides::Descriptor> &descriptorRegistry()
    {
        static std::vector<ps2_game_overrides::Descriptor> registry;
        return registry;
    }

    bool equalsIgnoreCaseAscii(std::string_view lhs, std::string_view rhs)
    {
        if (lhs.size() != rhs.size())
        {
            return false;
        }

        for (size_t i = 0; i < lhs.size(); ++i)
        {
            const auto l = static_cast<unsigned char>(lhs[i]);
            const auto r = static_cast<unsigned char>(rhs[i]);
            if (std::tolower(l) != std::tolower(r))
            {
                return false;
            }
        }

        return true;
    }

    std::string basenameFromPath(const std::string &path)
    {
        std::error_code ec;
        const std::filesystem::path fsPath(path);
        const std::filesystem::path leaf = fsPath.filename();
        if (leaf.empty())
        {
            return path;
        }
        return leaf.string();
    }

    std::optional<PS2Runtime::RecompiledFunction> resolveHandlerByName(std::string_view handlerName)
    {
        const std::string_view resolvedSyscall = ps2_runtime_calls::resolveSyscallName(handlerName);
        if (!resolvedSyscall.empty())
        {
#define PS2_RESOLVE_SYSCALL(name)                   \
    if (resolvedSyscall == std::string_view{#name}) \
    {                                               \
        return &ps2_syscalls::name;                 \
    }
            PS2_SYSCALL_LIST(PS2_RESOLVE_SYSCALL)
#undef PS2_RESOLVE_SYSCALL
        }

        const std::string_view resolvedStub = ps2_runtime_calls::resolveStubName(handlerName);
        if (!resolvedStub.empty())
        {
#define PS2_RESOLVE_STUB(name)                   \
    if (resolvedStub == std::string_view{#name}) \
    {                                            \
        return &ps2_stubs::name;                 \
    }
            PS2_STUB_LIST(PS2_RESOLVE_STUB)
#undef PS2_RESOLVE_STUB
        }

        return std::nullopt;
    }
}
namespace ps2_game_overrides
{
    AutoRegister::AutoRegister(const Descriptor &descriptor)
    {
        registerDescriptor(descriptor);
    }

    void registerDescriptor(const Descriptor &descriptor)
    {
        if (!descriptor.apply)
        {
            std::cerr << "[game_overrides] ignoring descriptor with null apply callback." << std::endl;
            return;
        }

        std::lock_guard<std::mutex> lock(registryMutex());
        descriptorRegistry().push_back(descriptor);
    }

    bool bindAddressHandler(PS2Runtime &runtime, uint32_t address, std::string_view handlerName)
    {
        const auto resolved = resolveHandlerByName(handlerName);
        if (!resolved.has_value())
        {
            std::cerr << "[game_overrides] unresolved handler '" << handlerName
                      << "' for address 0x" << std::hex << address << std::dec << std::endl;
            return false;
        }

        return runtime.replaceFunction(address, resolved.value());
    }

    void applyMatching(PS2Runtime &runtime,
                       const std::string &elfPath,
                       uint32_t entry,
                       uint32_t fileCrc32,
                       bool fileCrcValid)
    {

        std::vector<Descriptor> descriptors;
        {
            std::lock_guard<std::mutex> lock(registryMutex());
            descriptors = descriptorRegistry();
        }

        if (descriptors.empty())
        {
            return;
        }

        const std::string elfName = basenameFromPath(elfPath);
        size_t appliedCount = 0;
        for (const Descriptor &descriptor : descriptors)
        {
            if (!descriptor.apply)
            {
                continue;
            }

            if (descriptor.elfName && descriptor.elfName[0] != '\0')
            {
                if (!equalsIgnoreCaseAscii(descriptor.elfName, elfName))
                {
                    continue;
                }
            }

            if (descriptor.entry != 0u && descriptor.entry != entry)
            {
                continue;
            }

            if (descriptor.crc32 != 0u)
            {
                if (!fileCrcValid || fileCrc32 != descriptor.crc32)
                {
                    continue;
                }
            }

            const char *name = (descriptor.name && descriptor.name[0] != '\0')
                                   ? descriptor.name
                                   : "unnamed";
            RUNTIME_LOG("[game_overrides] applying '" << name << "'");
            descriptor.apply(runtime);
            ++appliedCount;
        }

        if (appliedCount > 0)
        {
            RUNTIME_LOG("[game_overrides] applied " << appliedCount << " matching override(s).");
        }
    }
}

// Musashi: Samurai Legend (SLUS-20983): libsif's sceSifFreeIopHeap (0x2aaf10) and its tail wrapper (0x2aaf88)
// are not named by the SCE symbol scan, so the game's free ran as a guest RPC that the runtime never served.
// The IOP heap leaked 512 KB per movie player (CMSStream::Open) until the next open spun forever on
// "allocate IOP memory failed". Bind both to the runtime's IOP heap handlers (the allocator at 0x2aae90 already is).
namespace
{
    // Diagnostics only (PS2X_PERF_LOG): log the first calls of a few Musashi functions without changing them.
    template <uint32_t ADDR>
    struct TraceHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static inline const char *name = "";
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            static std::atomic<int> count{0};
            const int idx = count.fetch_add(1);
            const uint32_t a0 = getRegU32(ctx, 4);
            if (idx < 60)
                std::fprintf(stderr, "[hook] %s(0x%x, 0x%x, 0x%x) ra=0x%x call#%d\n", name, getRegU32(ctx, 4), getRegU32(ctx, 5),
                             getRegU32(ctx, 6), getRegU32(ctx, 31), idx);
            constexpr bool dumpAlp = (ADDR == 0x0011F2A0u || ADDR == 0x0011FF80u || ADDR == 0x0011F580u || ADDR == 0x0011F680u ||
                                      ADDR == 0x0011F350u || ADDR == 0x00120188u || ADDR == 0x001200F8u || ADDR == 0x0011F728u);
            uint32_t alpBefore = 0u;
            if constexpr (dumpAlp)
                std::memcpy(&alpBefore, rdram + ((a0 + 0x784u) & 0x1FFFFFFFu), sizeof(alpBefore));
            orig(rdram, ctx, rt);
            if constexpr (dumpAlp)
            {
                uint32_t alp = 0u;
                std::memcpy(&alp, rdram + ((a0 + 0x784u) & 0x1FFFFFFFu), sizeof(alp));
                if (idx < 60)
                    std::fprintf(stderr, "[hook] %s done: game+0x784(alp) 0x%x -> 0x%x pc=0x%x\n", name, alpBefore, alp, ctx->pc);
            }
        }
    };

    // SN Systems DLL loader (0x28FCB8, a0 = SNR1 module header): logs each DLL's name, image range and entry after it
    // is loaded and relocated, so runs can be checked against the address its code was recompiled for.
}
bool ps2xDllSelect(PS2Runtime &rt, const char *path); // runner/menudll_b.cpp (generated by tools/dll_build.py)
// MenuDLL at one fixed address. The game loads MenuDLL.elf (an SN Systems DLL) into whatever heap block it gets,
// and the block moves with the save file (0x9fb0d0 New Game, 0x9f7cd0 / 0x9f7dd0 Continue depending on the save), but
// the recompiled DLL code only exists for one address. Both DLL entry paths (FUN_00132588 load+register and
// FUN_001325c0 relocate) are wrapped: the raw module is copied to its slot before the game relocates it, so
// it always ends up at the same address. The region is above the runtime's own heap use (0x1900000.., a few
// KB used) and below the stack; PS2X_DLL_FIXED=0 turns it off.
// One fixed slot per known DLL (recompiled there); any other DLL goes to the spare slot so that a RAM dump of it is
// taken at a fixed address too (then it can be recompiled). Slots are 512 KB; the extra function table in
// ps2_runtime.cpp covers 0x1D00000..0x1F00000.
static constexpr uint32_t kMenuDllFixedMax = 0x00080000u;
struct FixedDllSlot
{
    const char *name;
    uint32_t hdr;
};
// Same addresses as console/tools/dll_build.py. Areas share one slot and bosses another: one of each is loaded at a
// time, and ps2xDllSelect() registers the code of the module that was just loaded.
static std::atomic<bool> g_musashiWorldMap{false}; // the world map's code is the last scene module loaded
static constexpr FixedDllSlot kFixedDllSlots[] = {
    {"MenuDLL", 0x01EE0000u},     {"RideAndSlash", 0x01EB0000u}, {"WorldMapDLL", 0x01E30000u},
    {"Area2DLL", 0x01E70000u},    {"Area3DLL", 0x01E70000u},     {"Area4DLL", 0x01E70000u},
    {"Area5DLL", 0x01E70000u},    {"Area6DLL", 0x01E70000u},     {"BossFogRoid", 0x01E40000u},
    {"BossArakulia", 0x01E40000u}, {"BossAsura", 0x01E40000u},   {"BossDukas", 0x01E40000u},
    {"BossGandrake", 0x01E40000u}, {"BossGorger", 0x01E40000u},  {"BossKraken", 0x01E40000u},
    {"BossScorpion", 0x01E40000u}, {"BossShadow", 0x01E40000u},  {"BossShiraz", 0x01E40000u},
    {"BossAlveil", 0x01E40000u},   {"BossGranDrake", 0x01E40000u}, {"BossRothchild", 0x01E40000u},
    {"BossWindMaiden", 0x01E40000u}, {"BossVolcanicMaster", 0x01E40000u}, {"FlyingMachine", 0x01E40000u},
};
static constexpr uint32_t kDllSlotsBase = 0x01E30000u; // the runtime heap ends here (ps2_runtime.cpp)
static constexpr uint32_t kSpareDllSlot = 0x01D80000u;
// Display settings overlay (ps2x_overlay_menu.inl): when its prompt is offered.
extern std::atomic<bool (*)(const uint8_t *)> g_ps2xOverlayAllowedFn;
// Cheats page of the overlay (ps2x_overlay_menu.inl).
struct Ps2xCheat
{
    const char *name;
    const char *hint;
    void (*apply)(uint8_t *rdram);
};
extern std::atomic<const Ps2xCheat *> g_ps2xCheats;
struct Ps2xMod
{
    const char *name, *hint;
};
extern std::atomic<const Ps2xMod *> g_ps2xModList; // ps2x_overlay_menu.inl
extern std::atomic<int> g_ps2xModCount;
extern std::atomic<const char *> g_ps2xModCredit;
void ps2xModsApply(uint8_t *rdram, PS2Runtime *runtime); // ps2x_mods.cpp
#include "ps2x_language.h"
extern std::atomic<uint32_t> g_ps2xMods;
extern std::atomic<int> g_ps2xCheatCount;
struct Ps2xWarp
{
    const char *name;
    int area, scene;
};
extern std::atomic<const Ps2xWarp *> g_ps2xWarps;
extern std::atomic<int> g_ps2xWarpCount;
extern std::atomic<bool (*)(uint8_t *, int, int)> g_ps2xWarpFn;
extern std::atomic<int (*)(const uint8_t *)> g_ps2xLevelGet;
extern std::atomic<bool (*)(uint8_t *, int)> g_ps2xLevelSet;
extern std::atomic<uint32_t> g_ps2xLateReadbackRa; // Kernel/Stubs/GS.cpp
extern std::atomic<bool (*)(uint8_t *, float, int)> g_ps2xWideFn;
extern std::atomic<int> g_ps2xButtonStyle;
extern std::atomic<bool> g_ps2xGameBlur;
extern std::atomic<int64_t> g_ps2xMpegLastActiveNs; // ps2_pad.cpp
extern std::atomic<int> g_ps2xLoadingPeak; // ps2_audio_stream.cpp
extern std::atomic<uint64_t> g_ps2xHurryUntil;       // Kernel/EeScheduler.cpp
// Same as in third_party/parallel-gs/gs/gs_interface.hpp.
struct GSSpriteHookInfo
{
    bool world;
    uint64_t tex0;
    uint32_t zmax;
    uint32_t rgb;
    uint32_t fbp;
    bool textured, reads_frame, line;
    float x0, y0, x1, y1;
    bool sprite;
    float u0, v0, u1, v1;
    uint32_t pictures;
};
struct GSSpriteHookResult
{
    float ax, ay, sx, sy;
    bool skip;
    uint32_t picture;
    float px0, py0, px1, py1, pu0, pv0, pu1, pv1, pw, ph;
    bool plain, soft;
    bool two_d;
};
namespace GSPgs { bool Active(); void SetSoftFrame(float amount, float picture); void Camera(const float *worldToScreen); void SetSpriteHookWorld(bool world); void SetSpriteHook(bool (*hook)(const GSSpriteHookInfo &, GSSpriteHookResult &)); }
namespace
{
    // The rescue list has 28 people, but the game also fills in what comes after them (test entries of the developers, or two
    // more unknown people). In 4:3 they stand just outside the picture, in 16:9 at its right edge: no picture, no name.
    // dispRescueFaceSprt__8CBF2Menuii (MenuDLL, every frame): a0 = menu, a1 = place in the list (0 .. 7).
    struct RescueListHook
    {
        static constexpr uint32_t ADDR = 0x01EED210u;
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t menu = getRegU32(ctx, 4) & 0x1FFFFFFFu, place = getRegU32(ctx, 5);
            orig(rdram, ctx, rt);
            if (menu == 0u || menu + 0x360u > PS2_RAM_SIZE || place > 7u)
                return;
            const auto rd = [&](uint32_t a) { uint32_t v = 0u; if ((a &= 0x1FFFFFFFu) + 4u <= PS2_RAM_SIZE) std::memcpy(&v, rdram + a, 4u); return v; };
            const auto wr = [&](uint32_t a, uint32_t v) { if ((a &= 0x1FFFFFFFu) + 4u <= PS2_RAM_SIZE) std::memcpy(rdram + a, &v, 4u); };
            const bool sliding = static_cast<int32_t>(rd(menu + 0x318u)) > 0;
            const uint32_t person = place >= 6u && sliding ? rd(menu + 0x310u) * 2u + place - 5u : rd(menu + 0x31Cu) * 2u + place + 1u;
            if (person <= 28u || person > 64u)
                return;
            if (const uint32_t faces = rd(menu + 0x304u)) // the picture: its two corners in one point
            {
                const uint32_t f = faces + place * 0x50u;
                wr(f + 0x34u, rd(f + 0x28u));
                wr(f + 0x38u, rd(f + 0x2Cu));
            }
            if (const uint32_t fades = rd(menu + 0x308u)) // its lower rows, which fade out
            {
                const uint32_t f = fades + place * 0x78u;
                for (uint32_t k : {0x34u, 0x40u, 0x4Cu})
                {
                    wr(f + k, rd(f + 0x28u));
                    wr(f + k + 4u, rd(f + 0x2Cu));
                }
            }
            uint32_t line = rd(menu + 0x2F0u); // the name: line place + 1 of the page's list of texts
            for (uint32_t k = 0; k <= place && line != 0u; ++k)
                line = rd(line);
            const uint32_t text = line != 0u ? rd(line + 0x28u) & 0x1FFFFFFFu : 0u;
            if (text != 0u && text < PS2_RAM_SIZE)
                rdram[text] = 0u;
        }
        static void install(PS2Runtime &rt)
        {
            orig = rt.lookupFunction(ADDR);
            if (orig)
                rt.replaceFunction(ADDR, &RescueListHook::call);
        }
    };

    struct MenuDllFixHook
    {
        static inline PS2Runtime::RecompiledFunction origLoad = nullptr;  // FUN_00132588
        static inline PS2Runtime::RecompiledFunction origReloc = nullptr; // FUN_001325c0
        static uint32_t rd(const uint8_t *rdram, uint32_t a)
        {
            uint32_t v = 0u;
            if (a + 4u <= PS2_RAM_SIZE)
                std::memcpy(&v, rdram + a, 4u);
            return v;
        }
        // Copies the raw (not yet relocated) SNR1 module the resource points at to its fixed slot and returns the
        // slot (0: leave it where it is). The resource keeps pointing at the game's own heap block: the resource
        // frees that block later (pointing it at the slot made the game free a non-heap address and corrupted
        // its heap - broken textures and models after the bike section).
        static uint32_t copyToFixed(uint8_t *rdram, PS2Runtime *rt, uint32_t obj)
        {
            static const bool off = [] { const char *v = std::getenv("PS2X_DLL_FIXED"); return v && v[0] == '0'; }();
            if (off)
                return 0u;
            const uint32_t resPtr = rd(rdram, obj + 0x30u) & 0x1FFFFFFFu;
            if (resPtr == 0u)
                return 0u;
            const uint32_t hdr = rd(rdram, resPtr) & 0x1FFFFFFFu;
            if (hdr == 0u || hdr + 0x40u > PS2_RAM_SIZE)
                return 0u;
            // Raw module: its base field is still an offset from the header (the loader turns it into an address).
            if (std::memcmp(rdram + hdr, "SNR1", 4) != 0 || rd(rdram, hdr + 0x1Cu) >= kMenuDllFixedMax)
                return 0u;
            const uint32_t nameOff = rd(rdram, hdr + 0x14u), endOff = rd(rdram, hdr + 0x20u);
            if (nameOff == 0u || nameOff >= endOff || endOff > kMenuDllFixedMax || hdr + endOff > PS2_RAM_SIZE)
                return 0u;
            char name[96] = {};
            std::memcpy(name, rdram + hdr + nameOff, std::min<uint32_t>(sizeof(name) - 1u, endOff - nameOff));
            uint32_t fixed = kSpareDllSlot;
            for (const auto &slot : kFixedDllSlots)
                if (std::strstr(name, slot.name) != nullptr)
                    fixed = slot.hdr;
            if (fixed == kSpareDllSlot && rd(rdram, 0x2D9158u) > kSpareDllSlot)
            {
                std::fprintf(stderr, "[dll] the spare slot is in use by the game: %s left at 0x%x\n", name, hdr);
                return 0u;
            }
            if (rt->guestHeapEnd() > (fixed == kSpareDllSlot ? 0x01D80000u : kDllSlotsBase))
            {
                std::fprintf(stderr, "[dll] runtime heap reaches 0x%x: %s left at 0x%x\n", rt->guestHeapEnd(), name, hdr);
                return 0u;
            }
            if (std::strstr(name, "MenuDLL") == nullptr)
                g_musashiWorldMap.store(std::strstr(name, "WorldMapDLL") != nullptr, std::memory_order_relaxed);
            std::memmove(rdram + fixed, rdram + hdr, endOff);
            // Point the function table of this slot at the module's recompiled code (nothing of the previous one stays).
            for (uint32_t a = fixed; a < fixed + ((endOff + 3u) & ~3u); a += 4u)
                rt->replaceFunction(a, nullptr);
            if (!ps2xDllSelect(*rt, name))
                std::fprintf(stderr, "[dll] NO RECOMPILED CODE for %s\n", name);
            else if (fixed != kSpareDllSlot && std::strstr(name, "MenuDLL"))
                RescueListHook::install(*rt);
            std::fprintf(stderr, "[dll] %s copied 0x%x -> 0x%x (%u bytes) before relocation%s\n", name, hdr, fixed, endOff,
                         fixed == kSpareDllSlot ? " (spare slot: not recompiled yet)" : "");
            return fixed;
        }
        static void setReg(R5900Context *ctx, int r, uint32_t v)
        {
            ctx->r[r] = _mm_cvtsi64_si128(static_cast<int64_t>(static_cast<int32_t>(v)));
        }
        // FUN_00132588(obj): module = *res; obj->module(+0x38) = module; SNLoadModule(module, 0)  (0x28fcb8)
        static void load(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t obj = getRegU32(ctx, 4) & 0x1FFFFFFFu;
            const uint32_t fixed = copyToFixed(rdram, rt, obj);
            if (!fixed)
            {
                origLoad(rdram, ctx, rt);
                return;
            }
            std::memcpy(rdram + obj + 0x38u, &fixed, 4u);
            setReg(ctx, 4, fixed);
            setReg(ctx, 5, 0u);
            rt->lookupFunction(0x0028FCB8u)(rdram, ctx, rt); // returns to our caller (tail call, ra untouched)
        }
        // FUN_001325c0(obj): same, through the relocation routine 0x263808.
        static void reloc(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t obj = getRegU32(ctx, 4) & 0x1FFFFFFFu;
            const uint32_t fixed = copyToFixed(rdram, rt, obj);
            if (!fixed)
            {
                origReloc(rdram, ctx, rt);
                return;
            }
            std::memcpy(rdram + obj + 0x38u, &fixed, 4u);
            setReg(ctx, 4, fixed);
            rt->lookupFunction(0x00263808u)(rdram, ctx, rt);
        }
    };

    // Musashi's game mode word (0x2DDE48, the switch in FUN_00271e60): 0x0F title "Press Start", 0x13 main menu,
    // 0x7A pause menu (0x65 in game, 0x16 save-file screen).
    bool musashiOverlayAllowed(const uint8_t *rdram)
    {
        uint32_t mode = 0u;
        std::memcpy(&mode, rdram + 0x2DDE48u, sizeof(mode));
        return mode == 0x0Fu || mode == 0x13u || mode == 0x7Au;
    }

    // Musashi's character record: floats at 0x6C6B88 (found by memory search, the same in every session and
    // save): max HP, HP, max MP, MP, Strength, Defense, Focus, Luck, money. Cheats only touch it in game or in
    // the pause menu, and only while it looks like that record.
    constexpr uint32_t kMusashiStats = 0x006C6B88u;
    bool musashiStatsLive(const uint8_t *rdram, float *f)
    {
        uint32_t mode = 0u;
        std::memcpy(&mode, rdram + 0x2DDE48u, sizeof(mode));
        if (mode != 0x65u && mode != 0x7Au && mode != 0x79u)
            return false;
        std::memcpy(f, rdram + kMusashiStats, 9 * sizeof(float));
        for (int i = 0; i < 9; ++i)
            if (!(f[i] >= 0.0f && f[i] <= 10000000.0f))
                return false;
        return f[0] >= 1.0f && f[0] <= 100000.0f && f[2] >= 1.0f && f[2] <= 100000.0f;
    }
    void musashiInfiniteHp(uint8_t *rdram)
    {
        float f[9];
        if (musashiStatsLive(rdram, f) && f[1] > 0.0f) // not on a death already under way
            std::memcpy(rdram + kMusashiStats + 4u, &f[0], 4);
    }
    void musashiInfiniteMp(uint8_t *rdram)
    {
        float f[9];
        if (musashiStatsLive(rdram, f))
            std::memcpy(rdram + kMusashiStats + 12u, &f[2], 4);
    }
    void musashiMaxMoney(uint8_t *rdram)
    {
        float f[9];
        const float money = 999999.0f;
        if (musashiStatsLive(rdram, f))
            std::memcpy(rdram + kMusashiStats + 32u, &money, 4);
    }
    // Level: the record holds level (0 = Lv 1) and experience; reaching the table's experience (30 entries of 0x28 bytes,
    // first word) makes level-ups available, and the game's own menu then hands them out with the usual stat choice.
    constexpr uint32_t kMusashiLevelTable = 0x002DD988u;
    int musashiLevelFor(const uint8_t *rdram, float exp)
    {
        for (int i = 0; i < 29; ++i)
        {
            uint32_t need = 0u;
            std::memcpy(&need, rdram + kMusashiLevelTable + 0x28u * static_cast<uint32_t>(i), 4);
            if (exp < static_cast<float>(need))
                return i + 1;
        }
        return 30;
    }
    // Level reached (1..30) counting level-ups not chosen yet; 0 when no game is loaded.
    int musashiLevel(const uint8_t *rdram)
    {
        float f[9], lv = 0.0f, exp = 0.0f;
        if (!musashiStatsLive(rdram, f))
            return 0;
        std::memcpy(&lv, rdram + kMusashiStats + 0x24u, 4);
        std::memcpy(&exp, rdram + kMusashiStats + 0x28u, 4);
        if (!(lv >= 0.0f && lv <= 29.0f && exp >= 0.0f && exp <= 300000.0f))
            return 0;
        return std::max(static_cast<int>(lv) + 1, musashiLevelFor(rdram, exp));
    }
    bool musashiSetLevel(uint8_t *rdram, int level)
    {
        const int now = musashiLevel(rdram);
        if (now == 0 || level <= now || level > 30)
            return false;
        uint32_t need = 0u;
        std::memcpy(&need, rdram + kMusashiLevelTable + 0x28u * static_cast<uint32_t>(level - 2), 4);
        const float exp = static_cast<float>(need);
        std::memcpy(rdram + kMusashiStats + 0x28u, &exp, 4);
        return musashiLevel(rdram) == level;
    }
    // ---- Widescreen and HUD size.
    // GRAPHDEF::ASPECT_RATE_X (0x3DD108, 0.8) scales x in the view-screen and view-clip matrices: 0.6 shows 4/3 as much
    // at the sides in the same 512 pixels, which the display then shows as 16:9 (16:10: 0.667, 6/5 as much). The 2D parts are squeezed back here:
    // a gameplay frame draws the world into FBP 0, blurs it (sprites that read the frame), then the HUD; menus draw on
    // the shown picture (FBP 0x70) after the copy of the frame into it.
    constexpr uint32_t kMusashiAspectX = 0x003DD108u;
    std::atomic<bool> g_musashiWide{false};
    std::atomic<float> g_musashiSqueeze{1.0f}; // 4:3 over the picture's shape: 0.75 for 16:9, 0.833 for 16:10
    std::atomic<int> g_musashiHud{100};
    std::atomic<uint32_t> g_musashiMode{0u};
    // Modes with a soft backdrop: the pause menu (0x79 opens it, 0x7A and on: it is there) and the title's memory card pages.
    bool musashiMenuBackdrop(uint32_t mode) { return (mode >= 0x79u && mode <= 0x7Fu) || (mode >= 0x14u && mode <= 0x1Fu); }
    std::atomic<bool> g_musashiMenuBlur{false}; // the pause menu asked for its soft backdrop

    // Tests: a file "hookreq" (path and number of frames) in the PS2X_LIVE_SNAP folder lists every 2D piece drawn, with
    // what was done to it.
    std::atomic<FILE *> g_musashiPieces{nullptr};
    std::atomic<int> g_musashiPiecesFrames{0};

    bool s_musashi2d = false; // the HUD of this frame has begun (GS thread)
    bool musashiPlace(const GSSpriteHookInfo &s, GSSpriteHookResult &r);
#include "musashi_pictures.inl"
    std::atomic<uint32_t> g_musashiPictures{0u};

    bool musashiSprite(const GSSpriteHookInfo &s, GSSpriteHookResult &r) // GS thread
    {
        const bool moved = musashiPlace(s, r);
        r.two_d = s_musashi2d && s.fbp == 0u; // musashiPlace() fills r anew
        musashiSign(s, moved, r, g_ps2xButtonStyle.load(std::memory_order_relaxed));
        if (FILE *f = g_musashiPieces.load(std::memory_order_acquire))
        {
            static uint32_t lastFbp = 0u;
            static int frame = 0;
            if (s.fbp != lastFbp && s.fbp == 0u)
                ++frame;
            lastFbp = s.fbp;
            if (g_musashiPiecesFrames.load(std::memory_order_relaxed) > 0)
                std::fprintf(f, "%d %x %09llx %x %06x %c%c%c %.1f %.1f %.1f %.1f | %d %.0f %.0f %.3f %.3f\n", frame, s.fbp,
                             static_cast<unsigned long long>(s.tex0 & 0x3FFFFFFFFull), s.zmax, s.rgb, s.textured ? 't' : '-',
                             s.reads_frame ? 'r' : '-', s.world ? 'w' : '-', s.x0, s.y0, s.x1, s.y1, moved ? 1 : 0, moved ? r.ax : 0.0f,
                             moved ? r.ay : 0.0f, moved ? r.sx : 1.0f, moved ? r.sy : 1.0f);
            else
            {
                g_musashiPieces.store(nullptr, std::memory_order_release);
                std::fclose(f);
            }
        }
        return moved;
    }

    bool musashiPlace(const GSSpriteHookInfo &s, GSSpriteHookResult &r)
    {
        if (s.sprite)
            g_musashiPictures.store(s.pictures, std::memory_order_relaxed);
        if (!s.world && g_musashiMode.load(std::memory_order_relaxed) < 0x60u)
            return g_musashiWide.load(std::memory_order_relaxed) && musashiTitlePlace(s, r, g_musashiSqueeze.load(std::memory_order_relaxed));
        static bool twoD = false, onFrame = false;
        static bool bubble = false, bubbleFill = false; // a speech bubble has begun: what follows is not the HUD
        static float bubbleX = 256.0f;
        struct Bubble { float first = -1.0f, lo = 0.0f, hi = 0.0f; };
        static Bubble bubbles[8]; // by order in the frame
        static int bubbleCount = 0;
        static bool wideNow = false, wideBefore = false; // a page with that panel and boxes over the whole width
        static int panel = 0; // pause menu's name / money panel at the right edge: 0 not known yet, 1 yes, -1 other menu page
        if (s.world)
        {
            // World map: its night-sky backdrop (a far, flat grid, exactly as wide as the 4:3 picture) must reach the sides.
            if (!g_musashiWide.load(std::memory_order_relaxed) || s.zmax > 470u || (s.tex0 & 0x3FFFFFFFFull) != 0x221312300ull)
                return false;
            r = {256.0f, 224.0f, 1.05f / g_musashiSqueeze.load(std::memory_order_relaxed), 1.0f};
            return true;
        }
        if (s.reads_frame)
        {
            // Frame copy (FBP 0x70: a new frame starts, menus follow on it) or blur (FBP 0: the HUD follows).
            twoD = true;
            onFrame = s.fbp != 0u;
            if (panel != 0)
            {
                wideBefore = wideNow;
                wideNow = false;
            }
            panel = 0;
            bubble = bubbleFill = false;
            bubbleCount = 0;
            return false;
        }
        if (s.fbp == 0u && onFrame)
        {
            twoD = s_musashi2d = false; // the world of the next frame
            onFrame = false;
        }
        // With the blur off nothing reads the frame before the HUD. Its first part is always at the very front (z FFFF
        // and up); light and particles in the world are at a few hundred to a few thousand.
        if (!twoD && s.fbp == 0u && s.zmax >= 0xFFFFu)
            twoD = true;
        // Except for speech bubbles: the game leaves whatever was in memory as the depth of their inside. They are known by
        // their image (learned again whenever one shows up later in the frame) and their tint.
        const bool fill = s.textured && (s.rgb == 0xFFF0E0u || s.rgb == 0xE0F0FFu);
        static uint64_t fillImage = 0x11D30A600ull;
        if (fill && s.fbp == 0u)
        {
            if (twoD)
                fillImage = s.tex0 & 0x3FFFFFFFFull;
            else
                twoD = (s.tex0 & 0x3FFFFFFFFull) == fillImage;
        }
        s_musashi2d = twoD;
        const bool wide = g_musashiWide.load(std::memory_order_relaxed);
        const float hud = static_cast<float>(g_musashiHud.load(std::memory_order_relaxed)) * 0.01f;
        // The radar draws its round red mark for the place of the player and then the arrow right over it: bits of the
        // mark stick out at the arrow's sides. (Marks of others are anywhere else.)
        if (twoD && !onFrame && !s.textured && (s.rgb == 0x0000FFu || s.rgb == 0u) && s.x0 >= 451.9f && s.x1 <= 460.1f &&
            s.y0 >= 383.9f && s.y1 <= 391.97f && g_musashiMode.load(std::memory_order_relaxed) == 0x65u)
        {
            r = {456.0f, 388.0f, 0.0f, 0.0f};
            return true;
        }
        if (!twoD || (!wide && hud == 1.0f))
            return false;
        const float w = s.x1 - s.x0;
        // Heat haze (last boss): the picture, copied aside, comes back in tiles. HUD images all have a palette.
        const uint32_t format = static_cast<uint32_t>(s.tex0 >> 20) & 0x3Fu;
        if (!onFrame && s.textured && (format <= 0x02u || format == 0x0Au))
            return false;
        // Speech bubbles: a fan of tinted triangles, the leftmost first, then the outline and the text. The game puts them
        // next to the speaker: they shrink around their own middle, which is known from the frame before.
        if (fill && !bubbleFill)
        {
            bubble = true;
            Bubble &b = bubbles[std::min(bubbleCount++, 7)];
            const float middle = (b.lo + b.hi) * 0.5f;
            bubbleX = b.first >= 0.0f && b.hi > b.lo && std::fabs(b.first - s.x0) < 40.0f ? middle + (s.x0 - b.first) : 256.0f;
            b.first = s.x0;
            b.lo = s.x0;
            b.hi = s.x1;
        }
        else if (fill && bubbleCount > 0)
        {
            Bubble &b = bubbles[std::min(bubbleCount, 8) - 1];
            b.lo = std::min(b.lo, s.x0);
            b.hi = std::max(b.hi, s.x1);
        }
        bubbleFill = fill;
        // Full-screen parts: fades and bars are drawn as whole columns or rows of tiles.
        if (w >= 500.0f || (s.y0 <= 0.0f && s.y1 >= 447.0f))
            return false;
        if (!s.textured && std::fmod(s.x0, 32.0f) == 0.0f && std::fmod(s.x1, 32.0f) == 0.0f && w >= 32.0f &&
            (s.y0 <= 0.0f || s.y1 >= 448.0f))
            return false;
        const float squeeze = wide ? g_musashiSqueeze.load(std::memory_order_relaxed) : 1.0f;
        r = {256.0f, 224.0f, squeeze, 1.0f};
        if (bubble)
        {
            r.ax = bubbleX;
            return true;
        }
        if (onFrame && s.textured)
        {
            // The main page draws that panel first, only the big gear behind its buttons comes before; the other pages
            // start with their title at the left.
            const bool there = s.x0 >= 250.0f && s.y1 <= 116.0f && s.zmax == 0u;
            // The gear and that panel are the only parts at depth 0 from the menu's own image sheet.
            if (s.zmax == 0u && s.x1 <= 150.0f && (s.tex0 & 0x3FFFFFFFFull) == 0x221312600ull)
            {
                r = {0.0f, 224.0f, squeeze, 1.0f};
                return true;
            }
            if (panel == 0)
                panel = there ? 1 : -1;
            if (panel == 1 && there)
                r = {512.0f, 224.0f, squeeze, 1.0f};
            else if (panel == 1 && s.y1 <= 395.0f)
            {
                // The buttons lie on the gear. The status page has the panel too, but boxes across the whole width:
                // known from the frame before.
                wideNow = wideNow || s.x1 > 262.0f;
                if (!wideBefore && s.x1 <= 262.0f)
                    r = {0.0f, 224.0f, squeeze, 1.0f};
            }
            else if (panel == -1 && s.x0 >= 256.0f && s.x1 > 520.0f && s.y0 >= 12.0f && s.y1 <= 56.0f)
            {
                // Name plates that run out of the picture at the right: longer, up to the edge.
                const float left = 256.0f + (s.x0 - 256.0f) * squeeze;
                const float longer = (512.0f - left) / (512.0f - s.x0);
                if (std::fabs(1.0f - longer) > 1e-4f)
                    r = {(left - s.x0 * longer) / (1.0f - longer), 224.0f, longer, 1.0f};
            }
        }
        if (!onFrame && g_musashiMode.load(std::memory_order_relaxed) == 0x65u)
        {
            const bool letter = s.textured && (format == 0x24u || format == 0x2Cu); // of a message, which may start far left
            if (!s.line && !letter && ((s.x1 <= 340.0f && s.y1 <= 145.0f) || (s.x1 <= 110.0f && s.y1 <= 260.0f))) // (lines: message boxes) dials, HP / MP bars; the focus gauge slides out below
                r = {0.0f, 0.0f, squeeze * hud, hud};
            else if (s.x0 >= 380.0f && s.y0 >= 315.0f) // radar
                r = {512.0f, 448.0f, squeeze * hud, hud};
            else if ((s.x0 <= 0.0f || s.x1 >= 512.0f || s.y0 <= 0.0f || s.y1 >= 448.0f) && std::max(w, s.y1 - s.y0) >= 100.0f)
                return false; // speed lines of the special attacks: from the edges of the picture inwards
        }
        return true;
    }

    bool musashiWideFrame(uint8_t *rdram, float shape, int hudPercent) // display thread, each frame
    {
        static bool hooked = false;
        if (!hooked)
        {
            GSPgs::SetSpriteHook(&musashiSprite);
            hooked = true;
        }
        static const char *snapDir = std::getenv("PS2X_LIVE_SNAP");
        static uint32_t calls = 0u;
        if (g_musashiPiecesFrames.load(std::memory_order_relaxed) > 0)
            g_musashiPiecesFrames.fetch_sub(1, std::memory_order_relaxed);
        else if (snapDir && (++calls & 15u) == 0u && !g_musashiPieces.load(std::memory_order_acquire))
        {
            const std::string request = std::string(snapDir) + "/hookreq";
            if (FILE *f = std::fopen(request.c_str(), "r"))
            {
                char line[512] = {};
                int frames = 1;
                const bool ok = std::fgets(line, sizeof(line), f) != nullptr && std::sscanf(line, "%d", &frames) == 1;
                std::fclose(f);
                std::remove(request.c_str());
                if (FILE *out = ok ? std::fopen((std::string(snapDir) + "/pieces.txt").c_str(), "w") : nullptr)
                {
                    g_musashiPiecesFrames.store(frames, std::memory_order_relaxed);
                    g_musashiPieces.store(out, std::memory_order_release);
                }
            }
        }
        uint32_t mode = 0u;
        float aspect = 0.0f;
        std::memcpy(&mode, rdram + 0x2DDE48u, 4);
        std::memcpy(&aspect, rdram + kMusashiAspectX, 4);
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // A movie: frames came lately, unless the title has begun since (it must not show in 4:3 for a moment first).
        static uint32_t movieMode = 0u;
        const int64_t sinceMovie = now - g_ps2xMpegLastActiveNs.load(std::memory_order_relaxed);
        if (sinceMovie < 50000000ll)
            movieMode = mode;
        const bool movie = sinceMovie < 400000000ll && !(mode >= 0x0Du && mode < 0x20u && mode != movieMode);
        const bool title = mode >= 0x0Au && mode < 0x20u && (g_musashiPictures.load(std::memory_order_relaxed) >> kPicTitle & 1u) != 0u;
        const bool wide = shape > 1.4f && ((mode >= 0x60u && mode < 0x1000u) || title) && !movie; // in game, its menus and its save screen
        const float squeeze = wide ? (4.0f / 3.0f) / shape : 1.0f;
        const float target = 0.8f * squeeze;
        if (aspect > 0.5f && aspect < 0.9f && aspect != target) // set by GRAPHDEF::setupGraphDef
            std::memcpy(rdram + kMusashiAspectX, &target, 4);
        GSPgs::SetSpriteHookWorld(wide && g_musashiWorldMap.load(std::memory_order_relaxed));
        g_musashiSqueeze.store(squeeze, std::memory_order_relaxed);
        g_musashiWide.store(wide, std::memory_order_relaxed);
        g_musashiHud.store(hudPercent, std::memory_order_relaxed);
        g_musashiMode.store(mode, std::memory_order_relaxed);
        // The picture behind the pause menu gets soft within a third of a second instead of the game's five shifted copies.
        static float soft = 0.0f;
        static int64_t before = now;
        const float dt = std::min(0.05f, static_cast<float>(now - before) * 1e-9f);
        before = now;
        static uint32_t modeBefore = 0u;
        if (mode != modeBefore && snapDir)
            std::fprintf(stderr, "[mode] %x\n", mode);
        modeBefore = mode;
        if (!musashiMenuBackdrop(mode))
            g_musashiMenuBlur.store(false, std::memory_order_relaxed);
        const bool want = g_musashiMenuBlur.load(std::memory_order_relaxed);
        soft = want ? std::min(1.0f, soft + dt / 0.33f) : std::max(0.0f, soft - dt / 0.12f);
        static bool titleSoft = false;
        if (want)
            titleSoft = mode < 0x20u;
        const float eased = soft * soft * (3.0f - 2.0f * soft);
        GSPgs::SetSoftFrame(titleSoft ? 0.0f : eased, titleSoft ? eased : 0.0f);
        return wide;
    }

    // CFrustum::initialize(1 / tan(half width), ...): sphere tests against the sides of the view must widen too.
    struct FrustumHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            if (g_musashiWide.load(std::memory_order_relaxed))
                ctx->f[12] *= g_musashiSqueeze.load(std::memory_order_relaxed);
            orig(rdram, ctx, rt);
        }
    };

    // CWorldEnv::main (0x1241F0): the camera's matrices of the new frame; world to screen is at +0x80.
    struct WorldEnvHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t env = getRegU32(ctx, 4) & 0x1FFFFFFu;
            orig(rdram, ctx, rt);
            float m[16];
            std::memcpy(m, rdram + ((env + 0x80u) & 0x1FFFFFFu), sizeof(m));
            GSPgs::Camera(m);
        }
    };

    const Ps2xCheat kMusashiCheats[] = {
        {"Infinite HP", "HP stays full", &musashiInfiniteHp},
        {"Infinite MP", "MP stays full", &musashiInfiniteMp},
        {"Max money", "Money set to 999999", &musashiMaxMoney},
    };

    // Scenes on the disc (archives SL<area><scene>). A change is requested the way CSceneChanger::reqChangeScene
    // (0x2675A0) does: scene / area at 0x3D0A30, start flag at 0x2DD90C, pending flag at 0x2DD908. Only in normal play.
    // [heap] of CMemMan: bytes in use, the largest free piece, number of blocks in use.
    void musashiHeapLog(const uint8_t *rdram, const char *when)
    {
        auto rd = [rdram](uint32_t a) { uint32_t v = 0u; std::memcpy(&v, rdram + (a & 0x1FFFFFFu), 4); return v; };
        const uint32_t base = rd(0x2D9154u), top = rd(0x2D9158u), end = rd(0x2D9150u), used = rd(0x2D9164u);
        uint32_t freeMax = end > top ? end - top : 0u, blocks = 0u, freeSum = freeMax;
        for (uint32_t a = base; a >= 0x100000u && a < top && a < 0x2000000u;)
        {
            const uint32_t size = rd(a + 12u);
            if (rd(a) != 0u) { freeMax = std::max(freeMax, size); freeSum += size; }
            else blocks++;
            a += size + 16u;
        }
        if (top > kDllSlotsBase)
            std::fprintf(stderr, "[heap] WARNING: the game's memory reaches 0x%x, the slots of its code modules start at 0x%x\n", top, kDllSlotsBase);
        std::fprintf(stderr, "[heap] %s: used %.2f MB in %u blocks, free %.2f MB, largest %.2f MB, of %.2f MB\n", when,
                     used / 1048576.0, blocks, freeSum / 1048576.0, freeMax / 1048576.0, (end - base) / 1048576.0);
    }

    // CMemMan::_initHeap sets the end of the game's memory to 0x1FC0000. The slots of the code modules and the stacks of
    // the callbacks lie below that: end it where they start, so that the game can never be given memory in there.
    struct HeapEndHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            orig(rdram, ctx, rt);
            uint32_t end = 0u;
            std::memcpy(&end, rdram + 0x2D9150u, 4);
            if (end == 0x1FC0000u)
            {
                std::memcpy(rdram + 0x2D9150u, &kDllSlotsBase, 4);
                std::fprintf(stderr, "[heap] the game's memory ends at 0x%x\n", kDllSlotsBase);
            }
        }
    };

    // CMemMan::reconstituteHeap is called when no room was found for a block (size in $s1 of CMemMan::alloc) and by a few
    // clean-ups: worth a line in the log, a second failure in a row means the game goes on with address 0.
    struct HeapFullHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t ra = getRegU32(ctx, 31);
            if (ctx->pc == 0x107F80u && (ra == 0x1074BCu || (ra >= 0x107AE0u && ra < 0x107B78u)))
            {
                char text[96];
                std::snprintf(text, sizeof(text), "no room for %u bytes (%u)", getRegU32(ctx, 17), getRegU32(ctx, 16));
                musashiHeapLog(rdram, text);
                // who asked: return addresses on the stack
                const uint32_t sp = getRegU32(ctx, 29);
                std::fprintf(stderr, "[heap]   from");
                for (uint32_t a = sp, n = 0u; a < sp + 0x600u && n < 14u; a += 8u)
                {
                    uint32_t v = 0u;
                    std::memcpy(&v, rdram + (a & 0x1FFFFFFu), 4);
                    if (v >= 0x100000u && v < 0x2D8000u && (v & 3u) == 0u)
                    {
                        std::fprintf(stderr, " %x", v);
                        ++n;
                    }
                }
                std::fprintf(stderr, "\n");
            }
            orig(rdram, ctx, rt);
        }
    };

    bool musashiWarp(uint8_t *rdram, int area, int scene)
    {
        uint32_t mode = 0u, pending = 0u;
        std::memcpy(&mode, rdram + 0x2DDE48u, 4);
        std::memcpy(&pending, rdram + 0x2DD908u, 4);
        if (mode != 0x65u || pending != 0u)
            return false;
        musashiHeapLog(rdram, "before the warp");
        const int16_t dst[2] = {static_cast<int16_t>(scene), static_cast<int16_t>(area)};
        const uint32_t one = 1u;
        std::memcpy(rdram + 0x3D0A30u, dst, 4);
        std::memcpy(rdram + 0x2DD90Cu, &one, 4);
        std::memcpy(rdram + 0x2DD908u, &one, 4);
        return true;
    }
    const Ps2xWarp kMusashiWarps[] = {
        {"Boss: Scorpion", 1, 7},
        {"Boss: FogRoid", 1, 9},
        {"Boss: Kraken", 2, 13},
        {"Boss: Gorger", 4, 6},
        {"Boss: Arakulia", 4, 11},
        {"Boss: Asura", 5, 14},
        {"Boss: Shiraz", 6, 13},
        {"Boss: Alveil", 6, 14},
        {"Boss: Dukas", 6, 15},
        {"Boss: Gandrake", 6, 18},
        {"Boss: Shadow", 6, 23},
        {"Village - scene 1", 0, 1},
        {"Village - scene 2", 0, 2},
        {"Village - scene 3", 0, 3},
        {"Village - scene 101", 0, 101},
        {"Village - scene 102", 0, 102},
        {"Village - scene 103", 0, 103},
        {"Village - scene 104", 0, 104},
        {"Village - scene 105", 0, 105},
        {"Village - scene 106", 0, 106},
        {"Village - scene 107", 0, 107},
        {"Village - scene 108", 0, 108},
        {"Village - scene 109", 0, 109},
        {"Village - scene 110", 0, 110},
        {"Village - scene 111", 0, 111},
        {"Village - scene 112", 0, 112},
        {"Village - scene 113", 0, 113},
        {"Village - scene 114", 0, 114},
        {"Village - scene 115", 0, 115},
        {"Village - scene 116", 0, 116},
        {"Village - scene 117", 0, 117},
        {"Village - scene 118", 0, 118},
        {"Village - scene 119", 0, 119},
        {"Village - scene 120", 0, 120},
        {"Village - scene 121", 0, 121},
        {"Village - scene 122", 0, 122},
        {"Village - scene 125", 0, 125},
        {"Village - scene 126", 0, 126},
        {"Village - scene 127", 0, 127},
        {"Village - scene 128", 0, 128},
        {"Area 1 - scene 1", 1, 1},
        {"Area 1 - scene 2", 1, 2},
        {"Area 1 - scene 3", 1, 3},
        {"Area 1 - scene 4", 1, 4},
        {"Area 1 - scene 5", 1, 5},
        {"Area 1 - scene 6", 1, 6},
        {"Area 1 - scene 7", 1, 7},
        {"Area 1 - scene 8", 1, 8},
        {"Area 1 - scene 9", 1, 9},
        {"Area 1 - scene 10", 1, 10},
        {"Area 1 - scene 11", 1, 11},
        {"Area 1 - scene 12", 1, 12},
        {"Area 1 - scene 13", 1, 13},
        {"Area 1 - scene 14", 1, 14},
        {"Area 1 - scene 15", 1, 15},
        {"Area 1 - scene 16", 1, 16},
        {"Area 1 - scene 17", 1, 17},
        {"Area 1 - scene 18", 1, 18},
        {"Area 1 - scene 19", 1, 19},
        {"Area 1 - scene 20", 1, 20},
        {"Area 1 - scene 21", 1, 21},
        {"Area 2 - scene 1", 2, 1},
        {"Area 2 - scene 2", 2, 2},
        {"Area 2 - scene 3", 2, 3},
        {"Area 2 - scene 4", 2, 4},
        {"Area 2 - scene 5", 2, 5},
        {"Area 2 - scene 6", 2, 6},
        {"Area 2 - scene 7", 2, 7},
        {"Area 2 - scene 8", 2, 8},
        {"Area 2 - scene 9", 2, 9},
        {"Area 2 - scene 10", 2, 10},
        {"Area 2 - scene 11", 2, 11},
        {"Area 2 - scene 12", 2, 12},
        {"Area 2 - scene 13", 2, 13},
        {"Area 2 - scene 14", 2, 14},
        {"Area 2 - scene 15", 2, 15},
        {"Area 2 - scene 16", 2, 16},
        {"Area 2 - scene 17", 2, 17},
        {"Area 3 - scene 1", 3, 1},
        {"Area 3 - scene 2", 3, 2},
        {"Area 3 - scene 3", 3, 3},
        {"Area 3 - scene 4", 3, 4},
        {"Area 3 - scene 5", 3, 5},
        {"Area 3 - scene 6", 3, 6},
        {"Area 3 - scene 7", 3, 7},
        {"Area 3 - scene 8", 3, 8},
        {"Area 3 - scene 9", 3, 9},
        {"Area 3 - scene 10", 3, 10},
        {"Area 3 - scene 11", 3, 11},
        {"Area 4 - scene 1", 4, 1},
        {"Area 4 - scene 2", 4, 2},
        {"Area 4 - scene 3", 4, 3},
        {"Area 4 - scene 4", 4, 4},
        {"Area 4 - scene 5", 4, 5},
        {"Area 4 - scene 6", 4, 6},
        {"Area 4 - scene 7", 4, 7},
        {"Area 4 - scene 8", 4, 8},
        {"Area 4 - scene 9", 4, 9},
        {"Area 4 - scene 10", 4, 10},
        {"Area 4 - scene 11", 4, 11},
        {"Area 4 - scene 12", 4, 12},
        {"Area 4 - scene 13", 4, 13},
        {"Area 4 - scene 14", 4, 14},
        {"Area 4 - scene 15", 4, 15},
        {"Area 4 - scene 16", 4, 16},
        
        {"Area 4 - scene 18", 4, 18},
        
        
        
        {"Area 4 - scene 22", 4, 22},
        {"Area 5 - scene 1", 5, 1},
        {"Area 5 - scene 2", 5, 2},
        {"Area 5 - scene 3", 5, 3},
        {"Area 5 - scene 4", 5, 4},
        {"Area 5 - scene 5", 5, 5},
        {"Area 5 - scene 6", 5, 6},
        {"Area 5 - scene 7", 5, 7},
        {"Area 5 - scene 8", 5, 8},
        {"Area 5 - scene 9", 5, 9},
        {"Area 5 - scene 10", 5, 10},
        {"Area 5 - scene 11", 5, 11},
        {"Area 5 - scene 12", 5, 12},
        {"Area 5 - scene 14", 5, 14},
        {"Area 5 - scene 15", 5, 15},
        {"Area 5 - scene 21", 5, 21},
        {"Area 5 - scene 22", 5, 22},
        {"Area 5 - scene 23", 5, 23},
        {"Area 5 - scene 24", 5, 24},
        {"Area 5 - scene 25", 5, 25},
        {"Area 5 - scene 26", 5, 26},
        {"Area 5 - scene 27", 5, 27},
        {"Area 5 - scene 28", 5, 28},
        {"Area 5 - scene 29", 5, 29},
        {"Area 5 - scene 30", 5, 30},
        {"Area 5 - scene 31", 5, 31},
        {"Area 5 - scene 32", 5, 32},
        {"Area 5 - scene 33", 5, 33},
        {"Area 6 - scene 1", 6, 1},
        {"Area 6 - scene 2", 6, 2},
        {"Area 6 - scene 3", 6, 3},
        {"Area 6 - scene 4", 6, 4},
        {"Area 6 - scene 5", 6, 5},
        {"Area 6 - scene 6", 6, 6},
        {"Area 6 - scene 7", 6, 7},
        {"Area 6 - scene 8", 6, 8},
        {"Area 6 - scene 9", 6, 9},
        {"Area 6 - scene 10", 6, 10},
        {"Area 6 - scene 11", 6, 11},
        {"Area 6 - scene 12", 6, 12},
        {"Area 6 - scene 13", 6, 13},
        {"Area 6 - scene 14", 6, 14},
        {"Area 6 - scene 15", 6, 15},
        {"Area 6 - scene 16", 6, 16},
        {"Area 6 - scene 17", 6, 17},
        {"Area 6 - scene 18", 6, 18},
        {"Area 6 - scene 19", 6, 19},
        {"Area 6 - scene 20", 6, 20},
        {"Area 6 - scene 21", 6, 21},
        {"Area 6 - scene 22", 6, 22},
        {"Area 6 - scene 23", 6, 23},
        {"Area 6 - scene 24", 6, 24},
    };

    struct DllLoadHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t mod = getRegU32(ctx, 4) & 0x1FFFFFFFu;
            auto rd = [&](uint32_t off) -> uint32_t
            {
                uint32_t v = 0u;
                if (mod + off + 4u <= PS2_RAM_SIZE)
                    std::memcpy(&v, rdram + mod + off, 4u);
                return v;
            };
            std::fprintf(stderr, "[dll] load begin hdr=0x%x ra=0x%x\n", mod, getRegU32(ctx, 31));
            const uint32_t nameAddr = rd(0x14) & 0x1FFFFFFFu;
            char name[96] = {};
            if (nameAddr != 0u && nameAddr < PS2_RAM_SIZE - sizeof(name))
                std::memcpy(name, rdram + nameAddr, sizeof(name) - 1);
            std::fprintf(stderr, "[dll] pre  name=%s base=0x%x end=0x%x entry=0x%x\n", name, rd(0x1c), rd(0x20), rd(0x18));
            orig(rdram, ctx, rt);
            const uint32_t nameAddr2 = rd(0x14) & 0x1FFFFFFFu;
            if (nameAddr2 != 0u && nameAddr2 < PS2_RAM_SIZE - sizeof(name))
                std::memcpy(name, rdram + nameAddr2, sizeof(name) - 1);
            uint32_t sum = 0u;
            const uint32_t base = rd(0x1c) & 0x1FFFFFFFu;
            for (uint32_t k = 0; k < 4096u && base + k + 4u <= PS2_RAM_SIZE; k += 4u)
            {
                uint32_t w;
                std::memcpy(&w, rdram + base + k, 4u);
                sum = sum * 31u + w;
            }
            if (const char *dir = std::getenv("PS2X_DLLDUMP_DIR"))
            {
                static int n = 0;
                const uint32_t end = rd(0x20) & 0x1FFFFFFFu;
                // header block too (relocation/symbol tables live between the header and the image)
                const uint32_t lo = std::min(mod, base), hi = std::max(end, mod + 0x40u);
                char path[512];
                std::snprintf(path, sizeof(path), "%s/dll_%02d_%08x_%08x.bin", dir, n++, lo, hi);
                if (lo < hi && hi <= PS2_RAM_SIZE)
                    if (FILE *f = std::fopen(path, "wb"))
                    {
                        std::fwrite(rdram + lo, 1, hi - lo, f);
                        std::fclose(f);
                    }
            }
            std::fprintf(stderr, "[dll] done name=%s base=0x%x end=0x%x entry=0x%x sum4k=0x%08x ret=0x%x\n", name, rd(0x1c), rd(0x20),
                         rd(0x18), sum, getRegU32(ctx, 2));
        }
    };

    // MenuDLL entry (__do_global_ctors at 0x9FB128, recompiled from a RAM dump): dumps the loaded DLL image at the
    // moment it is entered, to check it against the image the code was recompiled from.
    struct DllEntryHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            static int n = 0;
            const uint32_t lo = 0x9EAA80u, hi = 0xA0721Cu;
            uint32_t sum = 0u;
            for (uint32_t k = 0x9FB0D0u; k < 0x9FB0D0u + 4096u; k += 4u)
            {
                uint32_t w;
                std::memcpy(&w, rdram + k, 4u);
                sum = sum * 31u + w;
            }
            std::fprintf(stderr, "[dll] entry 0x9fb128 call#%d sum4k=0x%08x ra=0x%x\n", n, sum, getRegU32(ctx, 31));
            if (const char *dir = std::getenv("PS2X_DLLDUMP_DIR"))
            {
                char path[512];
                std::snprintf(path, sizeof(path), "%s/entry_%02d_%08x_%08x.bin", dir, n, lo, hi);
                if (FILE *f = std::fopen(path, "wb"))
                {
                    std::fwrite(rdram + lo, 1, hi - lo, f);
                    std::fclose(f);
                }
            }
            ++n;
            orig(rdram, ctx, rt);
        }
    };

    template <uint32_t ADDR>
    void installTraceHook(PS2Runtime &runtime, const char *name)
    {
        TraceHook<ADDR>::orig = runtime.lookupFunction(ADDR);
        if (!TraceHook<ADDR>::orig)
            return;
        TraceHook<ADDR>::name = name;
        runtime.replaceFunction(ADDR, &TraceHook<ADDR>::call);
    }

    // Diagnostics only: the movie library's vsync INTC handler (0x12BED8) derives the display alpha from the fade object.
    struct VsyncFadeHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            static std::atomic<int> count{0};
            static std::atomic<int> printed{0};
            const int idx = count.fetch_add(1);
            auto rdw = [rdram](uint32_t a) -> uint32_t
            {
                uint32_t v = 0u;
                std::memcpy(&v, rdram + (a & 0x1FFFFFFFu), sizeof(v));
                return v;
            };
            auto rdh = [rdram](uint32_t a) -> uint32_t
            {
                uint16_t v = 0u;
                std::memcpy(&v, rdram + (a & 0x1FFFFFFFu), sizeof(v));
                return v;
            };
            const uint32_t mo = rdw(0x2D9538u);
            const uint32_t go = rdw(0x2D94D0u);
            const uint32_t fo = (mo >= 0x100000u && mo < 0x1F00000u) ? rdw(mo + 0x10u) : 0u;
            const bool foOk = fo >= 0x100000u && fo < 0x1F00000u;
            const uint32_t goOk = (go >= 0x100000u && go < 0x1F00000u) ? 1u : 0u;
            const uint32_t alpB = goOk ? rdw(go + 0x784u) : 0xDEADu;
            const uint32_t val = foOk ? rdw(fo + 4u) : 0u;
            const uint32_t flg = foOk ? rdh(fo + 0x12u) : 0u;
            orig(rdram, ctx, rt);
            const uint32_t alpA = goOk ? rdw(go + 0x784u) : 0xDEADu;
            const bool interesting = (flg & 3u) != 0u || alpA != alpB;
            if (idx < 6 || (interesting && printed.load() < 120))
            {
                if (interesting)
                    printed.fetch_add(1);
                std::fprintf(stderr,
                             "[vsyncfade] call#%d movie=0x%x fade=0x%x value=0x%08x flags=0x%x go=0x%x alp %u -> %u mode772=%x flag774=%x\n",
                             idx, mo, fo, val, flg, go, alpB, alpA, goOk ? rdh(go + 0x772u) : 0u, goOk ? rdh(go + 0x774u) : 0u);
            }
        }
    };

    // Diagnostics only: report any call of ADDR that changes the display alpha (game+0x784).
    template <uint32_t ADDR>
    struct AlpWatchHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static inline const char *name = "";
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            static std::atomic<int> count{0};
            static std::atomic<int> printed{0};
            const int idx = count.fetch_add(1);
            auto rdw = [rdram](uint32_t a) -> uint32_t
            {
                uint32_t v = 0u;
                std::memcpy(&v, rdram + (a & 0x1FFFFFFFu), sizeof(v));
                return v;
            };
            const uint32_t go = rdw(0x2D94D0u);
            const bool goOk = go >= 0x100000u && go < 0x1F00000u;
            const uint32_t alpB = goOk ? rdw(go + 0x784u) : 0xDEADu;
            const uint32_t a0 = getRegU32(ctx, 4);
            const uint32_t ra = getRegU32(ctx, 31);
            orig(rdram, ctx, rt);
            const uint32_t go2 = rdw(0x2D94D0u);
            const uint32_t alpA = (go2 >= 0x100000u && go2 < 0x1F00000u) ? rdw(go2 + 0x784u) : 0xDEADu;
            if (alpA != alpB && printed.fetch_add(1) < 40)
                std::fprintf(stderr, "[alpwatch] %s call#%d (a0=0x%x ra=0x%x) alp %u -> %u\n", name, idx, a0, ra, alpB, alpA);
        }
    };

    template <uint32_t ADDR>
    void installAlpWatch(PS2Runtime &runtime, const char *name)
    {
        AlpWatchHook<ADDR>::orig = runtime.lookupFunction(ADDR);
        if (!AlpWatchHook<ADDR>::orig)
        {
            std::fprintf(stderr, "[alpwatch] no function at 0x%x (%s)\n", ADDR, name);
            return;
        }
        AlpWatchHook<ADDR>::name = name;
        runtime.replaceFunction(ADDR, &AlpWatchHook<ADDR>::call);
    }

    // The game softens the distance by drawing the whole frame over itself, shifted by 2-3 pixels to three or four sides:
    // CDeFocusPrim::_makePktDeFocus (0x2454B0) and CBlurPrim::_makePktBlur (0x245B30). The characters are in that frame
    // too, so pale copies of them appear beside them. Off: no such packets while playing (menus keep their backdrop).
    template <uint32_t ADDR>
    struct BlurHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            uint32_t mode = 0u;
            std::memcpy(&mode, rdram + 0x2DDE48u, 4);
            if (mode == 0x65u && !g_ps2xGameBlur.load(std::memory_order_relaxed))
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            if (musashiMenuBackdrop(mode) && !g_ps2xGameBlur.load(std::memory_order_relaxed) && GSPgs::Active())
            {
                g_musashiMenuBlur.store(true, std::memory_order_relaxed);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            orig(rdram, ctx, rt);
        }
        static void install(PS2Runtime &runtime)
        {
            orig = runtime.lookupFunction(ADDR);
            if (orig)
                runtime.replaceFunction(ADDR, &BlurHook<ADDR>::call);
        }
    };

    // Enemies, objects and chests lose their shadow at 200 units and stop moving at 400 (the PS2 could not do more): twice and
    // two and a half times as far now. The managers read both distances once at the start of their main(). The same for
    // townspeople is in musashi/config/*.toml (CNpcPuppet::updateLOD).
    template <uint32_t ADDR, uint32_t FIELD>
    struct DetailHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            uint8_t *at = rdram + ((getRegU32(ctx, 4) + FIELD) & PS2_RAM_MASK);
            float was[2];
            std::memcpy(was, at, sizeof(was));
            const float far_[2] = {was[0] * 2.0f, was[1] * 2.5f};
            std::memcpy(at, far_, sizeof(far_));
            orig(rdram, ctx, rt);
            std::memcpy(at, was, sizeof(was));
        }
        static void install(PS2Runtime &runtime)
        {
            orig = runtime.lookupFunction(ADDR);
            if (orig)
                runtime.replaceFunction(ADDR, &DetailHook::call);
        }
    };

    // "Now loading" (CGame::LoadIngDisp, once per frame while it shows): time runs faster until two frames after the last one.
    // The running figure keeps its pace: the time that has passed for it (+0x3C) is what the clock says.
    struct LoadingHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            uint8_t *game = rdram + (getRegU32(ctx, 4) & PS2_RAM_MASK);
            uint32_t figure = 0u;
            std::memcpy(&figure, game + 0x118u, 4);
            if (figure == 0u || figure == 0xFFFFFFFFu) // called without showing anything
            {
                orig(rdram, ctx, rt);
                return;
            }
            const uint64_t tick = rt->memory().gs().vsyncTick.load(std::memory_order_acquire);
            static const bool slow = [] { const char *v = std::getenv("PS2X_FAST_LOADING"); return v && v[0] == '0'; }();
            if (!slow)
                g_ps2xHurryUntil.store(tick + 3u, std::memory_order_relaxed);
            static auto last = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            static uint64_t firstTick = 0u, lastTick = 0u;
            static int peakFirst = 0, peakLater = 0;
            static auto first = now, latest = now;
            if (tick > lastTick + 10u)
            {
                if (lastTick != 0u)
                    std::fprintf(stderr, "[loading] %llu frames in %.2f s, sound %d then %d\n", static_cast<unsigned long long>(lastTick - firstTick),
                                 std::chrono::duration<double>(latest - first).count(), peakFirst, peakLater);
                peakFirst = peakLater = 0;
                g_ps2xLoadingPeak.store(0, std::memory_order_relaxed);
                firstTick = tick;
                first = now;
            }
            if (const int peak = g_ps2xLoadingPeak.exchange(0, std::memory_order_relaxed); tick < firstTick + 20u)
                peakFirst = std::max(peakFirst, peak);
            else
                peakLater = std::max(peakLater, peak);
            lastTick = tick;
            latest = now;
            int32_t step = 0;
            std::memcpy(&step, game + 0x3Cu, 4);
            const bool real = now - last >= std::chrono::milliseconds(16);
            const int32_t shown = real ? step : 0;
            if (real)
                last = now;
            std::memcpy(game + 0x3Cu, &shown, 4);
            orig(rdram, ctx, rt);
            std::memcpy(game + 0x3Cu, &step, 4);
        }
    };

    // Mods by GAME-BOZZA (gn754061-design), see musashi_mods.inl; same order as there.
    const Ps2xMod kMusashiMods[] = {
        {"Modern camera", "Right stick: camera turns the other way round"},
        {"Jump cancel", "Jump out of an attack at any moment"},
        {"Modern sprint", "Press L3 (F key) to run 1.5 times as fast"},
        {"Modern respawn", "After dying: back to where you entered the place"},
        {"Stability fixes", "Fewer freezes, and Musashi's room never blank"},
    };

    // Once per frame on the game's own thread: nothing of the functions a mod changes is under way then.
    struct ModsHook
    {
        static inline PS2Runtime::RecompiledFunction orig = nullptr;
        // Tests: what Musashi does, ten times a second. A file "diereq" in the test folder takes all his HP.
        static void watch(uint8_t *rdram, const char *dir)
        {
            static uint32_t frame = 0u;
            if (++frame % 6u != 0u)
                return;
            const auto word = [&](uint32_t a) { uint32_t v = 0u; if (a < 0x1FFFFFCu) std::memcpy(&v, rdram + a, 4); return v; };
            const auto real = [&](uint32_t a) { const uint32_t v = word(a); float f; std::memcpy(&f, &v, 4); return f; };
            const uint32_t player = word(0x2DC380u), game = word(0x2DD288u);
            if (player < 0x100000u || game < 0x100000u)
                return;
            const std::string die = std::string(dir) + "/diereq";
            if (FILE *f = std::fopen(die.c_str(), "r"))
            {
                std::fclose(f);
                std::remove(die.c_str());
                const float none = 0.0f;
                std::memcpy(rdram + kMusashiStats + 4u, &none, 4);
                std::fprintf(stderr, "[modtest] no HP left\n");
            }
            const uint32_t cam = word(player + 0x4A8u);
            std::fprintf(stderr, "[modtest] mods %x state %u speed %.2f pace %.2f at %.2f %.2f %.2f cam %.2f %.2f scene %x anchor %x game %x hp %.0f\n",
                         g_ps2xMods.load(), word(player + 0x534u), real(player + 0x120u), real(player + 0x1E0u), real(player + 0xC0u), real(player + 0xC4u),
                         real(player + 0xC8u), cam ? real(cam + 0x230u) : 0.0f, cam ? real(cam + 0x234u) : 0.0f, word(game + 0xECu), word(game + 0xF0u),
                         word(game + 0x74u) & 0xFFFFu, real(kMusashiStats + 4u));
        }
        static void call(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            ps2xModsApply(rdram, rt);
            static const char *const test = std::getenv("PS2X_LIVE_SNAP");
            if (test)
                watch(rdram, test);
            orig(rdram, ctx, rt);
        }
    };

    // Accented letters (ps2x_language.cpp): the American game gives every two-byte sign the full width. CFnt: size +0x38,
    // style +0x3C (0x200: every letter half as wide as high, with its own set of signs), text +0x54, place +0x64.
    struct AccentHook
    {
        static inline PS2Runtime::RecompiledFunction origDraw = nullptr, origSize = nullptr;
        static inline uint32_t buffer = 0u;
        static inline char same[17] = {}; // a plain letter of each width
        static constexpr uint32_t kRoom = 4096u;
        static uint32_t word(const uint8_t *rdram, uint32_t a) { uint32_t v; std::memcpy(&v, rdram + (a & 0x1FFFFFCu), 4); return v; }

        // CFnt::drawFont(sign). makePkt calls it for the shadow and the edge too; after the last call it goes on by the full width.
        static void draw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t font = getRegU32(ctx, 4), sign = getRegU32(ctx, 5);
            const int w = ps2xLanguageActive() ? ps2xAccentWidth(sign) : 0;
            if (w == 0)
                return origDraw(rdram, ctx, rt);
            const bool last = getRegU32(ctx, 31) == 0x0010A354u, fixed = (word(rdram, font + 0x3Cu) & 0x200u) != 0u;
            if (fixed)
                ctx->r[5] = _mm_set_epi64x(0, static_cast<int64_t>(sign - 96u));
            origDraw(rdram, ctx, rt);
            if (!last)
                return;
            const int32_t size = static_cast<int32_t>(word(rdram, font + 0x38u));
            const int32_t x = static_cast<int32_t>(word(rdram, font + 0x64u)) - size + (fixed ? size / 2 : w * size / 16);
            std::memcpy(rdram + ((font + 0x64u) & 0x1FFFFFCu), &x, 4);
        }

        // CFnt::getSize: measures the text with plain letters of the same width in the place of the accented ones.
        static void size(uint8_t *rdram, R5900Context *ctx, PS2Runtime *rt)
        {
            const uint32_t at = (getRegU32(ctx, 4) + 0x54u) & 0x1FFFFFCu, text = word(rdram, at);
            if (!ps2xLanguageActive() || text < 0x80000u || text >= 0x2000000u - kRoom)
                return origSize(rdram, ctx, rt);
            if (buffer == 0u)
                prepare(rdram, rt);
            const uint8_t *t = rdram + text;
            bool any = false;
            std::string plain;
            for (size_t i = 0; t[i] != 0u && plain.size() < kRoom - 4u; ++i)
            {
                if (t[i] < 0x80u || t[i + 1] == 0u)
                {
                    plain += static_cast<char>(t[i]);
                    continue;
                }
                const uint32_t k = t[i + 1] < 0x80u ? t[i + 1] - 0x40u : t[i + 1] - 0x41u;
                const int w = t[i] >= 0x88u && t[i] < 0x99u ? ps2xAccentWidth((t[i] - 0x85u) * 188u + k) : 0;
                if (w > 0 && w <= 16)
                {
                    plain += same[w];
                    any = true;
                }
                else
                {
                    plain += static_cast<char>(t[i]);
                    plain += static_cast<char>(t[i + 1]);
                }
                ++i;
            }
            if (!any)
                return origSize(rdram, ctx, rt);
            std::memcpy(rdram + buffer, plain.c_str(), plain.size() + 1u);
            std::memcpy(rdram + at, &buffer, 4);
            origSize(rdram, ctx, rt);
            std::memcpy(rdram + at, &text, 4);
        }

        // When the first text is measured: the game's memory is set up then.
        static void prepare(const uint8_t *rdram, PS2Runtime *rt)
        {
            const uint8_t *widths = rdram + 0x2D93C0u; // CFntMan::proportionalFontWidth, from the space on
            for (char c = 'z'; c > ' '; --c)
                if (widths[c - ' '] <= 16u && c != '%')
                    same[widths[c - ' ']] = c;
            for (int w = 1; w <= 16; ++w)
                if (same[w] == 0)
                    same[w] = same[w - 1] ? same[w - 1] : 'i';
            buffer = rt->guestMalloc(kRoom, 16u);
        }

        static void install(PS2Runtime &runtime)
        {
            origDraw = runtime.lookupFunction(0x0010A448u);
            origSize = runtime.lookupFunction(0x0010A6F8u);
            if (!origDraw || !origSize)
                return;
            runtime.replaceFunction(0x0010A448u, &AccentHook::draw);
            runtime.replaceFunction(0x0010A6F8u, &AccentHook::size);
        }
    };

    void applyMusashiIopHeapFree(PS2Runtime &runtime)
    {
        ps2_game_overrides::bindAddressHandler(runtime, 0x002AAF10u, "sceSifFreeIopHeap");
        ps2_game_overrides::bindAddressHandler(runtime, 0x002AAF88u, "sceSifFreeSysMemory");
        DllEntryHook::orig = runtime.lookupFunction(0x009FB128u);
        if (DllEntryHook::orig)
            runtime.replaceFunction(0x009FB128u, &DllEntryHook::call);
        DllLoadHook::orig = runtime.lookupFunction(0x0028FCB8u);
        if (DllLoadHook::orig)
            runtime.replaceFunction(0x0028FCB8u, &DllLoadHook::call);
        g_ps2xOverlayAllowedFn.store(&musashiOverlayAllowed);
        g_ps2xCheatCount.store(static_cast<int>(sizeof(kMusashiCheats) / sizeof(kMusashiCheats[0])));
        g_ps2xCheats.store(kMusashiCheats);
        g_ps2xModCount.store(static_cast<int>(sizeof(kMusashiMods) / sizeof(kMusashiMods[0])));
        g_ps2xModCredit.store("Made by GAME-BOZZA (github.com/gn754061-design)");
        g_ps2xModList.store(kMusashiMods);
        g_ps2xWarpCount.store(static_cast<int>(sizeof(kMusashiWarps) / sizeof(kMusashiWarps[0])));
        g_ps2xWarps.store(kMusashiWarps);
        g_ps2xWarpFn.store(&musashiWarp);
        g_ps2xLevelGet.store(&musashiLevel);
        g_ps2xWideFn.store(&musashiWideFrame);
        AccentHook::install(runtime);
        ModsHook::orig = runtime.lookupFunction(0x0011FBC0u);
        if (ModsHook::orig)
            runtime.replaceFunction(0x0011FBC0u, &ModsHook::call);
        BlurHook<0x002454B0u>::install(runtime);
        if (const char *v = std::getenv("PS2X_FAR_DETAIL"); !v || v[0] != '0')
        {
            DetailHook<0x0019F8C0u, 0x58u>::install(runtime); // CEnemyManager::main
            DetailHook<0x001BBDC0u, 0x50u>::install(runtime); // CGimmickManager::main
            DetailHook<0x001C4628u, 0x50u>::install(runtime); // CTreasureBoxManager::main
        }
        LoadingHook::orig = runtime.lookupFunction(0x00250F60u);
        if (LoadingHook::orig)
            runtime.replaceFunction(0x00250F60u, &LoadingHook::call);
        HeapEndHook::orig = runtime.lookupFunction(0x00107038u);
        if (HeapEndHook::orig)
            runtime.replaceFunction(0x00107038u, &HeapEndHook::call);
        HeapFullHook::orig = runtime.lookupFunction(0x00107F80u);
        if (HeapFullHook::orig)
            runtime.replaceFunction(0x00107F80u, &HeapFullHook::call);
        BlurHook<0x00245B30u>::install(runtime);
        WorldEnvHook::orig = runtime.lookupFunction(0x001241F0u);
        if (WorldEnvHook::orig)
            runtime.replaceFunction(0x001241F0u, &WorldEnvHook::call);
        FrustumHook::orig = runtime.lookupFunction(0x00134EA8u);
        if (FrustumHook::orig)
            runtime.replaceFunction(0x00134EA8u, &FrustumHook::call);
        g_ps2xLevelSet.store(&musashiSetLevel);
        g_ps2xLateReadbackRa.store(0x0014B4E8u); // CLensEffect::checkOcclusive (is a light hidden: one number, faded anyway)
        MenuDllFixHook::origLoad = runtime.lookupFunction(0x00132588u);
        if (MenuDllFixHook::origLoad)
            runtime.replaceFunction(0x00132588u, &MenuDllFixHook::load);
        MenuDllFixHook::origReloc = runtime.lookupFunction(0x001325C0u);
        if (MenuDllFixHook::origReloc)
            runtime.replaceFunction(0x001325C0u, &MenuDllFixHook::reloc);
        // Display/fade/movie tracing hooks (diagnostics only; they wrap hot functions such as gsSyncPath).
        if (std::getenv("PS2X_TRACE_HOOKS") != nullptr)
        {
            installTraceHook<0x00115DA0u>(runtime, "fadeStart");
            installTraceHook<0x00115EA0u>(runtime, "fadeBlack");
            installTraceHook<0x00115EE8u>(runtime, "fadeWhite");
            installTraceHook<0x00115F30u>(runtime, "fadeA");
            installTraceHook<0x00115F90u>(runtime, "fadeB");
            installTraceHook<0x00129608u>(runtime, "playerCtor");
            installTraceHook<0x00129A48u>(runtime, "playerStart");
            installTraceHook<0x0012A590u>(runtime, "playerSetVolume");
            installTraceHook<0x0014BD18u>(runtime, "sceneFadeUpdate");
            installTraceHook<0x00270108u>(runtime, "sceneEnter");
            installTraceHook<0x0011FF80u>(runtime, "putDispEnvAlpha");
            installTraceHook<0x0011FF08u>(runtime, "putDispEnvPlain");
            installTraceHook<0x0011F2A0u>(runtime, "gameDispInit");
            installTraceHook<0x0011F580u>(runtime, "gdi_11f580");
            installTraceHook<0x0011F680u>(runtime, "gdi_11f680");
            installTraceHook<0x0011F350u>(runtime, "gdi_11f350");
            installTraceHook<0x00120188u>(runtime, "gdi_120188");
            installTraceHook<0x001200F8u>(runtime, "gdi_1200f8");
            installTraceHook<0x0011F728u>(runtime, "gdi_11f728");
            installTraceHook<0x0012B7F0u>(runtime, "movieLibInit");
            installTraceHook<0x0012B940u>(runtime, "movieLibStop");
            installTraceHook<0x0012AB70u>(runtime, "movieLibMainLoop");
            installAlpWatch<0x002909F0u>(runtime, "gsSetDefLoadImage");
            installAlpWatch<0x002A2FA0u>(runtime, "flushCache");
            installAlpWatch<0x00290D18u>(runtime, "gsExecLoadImage");
            installAlpWatch<0x00290070u>(runtime, "gsSyncPath");
            installAlpWatch<0x0011FBC0u>(runtime, "gameTick");
            VsyncFadeHook::orig = runtime.lookupFunction(0x0012BED8u);
            if (VsyncFadeHook::orig)
                runtime.replaceFunction(0x0012BED8u, &VsyncFadeHook::call);
        }
    }
}

PS2_REGISTER_GAME_OVERRIDE("Musashi SLUS-20983 IOP heap free", "SLUS_209.83", 0u, 0u, applyMusashiIopHeapFree)
