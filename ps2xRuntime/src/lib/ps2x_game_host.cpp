// The program's side of game_api.h: opens the game library beside the program and takes its function table over.
// Only in the build without the game's code (-DPS2X_GAME_LIBRARY=ON).
#include "ps2_runtime.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "../../gamelib/game_api.h"
#include "vu/vu1_compiled_common.h"
#include <filesystem>
#include <unordered_map>
#if defined(_WIN32)
extern "C" __declspec(dllimport) void *__stdcall LoadLibraryW(const wchar_t *);
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *, const char *);
#else
#include <dlfcn.h>
#endif

// Room for the largest table the recompiler makes for this game; what the library brings is copied in.
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x100008u;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x300000u;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = (0x300000u - 0x100008u) / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(0x300000u - 0x100008u) / 4u] = {};

static const Ps2xGame *g_game = nullptr;

static Ps2xGuestFn findHandler(const char *name, int32_t syscall)
{
    static const std::unordered_map<std::string, Ps2xGuestFn> kStubs = {
#define ONE(n) {#n, &ps2_stubs::n},
        PS2_STUB_LIST(ONE)
#undef ONE
    }, kSyscalls = {
#define ONE(n) {#n, &ps2_syscalls::n},
        PS2_SYSCALL_LIST(ONE)
#undef ONE
    };
    const auto &m = syscall ? kSyscalls : kStubs;
    const auto it = m.find(name);
    if (it != m.end())
        return it->second;
    std::fprintf(stderr, "[game] no handler named %s\n", name);
    return [](uint8_t *, R5900Context *ctx, PS2Runtime *) { setReturnU32(ctx, 0u); };
}

static const Ps2xHostApi g_api = {
    PS2X_GAME_API_VERSION, sizeof(R5900Context), sizeof(VU1State), sizeof(VuCompiledCtx),
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t t, uint32_t s, uint32_t f, int32_t k, const char *n) { return r->dispatchGuestBranch(m, c, t, s, f, static_cast<PS2Runtime::GuestBranchKind>(k), n); },
    [](PS2Runtime *r, uint32_t n) { return r->eeCheckpointDue(n); },
    [](PS2Runtime *r, R5900Context *c, int32_t e) { r->SignalException(c, static_cast<PS2Exception>(e)); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t id) { r->handleSyscall(m, c, id); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t a) { r->executeVU0Microprogram(m, c, a); },
    [](PS2Runtime *r) { return static_cast<uint8_t *>(r->memory().getVU0Data()); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t a, uint32_t n) -> uint64_t { return n == 1 ? r->Load8(m, c, a) : n == 2 ? r->Load16(m, c, a) : n == 4 ? r->Load32(m, c, a) : r->Load64(m, c, a); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t a, uint32_t n, uint64_t v)
    {
        if (n == 1) r->Store8(m, c, a, static_cast<uint8_t>(v));
        else if (n == 2) r->Store16(m, c, a, static_cast<uint16_t>(v));
        else if (n == 4) r->Store32(m, c, a, static_cast<uint32_t>(v));
        else r->Store64(m, c, a, v);
    },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t a, void *v) { const __m128i x = r->Load128(m, c, a); std::memcpy(v, &x, 16); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, uint32_t a, const void *v) { __m128i x; std::memcpy(&x, v, 16); r->Store128(m, c, a, x); },
    [](PS2Runtime *r, uint8_t *m, R5900Context *c, int32_t what)
    {
        switch (what)
        {
        case 0: r->handleBreak(m, c); break;
        case 1: r->handleTrap(m, c); break;
        case 2: r->handleTLBR(m, c); break;
        case 3: r->handleTLBWI(m, c); break;
        case 4: r->handleTLBWR(m, c); break;
        case 5: r->handleTLBP(m, c); break;
        default: r->clearLLBit(c); break;
        }
    },
    [](PS2Runtime *, R5900Context *c, const char *what) { throw std::runtime_error(std::string(what) + " pc " + std::to_string(c->pc)); },
    [](PS2Runtime *r, uint32_t a, Ps2xGuestFn f) { return r->replaceFunction(a, f); },
    &findHandler};

// Empty: the game is there. Otherwise what is wrong.
std::string ps2xLoadGame(const std::filesystem::path &file)
{
    if (g_game)
        return "";
#if !defined(__ANDROID__) // there it is a name only, found among the app's own libraries
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec))
        return "The game has not been built yet.";
#endif
#if defined(_WIN32)
    void *lib = LoadLibraryW(file.c_str());
    const auto open = lib ? reinterpret_cast<Ps2xGameOpenFn>(GetProcAddress(lib, "ps2xGameOpen")) : nullptr;
#else
    void *lib = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        std::fprintf(stderr, "[game] %s\n", dlerror());
    const auto open = lib ? reinterpret_cast<Ps2xGameOpenFn>(dlsym(lib, "ps2xGameOpen")) : nullptr;
#endif
    const Ps2xGame *game = open ? open(&g_api) : nullptr;
    if (!game || game->version != PS2X_GAME_API_VERSION || game->base != g_ps2RecompiledFunctionTableBase || game->end > g_ps2RecompiledFunctionTableEnd)
        return "The game was built for another version of this program.";
    std::copy(game->table, game->table + game->count, g_ps2RecompiledFunctionTable);
    g_game = game;
    std::fprintf(stderr, "[game] %s, %u places\n", game->serial, game->count);
    return "";
}
bool ps2xDllSelect(PS2Runtime &rt, const char *path) { return g_game && g_game->selectModule(&rt, path); }
Ps2xVuFn ps2xGameVu(uint64_t hash, int unit) { return g_game ? g_game->vuProgram(hash, unit) : nullptr; }
