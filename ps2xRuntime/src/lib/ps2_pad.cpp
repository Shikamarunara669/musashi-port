#include "runtime/ps2_pad.h"
#include "ps2_host_backend.h"
#include <algorithm>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <atomic>

// Steady-clock time (ns) of the last MPEG movie activity (sceMpegGetPicture / DemuxPssRing), set by the MPEG
// stubs. With PS2X_SKIP_FMV=1 the pad holds Start in pulses while a movie plays, so test runs skip it.
std::atomic<int64_t> g_ps2xMpegLastActiveNs{0};
// Display settings overlay (ps2x_overlay_menu.inl): the game gets a released pad while the menu is open, and
// no SELECT while the menu's prompt (SELECT: Display settings) is on screen.
extern std::atomic<bool> g_ps2xOverlayOpen;
extern std::atomic<bool> g_ps2xOverlayPromptVisible;

namespace
{
    constexpr uint8_t kPadAnalogMarker = 0x73;
    constexpr uint8_t kPadStickCenter = 0x80;

    constexpr uint16_t PAD_LEFT = 0x0080u;
    constexpr uint16_t PAD_DOWN = 0x0040u;
    constexpr uint16_t PAD_RIGHT = 0x0020u;
    constexpr uint16_t PAD_UP = 0x0010u;
    constexpr uint16_t PAD_START = 0x0008u;
    constexpr uint16_t PAD_R3 = 0x0004u;
    constexpr uint16_t PAD_L3 = 0x0002u;
    constexpr uint16_t PAD_SELECT = 0x0001u;
    constexpr uint16_t PAD_SQUARE = 0x8000u;
    constexpr uint16_t PAD_CROSS = 0x4000u;
    constexpr uint16_t PAD_CIRCLE = 0x2000u;
    constexpr uint16_t PAD_TRIANGLE = 0x1000u;
    constexpr uint16_t PAD_R1 = 0x0800u;
    constexpr uint16_t PAD_L1 = 0x0400u;
    constexpr uint16_t PAD_R2 = 0x0200u;
    constexpr uint16_t PAD_L2 = 0x0100u;

    // PS2X_PAD_SCRIPT="136:start,141:cross,150:up:0.5,160:lup:3": seconds since the first pad read, button or stick
    // name (lup/ldown/lleft/lright, rup/rdown/rleft/rright push a stick fully), hold time
    // in seconds (default 0.2). Lets test runs drive menus without anyone at the keyboard.
    struct PadScriptEntry
    {
        double at = 0.0;
        double hold = 0.2;
        uint16_t mask = 0u;
        int axis = -1;      // data[] byte index for stick pseudo-buttons (lup/ldown/lleft/lright/rup/rdown/rleft/rright)
        uint8_t value = 0x80u;
        bool logged = false;
    };

    bool padAxisByName(const std::string &n, int &axis, uint8_t &value)
    {
        static const struct { const char *name; int axis; uint8_t value; } kAxes[] = {
            {"lleft", 6, 0x00u}, {"lright", 6, 0xFFu}, {"lup", 7, 0x00u}, {"ldown", 7, 0xFFu},
            {"rleft", 4, 0x00u}, {"rright", 4, 0xFFu}, {"rup", 5, 0x00u}, {"rdown", 5, 0xFFu}};
        for (const auto &e : kAxes)
            if (n == e.name)
            {
                axis = e.axis;
                value = e.value;
                return true;
            }
        return false;
    }

    uint16_t padMaskByName(const std::string &n)
    {
        static const struct { const char *name; uint16_t mask; } kNames[] = {
            {"left", 0x0080u}, {"down", 0x0040u}, {"right", 0x0020u}, {"up", 0x0010u}, {"start", 0x0008u},
            {"r3", 0x0004u}, {"l3", 0x0002u}, {"select", 0x0001u}, {"square", 0x8000u}, {"cross", 0x4000u},
            {"circle", 0x2000u}, {"triangle", 0x1000u}, {"r1", 0x0800u}, {"l1", 0x0400u}, {"r2", 0x0200u}, {"l2", 0x0100u}};
        for (const auto &e : kNames)
            if (n == e.name)
                return e.mask;
        return 0u;
    }

