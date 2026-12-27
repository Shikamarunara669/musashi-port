// The runtime's handlers, asked for by name when they are first called.
#pragma once
#include "ps2_runtime.h"
#define PS2X_HANDLER(name, kind) inline void name(uint8_t *m, R5900Context *c, PS2Runtime *r) { static Ps2xGuestFn f = nullptr; if (!f) f = g_host->find(#name, kind); f(m, c, r); }
#include "ps2x_handlers.inl" // the ones the code uses, written by make_game.py
