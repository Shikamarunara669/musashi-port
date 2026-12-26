#!/usr/bin/env python3
"""Adds the Musashi test hooks to a padmap.py-generated ps2_pad.cpp:
PS2X_SKIP_FMV (pulse Start while an MPEG movie plays), PS2X_PAD_SCRIPT (timed presses and stick
pushes), and the g_ps2xMpegLastActiveNs global the MPEG stubs write. Usage: pad_overlay.py in.cpp out.cpp"""
import sys
HELPERS = r'''    // PS2X_PAD_SCRIPT="136:start,141:cross,150:up:0.5,160:lup:3": seconds since the first pad read, button or stick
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
    }'''
OVERLAY = r'''    {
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
'''
s = open(sys.argv[1]).read()
assert "generated by console-controller" in s and "PS2X_PAD_SCRIPT" not in s
s = s.replace('#include <atomic>\n', '#include <atomic>\n#include <algorithm>\n#include <chrono>\n', 1)
s = s.replace('\nnamespace\n{\n', '\n// Steady-clock time (ns) of the last MPEG movie activity, set by the MPEG stubs (PS2X_SKIP_FMV).\n'
              'std::atomic<int64_t> g_ps2xMpegLastActiveNs{0};\n\nnamespace\n{\n' + HELPERS + '\n', 1)
anchor = '    data[2] = static_cast<uint8_t>(report.buttons & 0xFFu);'
hook = ('    if (port == 0)\n    {\n        uint16_t btns = report.buttons;\n        data[4] = report.rx;\n        data[5] = report.ry;\n'
        '        data[6] = report.lx;\n        data[7] = report.ly;\n'
        + '\n'.join(('    ' + l) if l else l for l in OVERLAY.rstrip('\n').split('\n')) + '\n'
        '        report.buttons = btns;\n        report.rx = data[4];\n        report.ry = data[5];\n        report.lx = data[6];\n        report.ly = data[7];\n    }\n\n')
assert s.count(anchor) == 1
s = s.replace(anchor, hook + anchor)
open(sys.argv[2], 'w').write(s)
