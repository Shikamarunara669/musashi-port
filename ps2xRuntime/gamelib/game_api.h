// game_api.h - between the program (launcher, runtime) and the game's translated code, which lies in a library of its own
// (musashi_game.dll / .so / .dylib), made on the player's computer from the player's disc (musashi/tools/make_game.py).
// Plain C functions and plain data only: both sides are built by different compilers.
#pragma once
#include <cstdint>

struct R5900Context;
class PS2Runtime;
struct VuCompiledCtx;

#define PS2X_GAME_API_VERSION 1u

extern "C"
{
    typedef void (*Ps2xGuestFn)(uint8_t *, R5900Context *, PS2Runtime *);
    typedef bool (*Ps2xVuFn)(VuCompiledCtx &, uint32_t);

    struct Ps2xHostApi
    {
        uint32_t version, contextSize, vuStateSize, vuContextSize; // the sizes have to be the same on both sides
        bool (*dispatch)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t target, uint32_t source, uint32_t fallthrough, int32_t kind, const char *name);
        bool (*checkpoint)(PS2Runtime *, uint32_t cycles);
        void (*exception)(PS2Runtime *, R5900Context *, int32_t what);
        void (*syscall)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t id);
        void (*vu0)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t address);
        uint8_t *(*vu0Data)(PS2Runtime *);
        uint64_t (*load)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t address, uint32_t bytes);
        void (*store)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t address, uint32_t bytes, uint64_t value);
        void (*load128)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t address, void *value);
        void (*store128)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t address, const void *value);
        // 0 break, 1 trap, 2 TLBR, 3 TLBWI, 4 TLBWR, 5 TLBP, 6 clear the LL bit
        void (*rare)(PS2Runtime *, uint8_t *, R5900Context *, int32_t what);
        void (*unhandled)(PS2Runtime *, R5900Context *, const char *what);
        bool (*replace)(PS2Runtime *, uint32_t address, Ps2xGuestFn function);
        Ps2xGuestFn (*find)(const char *name, int32_t syscall); // handlers of the runtime by name
    };

    struct Ps2xGame
    {
        uint32_t version;
        const char *serial;
        uint32_t base, end, count;
        const Ps2xGuestFn *table;
        bool (*selectModule)(PS2Runtime *, const char *path);
        Ps2xVuFn (*vuProgram)(uint64_t hash, int32_t unit);
    };
    typedef const Ps2xGame *(*Ps2xGameOpenFn)(const Ps2xHostApi *); // exported as "ps2xGameOpen"; null: does not fit
}
