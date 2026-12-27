// The library's one entry and the vector unit programs.
#include "ps2_runtime.h"
#include "vu1_compiled_common.h"
#include "vu1_compiled_v2.h"
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
#include "ps2x_vu_programs.inl" // written by make_game.py: the programs and ps2xVuFind()

const Ps2xHostApi *g_host = nullptr;
bool ps2xDllSelect(PS2Runtime &rt, const char *path);

extern "C" __attribute__((visibility("default")))
#if defined(_WIN32)
__declspec(dllexport)
#endif
const Ps2xGame *ps2xGameOpen(const Ps2xHostApi *host)
{
    if (!host || host->version != PS2X_GAME_API_VERSION || host->contextSize != sizeof(R5900Context) || host->vuStateSize != sizeof(VU1State) ||
        host->vuContextSize != sizeof(VuCompiledCtx))
        return nullptr;
    g_host = host;
    static const Ps2xGame game = {PS2X_GAME_API_VERSION, "SLUS-20983", g_ps2RecompiledFunctionTableBase, g_ps2RecompiledFunctionTableEnd, g_ps2RecompiledFunctionTableSlotCount,
                                  g_ps2RecompiledFunctionTable, [](PS2Runtime *rt, const char *path) { return ps2xDllSelect(*rt, path); }, &ps2xVuFind};
    return &game;
}