    std::vector<PadScriptEntry> &padScript()
    {
        static std::vector<PadScriptEntry> entries = []()
        {
            std::vector<PadScriptEntry> out;
            const char *env = std::getenv("PS2X_PAD_SCRIPT");
            if (!env)
                return out;
            std::string all(env);
            size_t start = 0;
            while (start < all.size())
            {
                size_t end = all.find(',', start);
                if (end == std::string::npos)
                    end = all.size();
                const std::string item = all.substr(start, end - start);
                start = end + 1;
                const size_t c1 = item.find(':');
                if (c1 == std::string::npos)
                    continue;
                const size_t c2 = item.find(':', c1 + 1);
                PadScriptEntry e;
                e.at = std::atof(item.substr(0, c1).c_str());
                const std::string name = item.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
                e.mask = padMaskByName(name);
                if (e.mask == 0u)
                    padAxisByName(name, e.axis, e.value);
                if (c2 != std::string::npos)
                    e.hold = std::atof(item.substr(c2 + 1).c_str());
                if (e.mask != 0u || e.axis >= 0)
                    out.push_back(e);
            }
            std::fprintf(stderr, "[padscript] %zu entries\n", out.size());
            return out;
        }();
        return entries;
    }
}

bool PSPadBackend::readState(int /*port*/, int /*slot*/, uint8_t *data, size_t size)
{
    if (!data || size < 32)
        return false;

    std::memset(data, 0, 32);
    data[0] = 0x01;
    data[1] = kPadAnalogMarker;
    data[2] = 0xFF;
    data[3] = 0xFF;
    data[4] = data[5] = data[6] = data[7] = kPadStickCenter;

    uint16_t btns = 0xFFFFu;
    constexpr int kGamepad = 0;
    const bool useGamepad = IsGamepadAvailable(kGamepad);
    auto clearBit = [&btns](uint16_t mask)
    { btns &= ~mask; };

    if (useGamepad)
    {
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_FACE_UP))
            clearBit(PAD_UP);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_FACE_DOWN))
            clearBit(PAD_DOWN);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_FACE_LEFT))
            clearBit(PAD_LEFT);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_FACE_RIGHT))
            clearBit(PAD_RIGHT);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
            clearBit(PAD_CROSS);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT))
            clearBit(PAD_CIRCLE);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_FACE_LEFT))
            clearBit(PAD_SQUARE);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_FACE_UP))
            clearBit(PAD_TRIANGLE);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_TRIGGER_1))
            clearBit(PAD_L1);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_TRIGGER_1))
            clearBit(PAD_R1);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_TRIGGER_2))
            clearBit(PAD_L2);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_TRIGGER_2))
            clearBit(PAD_R2);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_MIDDLE_RIGHT))
            clearBit(PAD_START);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_MIDDLE_LEFT))
            clearBit(PAD_SELECT);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_LEFT_THUMB))
            clearBit(PAD_L3);
        if (IsGamepadButtonDown(kGamepad, GAMEPAD_BUTTON_RIGHT_THUMB))
            clearBit(PAD_R3);

        float lx = GetGamepadAxisMovement(kGamepad, GAMEPAD_AXIS_LEFT_X);
        float ly = GetGamepadAxisMovement(kGamepad, GAMEPAD_AXIS_LEFT_Y);
        float rx = GetGamepadAxisMovement(kGamepad, GAMEPAD_AXIS_RIGHT_X);
        float ry = GetGamepadAxisMovement(kGamepad, GAMEPAD_AXIS_RIGHT_Y);
        data[6] = static_cast<uint8_t>(128 + lx * 127);
        data[7] = static_cast<uint8_t>(128 + ly * 127);
        data[4] = static_cast<uint8_t>(128 + rx * 127);
        data[5] = static_cast<uint8_t>(128 + ry * 127);
    }
    else
    {
        if (IsKeyDown(KEY_UP))
            clearBit(PAD_UP);
        if (IsKeyDown(KEY_DOWN))
            clearBit(PAD_DOWN);
        if (IsKeyDown(KEY_LEFT))
            clearBit(PAD_LEFT);
        if (IsKeyDown(KEY_RIGHT))
            clearBit(PAD_RIGHT);
        // Musashi moves with the left stick: WASD drive it, IJKL drive the right stick (camera).
        if (IsKeyDown(KEY_A))
            data[6] = 0x00;
        if (IsKeyDown(KEY_D))
            data[6] = 0xFF;
        if (IsKeyDown(KEY_W))
            data[7] = 0x00;
        if (IsKeyDown(KEY_S))
            data[7] = 0xFF;
        if (IsKeyDown(KEY_J))
            data[4] = 0x00;
        if (IsKeyDown(KEY_L))
            data[4] = 0xFF;
        if (IsKeyDown(KEY_I))
            data[5] = 0x00;
        if (IsKeyDown(KEY_K))
            data[5] = 0xFF;
        if (IsKeyDown(KEY_X) || IsKeyDown(KEY_SPACE))
            clearBit(PAD_CROSS);
        if (IsKeyDown(KEY_C) || IsKeyDown(KEY_ESCAPE))
            clearBit(PAD_CIRCLE);
        if (IsKeyDown(KEY_Z) || IsKeyDown(KEY_KP_0))
            clearBit(PAD_SQUARE);
        if (IsKeyDown(KEY_V) || IsKeyDown(KEY_KP_1))
            clearBit(PAD_TRIANGLE);
        if (IsKeyDown(KEY_Q))
            clearBit(PAD_L1);
        if (IsKeyDown(KEY_E))
            clearBit(PAD_R1);
        if (IsKeyDown(KEY_LEFT_SHIFT))
            clearBit(PAD_L2);
        if (IsKeyDown(KEY_RIGHT_SHIFT))
            clearBit(PAD_R2);
        if (IsKeyDown(KEY_ENTER))
            clearBit(PAD_START);
        if (IsKeyDown(KEY_TAB))
            clearBit(PAD_SELECT);
        if (IsKeyDown(KEY_F)) // the sprint mod
            clearBit(PAD_L3);
    }

    {
        static const bool skipFmv = []() { const char *v = std::getenv("PS2X_SKIP_FMV"); return v && v[0] == '1'; }();
        if (skipFmv)
        {
            const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();
            const int64_t last = g_ps2xMpegLastActiveNs.load(std::memory_order_relaxed);
            // Movie seen in the last 0.5 s: Start down for 0.2 s of every 0.6 s.
            if (last != 0 && nowNs - last < 500000000ll && (nowNs / 1000000ll) % 600ll < 200ll)
            {
                static int64_t s_lastLog = 0;
                if (nowNs - s_lastLog > 2000000000ll)
                {
                    s_lastLog = nowNs;
                    std::fprintf(stderr, "[padscript] skipping FMV: Start\n");
                }
                btns &= ~0x0008u;
            }
        }
        auto &script = padScript();
        if (!script.empty())
        {
            static const auto t0 = std::chrono::steady_clock::now();
            double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (skipFmv)
            {
                // The script is timed from the end of the opening movie (as if it had been skipped at 8 s), so
                // a faster or slower boot does not shift the menu presses.
                static double s_movieEnd = -1.0;
                const int64_t last = g_ps2xMpegLastActiveNs.load(std::memory_order_relaxed);
                const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count();
                if (s_movieEnd == -1.0 && last == 0 && now >= 30.0)
                    s_movieEnd = -2.0; // no movie at all: plain wall-clock script
                if (s_movieEnd == -1.0)
                {
                    if (last != 0 && nowNs - last > 1000000000ll)
                    {
                        s_movieEnd = now;
                        std::fprintf(stderr, "[padscript] opening movie over at t=%.2f; script resumes at 8 s\n", now);
                        now = 8.0;
                    }
                    else
                        now = std::min(now, 7.9);
                }
                else if (s_movieEnd >= 0.0)
                    now = 8.0 + (now - s_movieEnd);
            }
            for (auto &e : script)
            {
                if (now >= e.at && now < e.at + e.hold)
                {
                    btns &= ~e.mask;
                    if (e.axis >= 0)
                        data[e.axis] = e.value;
                    if (!e.logged)
                    {
                        e.logged = true;
                        std::fprintf(stderr, "[padscript] t=%.2f press mask=0x%04x\n", now, e.mask);
                    }
                }
            }
        }
    }
    // PS2X_PAD_LIVE=<file>: lines appended while the game runs, "button[+button...] hold [delay]" (seconds),
    // pressed from the moment they are read. Lets a tester drive a running game from outside.
    if (const char *livePath = std::getenv("PS2X_PAD_LIVE"))
    {
        struct LivePress { double from, to; uint16_t mask; int axis; uint8_t value; };
        static std::vector<LivePress> presses;
        static long offset = 0;
        static double lastPoll = -1.0;
        static const auto t0 = std::chrono::steady_clock::now();
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (now - lastPoll > 0.05)
        {
            lastPoll = now;
            if (FILE *f = std::fopen(livePath, "rb"))
            {
                std::fseek(f, 0, SEEK_END);
                const long size = std::ftell(f);
                if (size < offset)
                    offset = 0; // file replaced
                if (size > offset)
                {
                    std::string text(static_cast<size_t>(size - offset), '\0');
                    std::fseek(f, offset, SEEK_SET);
                    const size_t got = std::fread(text.data(), 1, text.size(), f);
                    text.resize(got);
                    const size_t lastNl = text.rfind('\n');
                    if (lastNl != std::string::npos)
                    {
                        offset += static_cast<long>(lastNl + 1);
                        size_t pos = 0;
                        while (pos <= lastNl)
                        {
                            const size_t eol = text.find('\n', pos);
                            const std::string line = text.substr(pos, eol - pos);
                            pos = eol + 1;
                            char names[200] = {};
                            double hold = 0.2, delay = 0.0;
                            if (std::sscanf(line.c_str(), "%199s %lf %lf", names, &hold, &delay) < 1)
                                continue;
                            std::string all(names);
                            size_t st = 0;
                            while (st <= all.size())
                            {
                                size_t en = all.find('+', st);
                                if (en == std::string::npos)
                                    en = all.size();
                                const std::string nm = all.substr(st, en - st);
                                st = en + 1;
                                LivePress lp{now + delay, now + delay + hold, padMaskByName(nm), -1, 0x80u};
                                if (lp.mask == 0u)
                                    padAxisByName(nm, lp.axis, lp.value);
                                if (lp.mask != 0u || lp.axis >= 0)
                                    presses.push_back(lp);
                            }
                            std::fprintf(stderr, "[padlive] t=%.2f %s\n", now, line.c_str());
                        }
                    }
                }
                std::fclose(f);
            }
        }
        for (const auto &lp : presses)
            if (now >= lp.from && now < lp.to)
            {
                btns &= ~lp.mask;
                if (lp.axis >= 0)
                    data[lp.axis] = lp.value;
            }
        presses.erase(std::remove_if(presses.begin(), presses.end(), [now](const LivePress &lp) { return now >= lp.to; }),
                      presses.end());
    }
    if (g_ps2xOverlayOpen.load(std::memory_order_relaxed))
    {
        btns = 0xFFFFu;
        data[4] = data[5] = data[6] = data[7] = kPadStickCenter;
    }
    else if (g_ps2xOverlayPromptVisible.load(std::memory_order_relaxed))
        btns |= PAD_SELECT;
    data[2] = static_cast<uint8_t>(btns & 0xFF);
    data[3] = static_cast<uint8_t>(btns >> 8);
    return true;
}
