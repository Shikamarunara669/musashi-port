// ps2x_overlay_menu.inl - display settings overlay drawn by the port over the game (included by ps2_runtime.cpp).
//
// Opens from the title screen and the pause menu (a game override says when: g_ps2xOverlayAllowedFn), with
// SELECT on a pad or Tab on the keyboard; F2 opens it anywhere. While it is open the game gets a released pad
// (ps2_pad.cpp checks g_ps2xOverlayOpen). Settings are kept in ps2x_settings.ini next to the runner executable.
//
// Settings: display mode (windowed / fullscreen / borderless), resolution (common modes up to 3840x2160 that
// fit the monitor), internal resolution (native or 2x, paraLLEl-GS high-resolution scanout from 4x SSAA),
// anti-aliasing (SSAA 2x..16x), aspect ratio, image filter, V-Sync and an FPS counter.

#include "ps2x_overlay_fonts.inl"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

// Shared with ps2_pad.cpp (released pad while the menu is open), game_overrides.cpp (when the prompt is shown)
// and gs_pgs_bridge.cpp (super sampling and high-resolution scanout).
#include "rlgl.h" // part of raylib
extern std::atomic<const char *> g_ps2xEeHostWait; // ps2_memory.cpp
extern std::atomic<const char *> g_ps2xPgsWhere;

std::atomic<bool> g_ps2xOverlayOpen{false};
std::atomic<bool> g_ps2xOverlayPromptVisible{false};
std::atomic<bool (*)(const uint8_t *)> g_ps2xOverlayAllowedFn{nullptr};
std::atomic<int> g_ps2xPgsSuperSampling{1};
std::atomic<int> g_ps2xPgsHalfRate{0};       // drawing: 0 every frame, 1 every second one, 2 by itself
std::atomic<int> g_ps2xPgsUpscaler{0}, g_ps2xPgsUpscale{1}; // FSR 2, 3 or 4 on the graphics chip (gs_pgs_bridge.cpp); 1 performance, 2 quality, 3 best
std::atomic<int> g_ps2xPgsInternal{1};       // times 512x448, 1 to 6
std::atomic<int> g_ps2xShowW{0}, g_ps2xShowH{0}; // the size the picture is shown at: the graphics chip hands it over no larger
std::atomic<bool> g_ps2xPgsNoFsr4{false};    // tried, does not run on this graphics chip
std::atomic<int> g_ps2xPgsAmdFrames{0};      // AMD's generated frames: 0 no, 1 always, 2 while every second frame is left out
std::atomic<bool> g_ps2xPgsHalfNow{false};  // every second one now (gs_pgs_bridge.cpp)
std::atomic<bool> g_ps2xPgsHiResScanout{false};
std::atomic<bool> g_ps2xPgsQuadScanout{false}; // 2048x1792: every sample of 16x is a pixel
std::atomic<bool> g_ps2xPgsNewTextures{false};
std::atomic<bool> g_ps2xGameBlur{false}; // the game's own background blur (it leaves copies of the characters beside them)
std::string g_ps2xPgsTexturePack; // textures/new.pak beside the settings file; empty: there is none. Set before the GS starts.
std::atomic<int> g_ps2xPgsMaxSuperSampling{16};
std::atomic<bool> g_ps2xPgsStrong{false}; // a graphics card of its own (gs_pgs_bridge.cpp)
std::atomic<bool> g_ps2xPgsLarge{false};  // ... with 8 GB or more and 16 samples
std::atomic<bool> g_ps2xPgsDynamicSuperSampling{false};
// Cheats a game override offers in the menu (game_overrides.cpp sets them): name, one-line hint, and a function
// called every frame on the host thread with guest RAM while the cheat is on.
struct Ps2xCheat
{
    const char *name;
    const char *hint;
    void (*apply)(uint8_t *rdram);
};
std::atomic<const Ps2xCheat *> g_ps2xCheats{nullptr};
// Places the Cheats page can warp to, and the game's function that does it (false: not possible right now, asked again
// next frame).
struct Ps2xWarp
{
    const char *name;
    int area, scene;
};
std::atomic<const Ps2xWarp *> g_ps2xWarps{nullptr};
std::atomic<int> g_ps2xWarpCount{0};
std::atomic<bool (*)(uint8_t *, int, int)> g_ps2xWarpFn{nullptr};
// Level row: level reached now (0: no game loaded) and raising it. 30 is the top.
std::atomic<int (*)(const uint8_t *)> g_ps2xLevelGet{nullptr};
std::atomic<bool (*)(uint8_t *, int)> g_ps2xLevelSet{nullptr};
// Widescreen: the game's function gets the wanted shape each frame (width / height, 0: 4:3), sets its camera and says
// whether the picture has that shape now
// (movies and title screens stay 4:3). HUD size in percent, for the game's own scaling of its 2D parts.
std::atomic<bool (*)(uint8_t *, float, int)> g_ps2xWideFn{nullptr};
// Button signs shown now: 0 PlayStation (the game's own), 1 Xbox, 2 Nintendo.
std::atomic<int> g_ps2xButtonStyle{0};
// Mods the game offers (ps2x_mods.cpp carries them out, game_overrides.cpp names them); bit i of g_ps2xMods: mod i is on.
struct Ps2xMod
{
    const char *name, *hint;
};
std::atomic<const Ps2xMod *> g_ps2xModList{nullptr};
std::atomic<int> g_ps2xModCount{0};
std::atomic<const char *> g_ps2xModCredit{nullptr};
extern std::atomic<uint32_t> g_ps2xMods;
std::atomic<int> g_ps2xCheatCount{0}; // set by the bridge at init: SSAA can change live

namespace ps2xov
{
    struct Settings
    {
        int winMode = 0;      // 0 windowed, 1 fullscreen, 2 borderless
        int resW = 960, resH = 720;
        int internalRes = 1;  // 1, 2 (from the samples of 2x anti-aliasing and up), 3, 4 (from 16x), 5, 6 (from 16x over several frames)
        int ssaa = 0;         // 0 automatic, 1, 2, 4, 8, 16
        int aspect = 0;       // 0 4:3, 1 16:9 stretched, 2 fill window, 3 16:9 wide (the camera sees more), 4 16:10 wide
        int hud = 100;        // HUD size in percent
        int buttons = 0;      // button signs: 0 those of the connected controller, 1 PlayStation, 2 Xbox, 3 Nintendo
        bool blur = false;    // the game's own background blur
        bool newTex = true;   // the textures of the pack, if there is one
        int filter = 2;       // 0 sharp (nearest), 1 smooth (bilinear), 2 FSR 1.0 (EASU upscale + RCAS sharpen), 3 FSR 2, 4 FSR 3, 5 FSR 4 (from many pictures)
        int fsrScale = 0;     // FSR 2 to 4: 0 auto, 1 performance (from 512x448), 2 quality (from 1024x896), 3 best (the same, 16 samples)
        bool vsync = true;
        bool fps = false;
        // Generated pictures. 1: between two of the game's 60 (screens above 60 Hz). 3: only every second frame is drawn and
        // the others are generated (weak graphics chips). 2: that, but only while the chip is too slow for all of them.
        int frameGen = 2;
        bool amdFrames = false; // by AMD FSR 3, with the game's real movement, instead of the runtime's own way
        uint32_t cheats = 0;  // bit i: cheat i of the game's list is on
        uint32_t mods = 0;    // bit i: mod i is on
        int language = 0;     // 0 English, 1 French, 2 German, 3 Spanish, 4 Italian (ps2x_language.cpp)
    };

    static const char *const kLanguageCodes[kPs2xLanguageCount] = {"en", "fr", "de", "es", "it"};
    static int languageByCode(const std::string &code)
    {
        for (int i = 1; i < kPs2xLanguageCount; ++i)
            if (code == kLanguageCodes[i])
                return i;
        return 0;
    }

    static const char *const kButtonNames[4] = {"auto", "playstation", "xbox", "nintendo"};
    static int buttonsByName(const std::string &name)
    {
        for (int i = 1; i < 4; ++i)
            if (name == kButtonNames[i])
                return i;
        return 0;
    }

    struct Mode
    {
        int w, h;
    };
    static const Mode kModes[] = {
        {640, 480}, {800, 600}, {960, 720}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 800}, {1280, 960},
        {1280, 1024}, {1360, 768}, {1366, 768}, {1440, 900}, {1440, 1080}, {1600, 900}, {1600, 1200}, {1680, 1050},
        {1920, 1080}, {1920, 1200}, {1920, 1440}, {2048, 1536}, {2560, 1080}, {2560, 1440}, {2560, 1600},
        {2880, 1800}, {2880, 2160}, {3024, 1890}, {3200, 1800}, {3440, 1440}, {3456, 2160}, {3840, 1600}, {3840, 2160}};

    static Settings g_set;          // applied
    static bool g_wideNow = false;  // 16:9 wide: the game draws a wide picture now
    static std::string g_path;      // settings file
    static std::once_flag g_loadOnce;

    static std::string trim(const std::string &s)
    {
        size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    }

    static const char *const kFilterNames[6] = {"sharp", "smooth", "fsr", "fsr2", "fsr3", "fsr4"};
#ifdef _WIN32
    static constexpr int kFilters = 6;
#else
    static constexpr int kFilters = 5; // AMD's library with FSR 4 is for Windows
#endif
    static int filterByName(const std::string &name)
    {
        for (int i = 0; i < 6; ++i)
            if (name == kFilterNames[i])
                return std::min(i, kFilters - 1);
        return 2;
    }
    // What "Auto" means here: a graphics card of its own draws four times the points without noticing.
    static int fsrLevel(int wanted) { return wanted != 0 ? wanted : g_ps2xPgsLarge.load() ? 3 : g_ps2xPgsStrong.load() ? 2 : 1; }

    static void passFrames() // upscaling and frame generation, for the GS thread
    {
        g_ps2xPgsHalfRate.store(g_set.frameGen >= 2 ? (g_set.frameGen == 3 ? 1 : 2) : 0);
        g_ps2xPgsUpscaler.store(g_set.filter >= 3 ? g_set.filter - 1 : 0);
        g_ps2xPgsUpscale.store(fsrLevel(g_set.fsrScale));
        g_ps2xPgsAmdFrames.store(!g_set.amdFrames || g_set.frameGen == 0 ? 0 : g_set.frameGen == 1 ? 1 : 2);
    }

    static int realInternal(int requested, int ssaa);
    static void load(const std::string &dir)
    {
        std::call_once(g_loadOnce, [&]()
                       {
            g_path = (dir.empty() ? std::string(".") : dir) + "/ps2x_settings.ini";
            if (FILE *f = std::fopen(g_path.c_str(), "r"))
            {
                char line[256];
                while (std::fgets(line, sizeof(line), f))
                {
                    std::string l(line);
                    const size_t eq = l.find('=');
                    if (l.empty() || l[0] == '#' || l[0] == ';' || eq == std::string::npos)
                        continue;
                    const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
                    const int n = std::atoi(v.c_str());
                    if (k == "display_mode") g_set.winMode = (v == "fullscreen") ? 1 : (v == "borderless") ? 2 : 0;
                    else if (k == "resolution") { int w = 0, h = 0; if (std::sscanf(v.c_str(), "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240) { g_set.resW = w; g_set.resH = h; } }
                    else if (k == "internal_resolution") g_set.internalRes = std::max(1, std::min(6, n));
                    else if (k == "ssaa") g_set.ssaa = (v == "auto") ? 0 : (n == 2 || n == 4 || n == 8 || n == 16) ? n : 1;
                    else if (k == "aspect") g_set.aspect = (v == "16:9") ? 1 : (v == "fill") ? 2 : (v == "wide") ? 3 : (v == "wide16:10") ? 4 : 0;
                    else if (k == "hud_size") g_set.hud = std::max(50, std::min(150, n));
                    else if (k == "button_icons") g_set.buttons = buttonsByName(v);
                    else if (k == "background_blur") g_set.blur = (v == "original");
                    else if (k == "textures") g_set.newTex = (v != "original");
                    else if (k == "filter") g_set.filter = filterByName(v);
                    else if (k == "fsr_quality") g_set.fsrScale = std::max(0, std::min(3, n));
                    else if (k == "frame_generator") g_set.amdFrames = v == "fsr3";
                    else if (k == "vsync") g_set.vsync = (n != 0);
                    else if (k == "fps_counter") g_set.fps = (n != 0);
                    else if (k == "frame_generation") g_set.frameGen = std::max(0, std::min(3, static_cast<int>(n)));
                    else if (k == "mods") g_set.mods = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 16));
                    else if (k == "language") g_set.language = languageByCode(v);
                    else if (k == "cheats") g_set.cheats = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 16));
                }
                std::fclose(f);
                std::fprintf(stderr, "[settings] loaded %s\n", g_path.c_str());
            }
            if (g_set.internalRes >= 2 && g_set.ssaa == 1)
                g_set.ssaa = 2;
            {
                const std::string pack = (dir.empty() ? std::string(".") : dir) + "/textures/new.pak";
                if (FILE *t = std::fopen(pack.c_str(), "rb"))
                {
                    std::fclose(t);
                    g_ps2xPgsTexturePack = pack;
                }
                g_ps2xPgsNewTextures.store(g_set.newTex);
                g_ps2xGameBlur.store(g_set.blur);
                g_ps2xMods.store(g_set.mods);
                g_ps2xLanguage.store(g_set.language);
            }
            g_ps2xPgsSuperSampling.store(g_set.ssaa);
            passFrames();
            g_ps2xPgsInternal.store(g_set.internalRes);
            g_ps2xPgsHiResScanout.store(realInternal(g_set.internalRes, g_set.ssaa) >= 2);
        g_ps2xPgsQuadScanout.store(realInternal(g_set.internalRes, g_set.ssaa) >= 3 && g_set.ssaa == 16); });
    }

    // For the paraLLEl-GS bridge: the SSAA rate wanted at start (decides whether SSAA can change live).
    static int startupSuperSampling(const std::string &dir)
    {
        load(dir);
        if (g_set.filter >= 3) // the bridge has found out by now what kind of graphics chip this is
        {
            g_ps2xPgsUpscale.store(fsrLevel(g_set.fsrScale));
            return fsrLevel(g_set.fsrScale) >= 2 ? 4 : g_set.ssaa;
        }
        return g_set.ssaa;
    }

    static void save()
    {
        if (g_path.empty())
            return;
        if (FILE *f = std::fopen(g_path.c_str(), "w"))
        {
            std::fprintf(f, "# Display settings (written by the in-game settings menu)\n");
            std::fprintf(f, "display_mode = %s\n", g_set.winMode == 1 ? "fullscreen" : g_set.winMode == 2 ? "borderless" : "windowed");
            std::fprintf(f, "resolution = %dx%d\n", g_set.resW, g_set.resH);
            std::fprintf(f, "internal_resolution = %d\n", g_set.internalRes);
            if (g_set.ssaa == 0)
                std::fprintf(f, "ssaa = auto\n");
            else
                std::fprintf(f, "ssaa = %d\n", g_set.ssaa);
            std::fprintf(f, "aspect = %s\n", g_set.aspect == 1 ? "16:9" : g_set.aspect == 2 ? "fill" : g_set.aspect == 3 ? "wide" : g_set.aspect == 4 ? "wide16:10" : "4:3");
            std::fprintf(f, "hud_size = %d\n", g_set.hud);
            std::fprintf(f, "button_icons = %s\n", kButtonNames[g_set.buttons]);
            std::fprintf(f, "background_blur = %s\n", g_set.blur ? "original" : "off");
            std::fprintf(f, "textures = %s\n", g_set.newTex ? "new" : "original");
            std::fprintf(f, "filter = %s\n", kFilterNames[g_set.filter]);
            std::fprintf(f, "fsr_quality = %d\n", g_set.fsrScale);
            std::fprintf(f, "vsync = %d\n", g_set.vsync ? 1 : 0);
            std::fprintf(f, "fps_counter = %d\n", g_set.fps ? 1 : 0);
            std::fprintf(f, "frame_generation = %d\n", g_set.frameGen);
            std::fprintf(f, "frame_generator = %s\n", g_set.amdFrames ? "fsr3" : "own");
            std::fprintf(f, "cheats = %x\n", g_set.cheats);
            std::fprintf(f, "mods = %x\n", g_set.mods);
            std::fprintf(f, "language = %s\n", kLanguageCodes[g_set.language]);
            std::fclose(f);
        }
    }

    // Windowed: modes that fit the current monitor (screen coordinates) plus the monitor's own size.
    // Fullscreen: the resolution the game picture is rendered at, then scaled to fill the screen: every mode up to 4K.
    static std::vector<Mode> availableModes(int winMode)
    {
        const int mon = GetCurrentMonitor();
        const int mw = GetMonitorWidth(mon), mh = GetMonitorHeight(mon);
        std::vector<Mode> out;
        for (const Mode &m : kModes)
            if (winMode == 1 || mw <= 0 || (m.w <= mw && m.h <= mh))
                out.push_back(m);
        bool haveNative = false;
        for (const Mode &m : out)
            haveNative |= (m.w == mw && m.h == mh);
        if (!haveNative && mw > 0 && mh > 0)
        {
            out.push_back({mw, mh});
            std::sort(out.begin(), out.end(), [](const Mode &a, const Mode &b)
                      { return a.w != b.w ? a.w < b.w : a.h < b.h; });
        }
        return out;
    }

#if defined(__APPLE__)
    // macOS: fullscreen and borderless use the system's own fullscreen (its own Space, menu bar hidden). Exclusive
    // video-mode switching gives a framebuffer that does not match the window there (wrong scaling).
    static bool macIsFullscreen()
    {
        id win = static_cast<id>(GetWindowHandle());
        if (!win)
            return false;
        const unsigned long mask = reinterpret_cast<unsigned long (*)(id, SEL)>(objc_msgSend)(win, sel_registerName("styleMask"));
        return (mask & (1ul << 14)) != 0; // NSWindowStyleMaskFullScreen
    }
    static void macSetFullscreen(bool on)
    {
        id win = static_cast<id>(GetWindowHandle());
        if (!win || macIsFullscreen() == on)
            return;
        const unsigned long behavior = reinterpret_cast<unsigned long (*)(id, SEL)>(objc_msgSend)(win, sel_registerName("collectionBehavior"));
        reinterpret_cast<void (*)(id, SEL, unsigned long)>(objc_msgSend)(win, sel_registerName("setCollectionBehavior:"), behavior | (1ul << 7)); // FullScreenPrimary
        reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend)(win, sel_registerName("toggleFullScreen:"), nullptr);
    }
#endif

    static bool g_pendingWindowSize = false; // windowed size to set once the window has left fullscreen

    static void placeWindow(const Settings &s)
    {
        const int mon = GetCurrentMonitor();
        const int mw = GetMonitorWidth(mon), mh = GetMonitorHeight(mon);
        int w = s.resW, h = s.resH;
        if (mw > 0 && mh > 0)
        {
            w = std::min(w, mw);
            h = std::min(h, mh);
        }
        if (const char *shape = std::getenv("PS2X_WINDOW")) // tests: the shape of a phone, "2400x1080"
            std::sscanf(shape, "%dx%d", &w, &h);
        SetWindowSize(w, h);
        if (mw > 0 && mh > 0)
        {
            const Vector2 mp = GetMonitorPosition(mon);
            SetWindowPosition(static_cast<int>(mp.x) + (mw - w) / 2, static_cast<int>(mp.y) + (mh - h) / 2);
        }
    }

    static void applyWindow(const Settings &s)
    {
        // Never exclusive fullscreen (video mode switches): fullscreen and borderless both cover the monitor at the
        // desktop resolution; in fullscreen the game picture is rendered at the chosen resolution and scaled.
        if (IsWindowFullscreen())
            ToggleFullscreen();
#if defined(__APPLE__)
        if (IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE))
            ToggleBorderlessWindowed();
        if (s.winMode == 0)
        {
            if (macIsFullscreen())
            {
                macSetFullscreen(false);
                g_pendingWindowSize = true; // the size is set when the exit animation is over
            }
            else
                placeWindow(s);
        }
        else
            macSetFullscreen(true);
#else
        const bool borderless = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
        if (s.winMode == 0)
        {
            if (borderless)
                ToggleBorderlessWindowed();
            placeWindow(s);
        }
        else if (!borderless)
            ToggleBorderlessWindowed();
#endif
        std::fprintf(stderr, "[settings] display mode %d %dx%d -> screen %dx%d render %dx%d\n", s.winMode, s.resW, s.resH,
                     GetScreenWidth(), GetScreenHeight(), GetRenderWidth(), GetRenderHeight());
    }

    static bool g_vsyncHeld = false;        // frame generation on a slow screen: V-Sync stays off meanwhile
    static uint64_t g_generatedFrames = 0u; // pictures made by frame generation and shown (ps2_runtime.cpp counts)
    static void applyVsync(bool on)
    {
        if (on && !g_vsyncHeld)
            SetWindowState(FLAG_VSYNC_HINT);
        else
            ClearWindowState(FLAG_VSYNC_HINT);
    }
    static void holdVsync(bool hold)
    {
        if (hold == g_vsyncHeld)
            return;
        g_vsyncHeld = hold;
        applyVsync(g_set.vsync);
    }

    // ---------------------------------------------------------------- drawing helpers
    struct Fonts
    {
        Font title{}, body{};
        bool ok = false;
        int size = 0;
    };
    static Fonts g_fonts;

    static void ensureFonts(int px)
    {
        // Rasterised for the current window height; reloaded when the window changes a lot.
        if (g_fonts.ok && std::abs(g_fonts.size - px) < px / 4)
            return;
        if (g_fonts.ok)
        {
            UnloadFont(g_fonts.title);
            UnloadFont(g_fonts.body);
        }
        // Rasterised at the framebuffer's pixel density (HiDPI screens draw 2 pixels per point).
        const float dpi = std::max(1.0f, static_cast<float>(GetRenderHeight()) / std::max(1, GetScreenHeight()));
        const int rpx = std::min(256, static_cast<int>(px * dpi));
        g_fonts.title = LoadFontFromMemory(".ttf", kPs2xFont_title, static_cast<int>(sizeof(kPs2xFont_title)), rpx * 2, nullptr, 0);
        g_fonts.body = LoadFontFromMemory(".ttf", kPs2xFont_body, static_cast<int>(sizeof(kPs2xFont_body)), rpx, nullptr, 0);
        SetTextureFilter(g_fonts.title.texture, TEXTURE_FILTER_BILINEAR);
        SetTextureFilter(g_fonts.body.texture, TEXTURE_FILTER_BILINEAR);
        g_fonts.size = px;
        g_fonts.ok = true;
    }

    static const Color kGold{214, 170, 84, 255};
    static const Color kGoldDim{214, 170, 84, 90};
    static const Color kCream{244, 234, 214, 255};
    static const Color kGrey{150, 150, 160, 255};
    static const Color kOrange{247, 146, 38, 255};
    static const Color kEmber{150, 30, 10, 255};

    static void textShadow(Font f, const char *t, Vector2 p, float sz, Color c)
    {
        DrawTextEx(f, t, Vector2{p.x + sz * 0.06f, p.y + sz * 0.07f}, sz, 1.0f, Color{0, 0, 0, 170});
        DrawTextEx(f, t, p, sz, 1.0f, c);
    }

    static void arrow(Vector2 c, float s, bool right, Color col)
    {
        if (right)
            DrawTriangle(Vector2{c.x - s * 0.5f, c.y - s * 0.6f}, Vector2{c.x - s * 0.5f, c.y + s * 0.6f}, Vector2{c.x + s * 0.6f, c.y}, col);
        else
            DrawTriangle(Vector2{c.x + s * 0.5f, c.y - s * 0.6f}, Vector2{c.x - s * 0.6f, c.y}, Vector2{c.x + s * 0.5f, c.y + s * 0.6f}, col);
    }

    enum class Btn
    {
        Cross,
        Circle,
        Triangle,
        Square,
        Select,
        DPad
    };
    // Which signs the connected controller has. (Without one: the PlayStation's, like the game.)
    static int connectedStyle()
    {
        static double next = 0.0;
        static int style = 0;
        if (GetTime() < next)
            return style;
        next = GetTime() + 0.5;
        style = 0;
        for (int i = 0; i < 4; ++i)
        {
            if (!IsGamepadAvailable(i))
                continue;
            const char *raw = GetGamepadName(i);
            std::string name = raw ? raw : "";
            for (char &ch : name)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const auto has = [&name](const char *w) { return name.find(w) != std::string::npos; };
            if (has("nintendo") || has("switch") || has("joy-con") || has("pro controller"))
                style = 2;
            else if (has("xbox") || has("xinput") || has("x-box") || has("microsoft"))
                style = 1;
            break;
        }
        return style;
    }
    // The signs of the other controllers (textures/menu/signs.png, see musashi/tools/button_signs.py): cell of 128 x 128.
    static Texture2D g_signs{};
    static bool signCell(int col, int row, int cells, Vector2 c, float h, float a)
    {
        const int style = g_ps2xButtonStyle.load(std::memory_order_relaxed);
        if (style == 0 || g_signs.id == 0)
            return false;
        const float w = h * static_cast<float>(cells);
        DrawTexturePro(g_signs, Rectangle{col * 128.0f, (row + (style - 1) * 4) * 128.0f, cells * 128.0f, 128.0f},
                       Rectangle{c.x - w * 0.5f, c.y - h * 0.5f, w, h}, Vector2{0.0f, 0.0f}, 0.0f, Color{255, 255, 255, static_cast<unsigned char>(255.0f * a)});
        return true;
    }

    static void buttonIcon(Vector2 c, float r, Btn b)
    {
        if (b != Btn::DPad &&
            signCell(b == Btn::Cross ? 0 : b == Btn::Circle ? 1 : b == Btn::Square ? 2 : b == Btn::Triangle ? 3 : 4, 0, 1, c, r * 2.45f, 1.0f))
            return;
        DrawCircleV(c, r, Color{20, 24, 40, 230});
        DrawCircleLinesV(c, r, kGoldDim);
        const float k = r * 0.5f;
        switch (b)
        {
        case Btn::Cross:
            DrawLineEx(Vector2{c.x - k, c.y - k}, Vector2{c.x + k, c.y + k}, r * 0.22f, Color{130, 170, 255, 255});
            DrawLineEx(Vector2{c.x - k, c.y + k}, Vector2{c.x + k, c.y - k}, r * 0.22f, Color{130, 170, 255, 255});
            break;
        case Btn::Circle:
            DrawRing(c, k * 0.75f, k * 1.15f, 0.0f, 360.0f, 24, Color{255, 110, 120, 255});
            break;
        case Btn::Triangle:
            DrawTriangleLines(Vector2{c.x, c.y - k * 1.05f}, Vector2{c.x - k * 1.0f, c.y + k * 0.7f}, Vector2{c.x + k * 1.0f, c.y + k * 0.7f}, Color{90, 220, 180, 255});
            break;
        case Btn::Square:
            DrawRectangleLinesEx(Rectangle{c.x - k * 0.9f, c.y - k * 0.9f, k * 1.8f, k * 1.8f}, r * 0.2f, Color{240, 150, 220, 255});
            break;
        case Btn::Select:
            DrawRectangleRounded(Rectangle{c.x - k * 1.1f, c.y - k * 0.45f, k * 2.2f, k * 0.9f}, 0.5f, 6, kCream);
            break;
        case Btn::DPad:
            arrow(Vector2{c.x - k * 0.55f, c.y}, k * 0.75f, false, kCream);
            arrow(Vector2{c.x + k * 0.55f, c.y}, k * 0.75f, true, kCream);
            break;
        }
    }

    // ---------------------------------------------------------------- FSR 1.0 upscaling (AMD FidelityFX Super
    // Resolution 1, MIT licence, Copyright (c) 2021 Advanced Micro Devices, Inc.): EASU edge-adaptive upscale to the
    // output size, then RCAS sharpening. GLSL 330 (raylib's desktop OpenGL 3.3).
    static const char *kEasuFs = R"(#version 330
in vec2 fragTexCoord;
out vec4 finalColor;
uniform sampler2D texture0;
uniform vec2 inSize;   // source texture size in pixels
float L(vec3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }
vec3 T(vec2 p) { return texture(texture0, p / inSize).rgb; }
void setF(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE)
{
    float dc = lD - lC, cb = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX = lenX > 0.0 ? 1.0 / lenX : 0.0;
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = clamp(abs(dirX) * lenX, 0.0, 1.0);
    lenX *= lenX;
    len += lenX * w;
    float ec = lE - lC, ca = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY = lenY > 0.0 ? 1.0 / lenY : 0.0;
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) * lenY, 0.0, 1.0);
    lenY *= lenY;
    len += lenY * w;
}
void tap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 c)
{
    vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * (-dir.y) + off.y * dir.x) * len2;
    float d2 = min(v.x * v.x + v.y * v.y, clp);
    float wB = 0.4 * d2 - 1.0, wA = lob * d2 - 1.0;
    wB *= wB; wA *= wA;
    wB = 1.5625 * wB - 0.5625;
    float w = wB * wA;
    aC += c * w; aW += w;
}
void main()
{
    vec2 pp = fragTexCoord * inSize - 0.5;
    vec2 fp = floor(pp);
    pp -= fp;
    vec2 p0 = fp + 0.5;
    vec3 f = T(p0), g = T(p0 + vec2(1, 0)), j = T(p0 + vec2(0, 1)), k = T(p0 + vec2(1, 1));
    vec3 lo = min(min(f, g), min(j, k)), hi = max(max(f, g), max(j, k));
    if (max(hi.r - lo.r, max(hi.g - lo.g, hi.b - lo.b)) < 0.035)
    {
        // Nothing to find an edge in (most of the picture): plain interpolation, a third of the texture reads.
        finalColor = vec4(mix(mix(f, g, pp.x), mix(j, k, pp.x), pp.y), 1.0);
        return;
    }
    vec3 b = T(p0 + vec2(0, -1)), c = T(p0 + vec2(1, -1));
    vec3 e = T(p0 + vec2(-1, 0)), h = T(p0 + vec2(2, 0));
    vec3 i = T(p0 + vec2(-1, 1)), l = T(p0 + vec2(2, 1));
    vec3 n = T(p0 + vec2(0, 2)), o = T(p0 + vec2(1, 2));
    float bL = L(b), cL = L(c), eL = L(e), fL = L(f), gL = L(g), hL = L(h), iL = L(i), jL = L(j), kL = L(k), lL = L(l), nL = L(n), oL = L(o);
    vec2 dir = vec2(0.0);
    float len = 0.0;
    setF(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
    setF(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    setF(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
    setF(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
    vec2 dir2 = dir * dir;
    float dirR = dir2.x + dir2.y;
    bool zro = dirR < (1.0 / 32768.0);
    dirR = zro ? 1.0 : inversesqrt(dirR);
    dir.x = zro ? 1.0 : dir.x;
    dir *= vec2(dirR);
    len = len * 0.5;
    len *= len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;
    vec3 mn = min(min(f, g), min(j, k)), mx = max(max(f, g), max(j, k));
    vec3 aC = vec3(0.0);
    float aW = 0.0;
    tap(aC, aW, vec2(0, -1) - pp, dir, len2, lob, clp, b);
    tap(aC, aW, vec2(1, -1) - pp, dir, len2, lob, clp, c);
    tap(aC, aW, vec2(-1, 1) - pp, dir, len2, lob, clp, i);
    tap(aC, aW, vec2(0, 1) - pp, dir, len2, lob, clp, j);
    tap(aC, aW, vec2(0, 0) - pp, dir, len2, lob, clp, f);
    tap(aC, aW, vec2(-1, 0) - pp, dir, len2, lob, clp, e);
    tap(aC, aW, vec2(1, 1) - pp, dir, len2, lob, clp, k);
    tap(aC, aW, vec2(2, 1) - pp, dir, len2, lob, clp, l);
    tap(aC, aW, vec2(2, 0) - pp, dir, len2, lob, clp, h);
    tap(aC, aW, vec2(1, 0) - pp, dir, len2, lob, clp, g);
    tap(aC, aW, vec2(1, 2) - pp, dir, len2, lob, clp, o);
    tap(aC, aW, vec2(0, 2) - pp, dir, len2, lob, clp, n);
    finalColor = vec4(min(mx, max(mn, aC / aW)), 1.0);
}
)";

    static const char *kRcasFs = R"(#version 330
in vec2 fragTexCoord;
out vec4 finalColor;
uniform sampler2D texture0;
uniform float sharpness; // exp2(-stops)
void main()
{
    ivec2 sz = textureSize(texture0, 0);
    ivec2 ip = clamp(ivec2(fragTexCoord * vec2(sz)), ivec2(0), sz - 1);
    vec3 b = texelFetch(texture0, clamp(ip + ivec2(0, -1), ivec2(0), sz - 1), 0).rgb;
    vec3 d = texelFetch(texture0, clamp(ip + ivec2(-1, 0), ivec2(0), sz - 1), 0).rgb;
    vec3 e = texelFetch(texture0, ip, 0).rgb;
    vec3 f = texelFetch(texture0, clamp(ip + ivec2(1, 0), ivec2(0), sz - 1), 0).rgb;
    vec3 h = texelFetch(texture0, clamp(ip + ivec2(0, 1), ivec2(0), sz - 1), 0).rgb;
    vec3 mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
    vec3 hitMin = min(mn4, e) / max(4.0 * mx4, vec3(1e-5));
    vec3 hitMax = (vec3(1.0) - max(mx4, e)) / min(4.0 * min(mn4, e) - vec3(4.0), vec3(-1e-5));
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * sharpness;
    // AMD's FSR_RCAS_DENOISE: single points that stand out are not made to stand out more.
    const vec3 luma = vec3(0.5, 1.0, 0.5);
    float lb = dot(b, luma), ld = dot(d, luma), le = dot(e, luma), lf = dot(f, luma), lh = dot(h, luma);
    float range = max(max(max(lb, ld), max(lf, lh)), le) - min(min(min(lb, ld), min(lf, lh)), le);
    lobe *= 1.0 - 0.5 * clamp(abs(0.25 * (lb + ld + lf + lh) - le) / max(range, 1e-4), 0.0, 1.0);
    float rcpL = 1.0 / (4.0 * lobe + 1.0);
    finalColor = vec4(clamp((lobe * (b + d + h + f) + e) * rcpL, 0.0, 1.0), 1.0);
}
)";

    // Any size to any size, also smaller: a cubic filter as wide as an output pixel in each direction.
    static const char *kResampleFs = R"(#version 330
in vec2 fragTexCoord;
out vec4 finalColor;
uniform sampler2D texture0;
uniform vec2 inSize;
uniform vec2 outSize;
float cubic(float x) // Catmull-Rom, a little softer
{
    x = abs(x);
    const float B = 0.1, C = 0.45;
    if (x < 1.0)
        return ((12.0 - 9.0 * B - 6.0 * C) * x * x * x + (-18.0 + 12.0 * B + 6.0 * C) * x * x + (6.0 - 2.0 * B)) / 6.0;
    if (x < 2.0)
        return ((-B - 6.0 * C) * x * x * x + (6.0 * B + 30.0 * C) * x * x + (-12.0 * B - 48.0 * C) * x + (8.0 * B + 24.0 * C)) / 6.0;
    return 0.0;
}
void main()
{
    vec2 k = max(inSize / outSize, vec2(1.0)); // input pixels per output pixel
    vec2 p = fragTexCoord * inSize - 0.5;
    ivec2 a = ivec2(ceil(p - 2.0 * k)), b = min(ivec2(floor(p + 2.0 * k)), a + 15);
    ivec2 last = ivec2(inSize) - 1;
    vec3 sum = vec3(0.0), lo = vec3(1.0), hi = vec3(0.0);
    float w = 0.0;
    for (int y = a.y; y <= b.y; y++)
    {
        float wy = cubic((float(y) - p.y) / k.y);
        for (int x = a.x; x <= b.x; x++)
        {
            float v = wy * cubic((float(x) - p.x) / k.x);
            vec3 c = texelFetch(texture0, clamp(ivec2(x, y), ivec2(0), last), 0).rgb;
            sum += c * v;
            w += v;
            if (v > 0.12) { lo = min(lo, c); hi = max(hi, c); }
        }
    }
    finalColor = vec4(clamp(sum / w, lo, max(lo, hi)), 1.0);
}
)";

    // Hard pixels of one size at any scale: only the output pixel on a border between two of them is mixed.
    static const char *kSharpFs = R"(#version 330
in vec2 fragTexCoord;
out vec4 finalColor;
uniform sampler2D texture0;
uniform vec2 inSize;
uniform vec2 outSize;
void main()
{
    vec2 p = fragTexCoord * inSize, k = max(outSize / inSize, vec2(1.0));
    vec2 f = fract(p), m = clamp(f * k, 0.0, 0.5) + clamp((f - 1.0) * k + 0.5, 0.0, 0.5);
    finalColor = vec4(texture(texture0, (floor(p) + m) / inSize).rgb, 1.0);
}
)";

    struct Fsr
    {
        Shader easu{}, rcas{}, resample{}, hard{};
        int easuInSize = -1, rcasSharp = -1, reIn = -1, reOut = -1, haIn = -1, haOut = -1;
        RenderTexture2D rt{}, sharp{}; // after EASU, after RCAS
        int rtW = 0, rtH = 0;
        bool tried = false, ok = false;
    };
    static Fsr g_fsr;

    static bool fsrReady()
    {
        if (!g_fsr.tried)
        {
            g_fsr.tried = true;
            g_fsr.easu = ps2xLoadShader(kEasuFs);
            g_fsr.rcas = ps2xLoadShader(kRcasFs);
            g_fsr.resample = ps2xLoadShader(kResampleFs);
            g_fsr.hard = ps2xLoadShader(kSharpFs);
            g_fsr.ok = IsShaderValid(g_fsr.easu) && IsShaderValid(g_fsr.rcas) && IsShaderValid(g_fsr.resample) && IsShaderValid(g_fsr.hard);
            if (g_fsr.ok)
            {
                g_fsr.easuInSize = GetShaderLocation(g_fsr.easu, "inSize");
                g_fsr.rcasSharp = GetShaderLocation(g_fsr.rcas, "sharpness");
                g_fsr.reIn = GetShaderLocation(g_fsr.resample, "inSize");
                g_fsr.reOut = GetShaderLocation(g_fsr.resample, "outSize");
                g_fsr.haIn = GetShaderLocation(g_fsr.hard, "inSize");
                g_fsr.haOut = GetShaderLocation(g_fsr.hard, "outSize");
            }
            std::fprintf(stderr, "[settings] scaling shaders %s\n", g_fsr.ok ? "ready" : "failed (falling back to bilinear)");
        }
        return g_fsr.ok;
    }

    // ---------------------------------------------------------------- the menu
    enum Item
    {
        I_MODE,
        I_RES,
        I_INTERNAL,
        I_SSAA,
        I_FILTER,
        I_ASPECT,
        I_HUD, I_BUTTONS, I_TEX, I_BLUR,
        I_VSYNC,
        I_FGEN, I_FGKIND,
        I_FPS,
        I_APPLY,  // button row: Apply | Back
        I_BACK,
        I_COUNT
    };

    struct State
    {
        bool open = false;
        bool releaseGuard = false; // closed, waiting for every button to be let go before the game sees the pad
        int sel = 0;
        Settings pending;          // everything being chosen, applied with Apply
        std::vector<Mode> modes;
        double repeatAt = 0.0;
        int repeatDir = 0;         // -2 up, 2 down, -1 left, 1 right
        float anim = 0.0f;
        int page = 0;              // 0 display settings, 1 cheats, 2 mods
        int msel = 0;              // mods page: selected row (the mods, then Back)
        int csel = 0;              // cheats page: selected row (the cheats, Warp, then Back)
        int level = 0;             // level now (0: the row is hidden)
        int levelAdd = 1;          // cheats page: levels to add
        int levelGo = 0;           // level asked for, set by the next frame
        int warp = 0;              // cheats page: place shown on the Warp row
        int warpGo = -1;           // warp asked for, done when the game is running again
        double flashUntil = 0.0;
        std::string flash;
    };
    static State g_st;

    static int modeIndex(const std::vector<Mode> &m, int w, int h)
    {
        int best = 0;
        long bestD = -1;
        for (size_t i = 0; i < m.size(); ++i)
        {
            const long d = std::labs(long(m[i].w) - w) + std::labs(long(m[i].h) - h);
            if (bestD < 0 || d < bestD)
            {
                bestD = d;
                best = static_cast<int>(i);
            }
        }
        return best;
    }

    static int g_uiButton = -1; // tests: see uiScript()
    static bool anyPadDown(int button)
    {
        if (g_uiButton == button)
            return true;
        for (int p = 0; p < 4; ++p)
            if (IsGamepadAvailable(p) && IsGamepadButtonDown(p, button))
                return true;
        return false;
    }
    // Tests: a file "uireq" in the PS2X_LIVE_SNAP folder (up down left right cross circle square triangle select start
    // l1 r1) presses these buttons in this menu, one every 0.3 s.
    static void uiScript()
    {
        static const char *const dir = std::getenv("PS2X_LIVE_SNAP");
        static std::vector<int> queue;
        static double next = 0.0;
        g_uiButton = -1;
        if (!dir || GetTime() < next)
            return;
        next = GetTime() + 0.3;
        if (queue.empty())
        {
            const std::string req = std::string(dir) + "/uireq";
            FILE *f = std::fopen(req.c_str(), "r");
            if (!f)
                return;
            static const struct { const char *name; int button; } kNames[] = {
                {"up", GAMEPAD_BUTTON_LEFT_FACE_UP}, {"down", GAMEPAD_BUTTON_LEFT_FACE_DOWN}, {"left", GAMEPAD_BUTTON_LEFT_FACE_LEFT},
                {"right", GAMEPAD_BUTTON_LEFT_FACE_RIGHT}, {"cross", GAMEPAD_BUTTON_RIGHT_FACE_DOWN}, {"circle", GAMEPAD_BUTTON_RIGHT_FACE_RIGHT},
                {"square", GAMEPAD_BUTTON_RIGHT_FACE_LEFT}, {"triangle", GAMEPAD_BUTTON_RIGHT_FACE_UP}, {"select", GAMEPAD_BUTTON_MIDDLE_LEFT},
                {"start", GAMEPAD_BUTTON_MIDDLE_RIGHT}, {"l1", GAMEPAD_BUTTON_LEFT_TRIGGER_1}, {"r1", GAMEPAD_BUTTON_RIGHT_TRIGGER_1}};
            char word[16];
            while (std::fscanf(f, "%15s", word) == 1)
                for (const auto &n : kNames)
                    if (!std::strcmp(word, n.name))
                        queue.push_back(n.button);
            std::fclose(f);
            std::remove(req.c_str());
        }
        if (!queue.empty())
        {
            g_uiButton = queue.front();
            queue.erase(queue.begin());
        }
    }
    static bool anyPadPressed(int button)
    {
        if (g_uiButton == button)
            return true;
        for (int p = 0; p < 4; ++p)
            if (IsGamepadAvailable(p) && IsGamepadButtonPressed(p, button))
                return true;
        return false;
    }
    static float padAxis(int axis)
    {
        float best = 0.0f;
        for (int p = 0; p < 4; ++p)
            if (IsGamepadAvailable(p))
            {
                const float v = GetGamepadAxisMovement(p, axis);
                if (std::fabs(v) > std::fabs(best))
                    best = v;
            }
        return best;
    }

    static bool anythingHeld()
    {
        static const int kPadButtons[] = {GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, GAMEPAD_BUTTON_RIGHT_FACE_LEFT,
                                          GAMEPAD_BUTTON_RIGHT_FACE_UP, GAMEPAD_BUTTON_MIDDLE_LEFT, GAMEPAD_BUTTON_MIDDLE_RIGHT,
                                          GAMEPAD_BUTTON_LEFT_FACE_UP, GAMEPAD_BUTTON_LEFT_FACE_DOWN, GAMEPAD_BUTTON_LEFT_FACE_LEFT,
                                          GAMEPAD_BUTTON_LEFT_FACE_RIGHT};
        for (int b : kPadButtons)
            if (anyPadDown(b))
                return true;
        static const int kKeys[] = {KEY_ENTER, KEY_SPACE, KEY_X, KEY_C, KEY_V, KEY_ESCAPE, KEY_BACKSPACE, KEY_TAB, KEY_F2,
                                    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT};
        for (int k : kKeys)
            if (IsKeyDown(k))
                return true;
        return false;
    }

    // What a requested internal resolution comes to: 3 and 4 from the 16 samples themselves, 5 and 6 from them over several
    // frames; graphics chips with fewer samples gather 3 and 4 that way from 1024x896 (gs_pgs_bridge.cpp).
    static int realInternal(int requested, int ssaa)
    {
        return requested >= 3 && ssaa == 16 ? std::min(requested, 6) : requested >= 3 && ssaa == 4 ? std::min(requested, 4) : requested >= 2 && ssaa >= 2 ? 2 : 1;
    }

    static const char *ssaaName(int n)
    {
        switch (n)
        {
        case 0: return "Auto";
        case 2: return "2x SSAA";
        case 4: return "4x SSAA";
        case 8: return "8x SSAA";
        case 16: return "16x SSAA";
        default: return "Off";
        }
    }

    static void setFlash(const std::string &t)
    {
        g_st.flash = t;
        g_st.flashUntil = GetTime() + 3.0;
    }

    static bool sameSettings(const Settings &a, const Settings &b)
    {
        return a.winMode == b.winMode && a.resW == b.resW && a.resH == b.resH && a.internalRes == b.internalRes &&
               a.ssaa == b.ssaa && a.aspect == b.aspect && a.hud == b.hud && a.buttons == b.buttons && a.newTex == b.newTex && a.blur == b.blur && a.filter == b.filter && a.vsync == b.vsync && a.frameGen == b.frameGen && a.amdFrames == b.amdFrames && a.fsrScale == b.fsrScale && a.fps == b.fps;
    }

    static void openMenu()
    {
        g_st.open = true;
        g_st.releaseGuard = false;
        g_st.sel = 0;
        g_st.csel = 0;
        g_st.msel = 0;
        g_st.page = 0;
        g_st.pending = g_set;
        g_st.modes = availableModes(g_st.pending.winMode);
        g_st.anim = 0.0f;
        g_st.flashUntil = 0.0;
        g_ps2xOverlayOpen.store(true);
        SetExitKey(KEY_NULL); // Escape goes back instead of closing the game
    }

    static void closeMenu()
    {
        g_st.open = false;
        g_st.releaseGuard = true; // g_ps2xOverlayOpen stays set until nothing is held
        SetExitKey(KEY_ESCAPE);
    }

    static void passOn() // the settings other parts of the runtime read
    {
        g_ps2xPgsSuperSampling.store(g_set.ssaa);
        passFrames();
        g_ps2xPgsInternal.store(g_set.internalRes);
        g_ps2xPgsHiResScanout.store(realInternal(g_set.internalRes, g_set.ssaa) >= 2);
        g_ps2xPgsQuadScanout.store(realInternal(g_set.internalRes, g_set.ssaa) >= 3 && g_set.ssaa == 16);
        g_ps2xPgsNewTextures.store(g_set.newTex);
        g_ps2xGameBlur.store(g_set.blur);
        g_ps2xMods.store(g_set.mods);
    }

    // Applies every pending setting and saves the file.
    static void applyAll()
    {
        const Settings old = g_set;
        Settings &p = g_st.pending;
        g_set = p;
        if (old.winMode != p.winMode || old.resW != p.resW || old.resH != p.resH)
            applyWindow(g_set);
        if (old.vsync != p.vsync)
            applyVsync(g_set.vsync);
        passOn();
        save();
        g_st.modes = availableModes(g_st.pending.winMode);
        const bool ssaaLive = g_ps2xPgsDynamicSuperSampling.load();
        if (!ssaaLive && (((old.ssaa != p.ssaa || old.internalRes != p.internalRes) && p.ssaa != 1) || (p.filter >= 3 && fsrLevel(p.fsrScale) >= 2)))
            setFlash("Saved. Anti-aliasing and 2x start after restarting the game");
        else
            setFlash("Settings applied");
        std::fprintf(stderr, "[settings] applied: mode %d %dx%d internal %d ssaa %d filter %d aspect %d vsync %d fps %d\n", g_set.winMode,
                     g_set.resW, g_set.resH, g_set.internalRes, g_set.ssaa, g_set.filter, g_set.aspect, g_set.vsync ? 1 : 0, g_set.fps ? 1 : 0);
    }

    static void changeValue(int item, int dir)
    {
        Settings &p = g_st.pending;
        const int maxSS = std::max(1, g_ps2xPgsMaxSuperSampling.load());
        switch (item)
        {
        case I_MODE:
            p.winMode = (p.winMode + dir + 3) % 3;
            g_st.modes = availableModes(p.winMode);
            break;
        case I_RES:
            if (!g_st.modes.empty())
            {
                int i = modeIndex(g_st.modes, p.resW, p.resH);
                i = std::max(0, std::min(static_cast<int>(g_st.modes.size()) - 1, i + dir));
                p.resW = g_st.modes[i].w;
                p.resH = g_st.modes[i].h;
            }
            break;
        case I_INTERNAL:
            if (p.filter >= 3)
            {
                p.fsrScale = std::max(0, std::min(maxSS >= 16 ? 3 : 2, p.fsrScale + dir));
                break;
            }
            if (p.ssaa == 0) // automatic: chosen while playing
                break;
            p.internalRes = std::max(1, std::min(maxSS >= 16 ? 6 : maxSS >= 4 ? 4 : 2, p.internalRes + (dir > 0 ? 1 : -1)));
            if (p.internalRes >= 3)
                p.ssaa = maxSS >= 16 ? 16 : 4;
            // The picture of twice the size is made from the samples of anti-aliasing.
            if (p.internalRes >= 2 && p.ssaa < 2 && maxSS >= 2)
                p.ssaa = 2;
            break;
        case I_SSAA:
        {
            if (p.filter >= 3) // done by FSR
                break;
            static const int kRates[] = {0, 1, 2, 4, 8, 16};
            int i = 0;
            while (i < 5 && kRates[i] != p.ssaa)
                ++i;
            i = std::max(0, std::min(5, i + dir));
            while (i > 0 && kRates[i] > maxSS)
                --i;
            p.ssaa = kRates[i];
            if (p.ssaa == 1)
                p.internalRes = 1;
            else if (p.ssaa != 16 && !(p.ssaa == 4 && maxSS < 16))
                p.internalRes = std::min(p.internalRes, 2);
            break;
        }
        case I_FILTER:
            p.filter = (p.filter + dir + kFilters) % kFilters;
            break;
        case I_ASPECT:
        {
            // 4:3, 16:9 and 16:10 wide (when the game has it), 16:9 stretched, fill
            static const int kOrder[5] = {0, 3, 4, 1, 2};
            int i = 0;
            while (i < 4 && kOrder[i] != p.aspect)
                ++i;
            do
                i = (i + dir + 5) % 5;
            while (kOrder[i] >= 3 && !g_ps2xWideFn.load());
            p.aspect = kOrder[i];
            break;
        }
        case I_HUD:
            p.hud = std::max(50, std::min(150, p.hud + dir * 10));
            break;
        case I_BUTTONS:
            p.buttons = (p.buttons + dir + 4) % 4;
            break;
        case I_TEX:
            if (!g_ps2xPgsTexturePack.empty())
                p.newTex = !p.newTex;
            break;
        case I_BLUR:
            p.blur = !p.blur;
            break;
        case I_VSYNC:
            p.vsync = !p.vsync;
            break;
        case I_FGEN:
            p.frameGen = (p.frameGen + dir + 4) % 4;
            break;
        case I_FGKIND:
            if (p.frameGen != 0)
                p.amdFrames = !p.amdFrames;
            break;
        case I_FPS:
            p.fps = !p.fps;
            break;
        default:
            break;
        }
    }

    static void activate(int item)
    {
        if (item == I_APPLY)
            applyAll();
        else if (item == I_BACK)
            closeMenu();
        else
            changeValue(item, 1);
    }

    static void cheatsInput(int dir, bool fire);
    static void modsInput(int dir, bool fire);
    static void input()
    {
        const double now = GetTime();
        // L1 / R1 (Q / E): switch between the Display, Cheats and Mods pages.
        if (IsKeyPressed(KEY_Q) || IsKeyPressed(KEY_E) || anyPadPressed(GAMEPAD_BUTTON_LEFT_TRIGGER_1) ||
            anyPadPressed(GAMEPAD_BUTTON_RIGHT_TRIGGER_1))
        {
            const bool left = IsKeyPressed(KEY_Q) || anyPadPressed(GAMEPAD_BUTTON_LEFT_TRIGGER_1);
            g_st.page = (g_st.page + (left ? 2 : 1)) % 3;
            g_st.anim = std::min(g_st.anim, 0.85f);
            return;
        }
        const float ly = padAxis(GAMEPAD_AXIS_LEFT_Y), lx = padAxis(GAMEPAD_AXIS_LEFT_X);
        int dir = 0;
        if (IsKeyDown(KEY_UP) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_UP) || ly < -0.6f)
            dir = -2;
        else if (IsKeyDown(KEY_DOWN) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_DOWN) || ly > 0.6f)
            dir = 2;
        else if (IsKeyDown(KEY_LEFT) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_LEFT) || lx < -0.6f)
            dir = -1;
        else if (IsKeyDown(KEY_RIGHT) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) || lx > 0.6f)
            dir = 1;
        bool fire = false;
        if (dir == 0)
            g_st.repeatDir = 0;
        else if (dir != g_st.repeatDir)
        {
            g_st.repeatDir = dir;
            g_st.repeatAt = now + 0.35;
            fire = true;
        }
        else if (now >= g_st.repeatAt)
        {
            g_st.repeatAt = now + 0.08;
            fire = true;
        }
        if (g_st.page == 1)
        {
            cheatsInput(dir, fire);
            return;
        }
        if (g_st.page == 2)
        {
            modsInput(dir, fire);
            return;
        }
        if (fire)
        {
            const bool onButtons = (g_st.sel == I_APPLY || g_st.sel == I_BACK);
            if (dir == -2)
                g_st.sel = onButtons ? I_FPS : (g_st.sel + I_APPLY - 1) % I_APPLY;
            else if (dir == 2)
                g_st.sel = onButtons ? I_MODE : (g_st.sel == I_FPS ? I_APPLY : g_st.sel + 1);
            else if (onButtons)
                g_st.sel = (g_st.sel == I_APPLY) ? I_BACK : I_APPLY; // left/right moves between the two buttons
            else
                changeValue(g_st.sel, dir);
            if (g_st.sel == I_RES && g_st.pending.winMode == 2 && (dir == -2 || dir == 2))
                g_st.sel += (dir > 0) ? 1 : -1;
        }
        // Cross / Enter: OK. Triangle / Start / V: Apply from anywhere. Circle / Escape / Backspace / SELECT: back.
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_X) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
            activate(g_st.sel);
        else if (IsKeyPressed(KEY_V) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_UP) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_RIGHT))
            applyAll();
        else if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) || IsKeyPressed(KEY_C) || IsKeyPressed(KEY_TAB) ||
                 IsKeyPressed(KEY_F2) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_LEFT))
            closeMenu();
    }

#include "ps2x_overlay_style.inl"
#include "ps2x_translations.inl"

    // One line of the settings: its name and value. s: in force now, p: chosen.
    struct Line
    {
        const char *label = "", *value = nullptr;
        bool enabled = true, changed = false;
    };
    static Line settingLine(int i, const Settings &s, const Settings &p)
    {
        Line line;
        const char *&label = line.label, *&value = line.value;
        bool &enabled = line.enabled, &changed = line.changed;
        const int realP = realInternal(p.internalRes, p.ssaa);
        static char buf[96];
        switch (i)
        {
        case I_MODE:
            label = "Display mode";
            value = p.winMode == 1 ? "Fullscreen" : p.winMode == 2 ? "Borderless" : "Windowed";
            changed = p.winMode != s.winMode;
            break;
        case I_RES:
            label = "Resolution";
            if (p.winMode == 2) { value = "Desktop"; enabled = false; }
            else { std::snprintf(buf, sizeof(buf), "%d x %d", p.resW, p.resH); value = buf; }
            changed = p.resW != s.resW || p.resH != s.resH;
            break;
        case I_INTERNAL:
        {
            label = "Internal resolution";
            static char ib[64];
            if (p.filter >= 3)
                {
                static const char *const kLevels[4] = {"Auto", "Performance", "Quality", "Best"};
                if (p.fsrScale == 0) std::snprintf(ib, sizeof(ib), "Auto  (%s)", kLevels[fsrLevel(0)]);
                else std::snprintf(ib, sizeof(ib), "%s  (%s)", kLevels[p.fsrScale], p.fsrScale == 1 ? "512 x 448" : "1024 x 896");
            }
            else if (p.ssaa == 0)
            {
                std::snprintf(ib, sizeof(ib), "Auto  (up to %s)", g_ps2xPgsStrong.load() ? "2048 x 1792" : "1024 x 896");
                enabled = false;
            }
            else
                std::snprintf(ib, sizeof(ib), "%dx  (%d x %d)", realP, 512 * realP, 448 * realP);
            value = ib;
            changed = p.internalRes != s.internalRes || p.fsrScale != s.fsrScale;
            break;
        }
        case I_SSAA:
            label = "Anti-aliasing";
            if (p.filter >= 3) { value = p.filter == 3 ? "FSR 2" : p.filter == 4 ? "FSR 3" : "FSR 4"; enabled = false; }
            else value = ssaaName(p.ssaa);
            changed = p.ssaa != s.ssaa;
            break;
        case I_FILTER: label = "Upscaling"; value = p.filter == 0 ? "Sharp pixels" : p.filter == 1 ? "Smooth" : p.filter == 2 ? "FSR 1" : p.filter == 3 ? "FSR 2" : p.filter == 4 ? "FSR 3" : "FSR 4"; changed = p.filter != s.filter; break;
        case I_ASPECT: label = "Aspect ratio"; value = p.aspect == 1 ? "16:9 Stretched" : p.aspect == 2 ? "Fill window" : p.aspect == 3 ? "16:9 Wide" : p.aspect == 4 ? "16:10 Wide" : "4:3 Original"; changed = p.aspect != s.aspect; break;
        case I_HUD:
            label = "HUD size";
            if (!g_ps2xWideFn.load()) { value = "Original"; enabled = false; }
            else { std::snprintf(buf, sizeof(buf), "%d%%", p.hud); value = buf; }
            changed = p.hud != s.hud;
            break;
        case I_BUTTONS:
        {
            static const char *const kStyle[3] = {"PlayStation", "Xbox", "Nintendo"};
            label = "Button icons";
            if (p.buttons == 0) { std::snprintf(buf, sizeof(buf), "Auto  (%s)", kStyle[connectedStyle()]); value = buf; }
            else value = kStyle[p.buttons - 1];
            changed = p.buttons != s.buttons;
            break;
        }
        case I_TEX:
            label = "HD textures";
            if (g_ps2xPgsTexturePack.empty()) { value = "Not installed"; enabled = false; }
            else value = p.newTex ? "On" : "Off";
            changed = p.newTex != s.newTex;
            break;
        case I_BLUR: label = "Background blur"; value = p.blur ? "Original" : "Off"; changed = p.blur != s.blur; break;
        case I_VSYNC: label = "V-Sync"; value = p.vsync ? "On" : "Off"; changed = p.vsync != s.vsync; break;
        case I_FGEN: label = "Frame generation"; value = p.frameGen == 1 ? "60 to 120 fps" : p.frameGen == 2 ? "When too slow" : p.frameGen == 3 ? "30 to 60 fps" : "Off"; changed = p.frameGen != s.frameGen; break;
        case I_FGKIND:
            label = "Frame generator";
            if (p.frameGen == 0) { value = "Off"; enabled = false; }
            else value = p.amdFrames ? "AMD FSR 3" : "Built-in";
            changed = p.amdFrames != s.amdFrames;
            break;
        case I_FPS: label = "FPS counter"; value = p.fps ? "On" : "Off"; changed = p.fps != s.fps; break;
        }
        return line;
    }

    static const char *settingHint(int item, const Settings &p)
    {
        const char *hint = "";
        switch (item)
        {
        case I_MODE: hint = "Window, fullscreen or borderless"; break;
        case I_RES: hint = p.winMode == 1 ? "Screen mode used in fullscreen" : "Window size"; break;
        case I_INTERNAL: hint = p.filter >= 3 ? (fsrLevel(p.fsrScale) == 1 ? "Drawn at 512 x 448, FSR makes the rest: fast, less fine" : p.fsrScale == 3 ? "Drawn at 1024 x 896 with 16 samples for each point" : "Drawn at 1024 x 896, FSR makes the rest") : p.ssaa == 0 ? "The highest that keeps 60 fps" : p.internalRes >= 5 ? "Made from several frames: more than most screens can show" : p.internalRes >= 3 ? "Many times the width and height: very sharp" : p.internalRes == 2 ? "Twice the width and height" : "The PS2's own resolution"; break;
        case I_SSAA: hint = p.filter >= 3 ? "FSR smooths the edges itself" : p.ssaa == 0 ? "The best that keeps 60 fps in each place" : p.ssaa > 1 ? "Smoother edges; each step costs GPU time" : "No anti-aliasing (fastest)"; break;
        case I_FILTER: hint = p.filter == 5 ? (g_ps2xPgsNoFsr4.load() ? "Your graphics card cannot do FSR 4: FSR 3 is used" : "AMD FSR 4: the best picture; Radeon RX 6000 and newer") : p.filter == 4 ? "AMD FSR 3.1: many small pictures make a sharp one; for slower devices" : p.filter == 3 ? "AMD FSR 2.3: lighter than FSR 3" : p.filter == 2 ? "AMD FSR 1.0: edge-aware upscale + sharpening" : p.filter == 1 ? "Bilinear blending" : "Crisp pixels, no blending"; break;
        case I_ASPECT: hint = p.aspect == 4 ? "For 16:10 screens like MacBooks: more at the sides, nothing stretched" : p.aspect == 3 ? "The camera shows more at the sides, nothing is stretched" : p.aspect == 1 ? "The 4:3 picture pulled wide" : p.aspect == 2 ? "The picture stretched to the window" : "4:3 is how the game was made"; break;
        case I_HUD: hint = "Health dials and radar"; break;
        case I_BUTTONS: hint = p.buttons == 0 ? "Those of the controller you use" : "Shown in the game's texts and menus"; break;
        case I_TEX: hint = g_ps2xPgsTexturePack.empty() ? "The texture pack is not there" : p.newTex ? "Repainted in four times the size" : "The PS2's own textures"; break;
        case I_BLUR: hint = "Off: no ghost images"; break;
        case I_VSYNC: hint = "On avoids tearing"; break;
        case I_FGEN: hint = p.frameGen == 0 ? "Only the pictures the game draws" : p.frameGen >= 2 ? "Half the work for the graphics chip" : ps2xfg::screenFast() ? "Smoother; controls half a frame later" : ps2xfg::possible() ? "This screen is too slow to show them all" : "No effect on this 60 Hz screen"; break;
        case I_FGKIND: hint = p.frameGen == 0 ? "Frame generation is off" : p.amdFrames ? "Knows how everything in the game moves" : "Compares the finished pictures"; break;
        case I_FPS: hint = "Frame rates: game, generated, display"; break;
        default: break;
        }
        return hint;
    }

    static void drawMenu()
    {
        const Page pg = pageBegin("Settings", I_APPLY);
        const float u = pg.u;
        const Settings &s = g_set;
        const Settings &p = g_st.pending;
        for (int i = 0; i < I_APPLY; ++i)
        {
            const Line l = settingLine(i, s, p);
            pageRow(pg, i, l.label, l.value, i == g_st.sel, l.enabled, l.changed);
        }

        const bool dirty = !sameSettings(p, s);
        const float by = pageRowY(pg, I_APPLY) + u * 0.35f;
        button(Rectangle{pg.panel.x + pg.panel.width * 0.5f - u * 7.6f, by - u * 0.85f, u * 7.0f, u * 1.7f}, dirty ? "Apply *" : "Apply", g_st.sel == I_APPLY);
        button(Rectangle{pg.panel.x + pg.panel.width * 0.5f + u * 0.6f, by - u * 0.85f, u * 7.0f, u * 1.7f}, "Back", g_st.sel == I_BACK);
        const char *hint = settingHint(g_st.sel, p);
        switch (g_st.sel)
        {
        case I_APPLY: hint = dirty ? "Apply and save the changes" : "Nothing to apply"; break;
        case I_BACK: hint = dirty ? "Leave without applying the changes" : "Back to the game"; break;
        default: break;
        }
        if (GetTime() < g_st.flashUntil)
            hint = g_st.flash.c_str();
        pageEnd(pg, hint);
    }

    struct CheatWrite { uint32_t addr; uint32_t value; int size; };
    static std::string g_cheatPath;
    static std::vector<CheatWrite> g_cheats;

    static int cheatCount()
    {
        return g_ps2xCheats.load() ? std::min(32, g_ps2xCheatCount.load()) : 0;
    }

    static void toggleCheat(int i)
    {
        const Ps2xCheat *list = g_ps2xCheats.load();
        g_set.cheats ^= (1u << i);
        g_st.pending.cheats = g_set.cheats;
        save();
        setFlash(std::string(list[i].name) + ((g_set.cheats >> i) & 1u ? ": on" : ": off"));
        std::fprintf(stderr, "[cheats] %s %s\n", list[i].name, (g_set.cheats >> i) & 1u ? "on" : "off");
    }

    static int warpCount()
    {
        return (g_ps2xWarps.load() && g_ps2xWarpFn.load()) ? g_ps2xWarpCount.load() : 0;
    }

    static int levelRows() { return g_st.level > 0 ? 1 : 0; }

    static void cheatsInput(int dir, bool fire)
    {
        const int n = cheatCount(), nw = warpCount();
        const int nl = levelRows(), levelRow = nl > 0 ? n : -1;
        const int warpRow = nw > 0 ? n + nl : -1, backRow = n + nl + (nw > 0 ? 1 : 0);
        const int rows = backRow + 1; // cheats, Level, Warp, Back
        const int room = 30 - g_st.level;
        if (fire)
        {
            if (dir == -2)
                g_st.csel = (g_st.csel + rows - 1) % rows;
            else if (dir == 2)
                g_st.csel = (g_st.csel + 1) % rows;
            else if ((dir == -1 || dir == 1) && g_st.csel < n)
                toggleCheat(g_st.csel);
            else if ((dir == -1 || dir == 1) && g_st.csel == warpRow)
                g_st.warp = (g_st.warp + nw + dir) % nw;
            else if ((dir == -1 || dir == 1) && g_st.csel == levelRow && room > 0)
                g_st.levelAdd = (std::min(g_st.levelAdd, room) - 1 + room + dir) % room + 1;
        }
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_X) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
        {
            if (g_st.csel < n)
                toggleCheat(g_st.csel);
            else if (g_st.csel == levelRow)
            {
                if (room > 0)
                    g_st.levelGo = g_st.level + std::min(g_st.levelAdd, room);
                else
                    setFlash("Already at the top level");
            }
            else if (g_st.csel == warpRow)
            {
                g_st.warpGo = g_st.warp;
                setFlash("Close the pause menu to go");
                std::fprintf(stderr, "[warp] asked for %s\n", g_ps2xWarps.load()[g_st.warp].name);
            }
            else
                closeMenu();
        }
        else if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) || IsKeyPressed(KEY_C) || IsKeyPressed(KEY_TAB) ||
                 IsKeyPressed(KEY_F2) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_LEFT))
            closeMenu();
    }

    static void drawCheats()
    {
        const Ps2xCheat *list = g_ps2xCheats.load();
        const int n = cheatCount();
        const int nl = levelRows(), nw = warpCount(), warpRow = nw > 0 ? n + nl : -1, backRow = n + nl + (nw > 0 ? 1 : 0);
        const int shown = std::max(1, n) + nl + (nw > 0 ? 1 : 0) + (g_cheats.empty() ? 0 : 1);
        const Page pg = pageBegin("Cheats", shown);
        const float u = pg.u;
        int row = 0;
        if (n == 0)
            gameText("No cheats for this game yet", Vector2{pg.panel.x + pg.panel.width * 0.5f, pageRowY(pg, row++)}, u, 0.5f, kGrey);
        for (int i = 0; i < n; ++i)
        {
            const bool on = ((g_set.cheats >> i) & 1u) != 0u;
            pageRow(pg, row++, list[i].name, on ? "On" : "Off", i == g_st.csel, true, false, on ? 1 : 0);
        }
        if (nl > 0)
        {
            const int room = 30 - g_st.level, add = std::min(g_st.levelAdd, room);
            char v[48];
            if (room > 0)
                std::snprintf(v, sizeof(v), "+%d  (Lv. %d to %d)", add, g_st.level, g_st.level + add);
            else
                std::snprintf(v, sizeof(v), "Lv. 30 (top)");
            pageRow(pg, row++, "Level up", v, g_st.csel == n, room > 0, false);
        }
        if (nw > 0)
            pageRow(pg, row++, "Warp to", g_ps2xWarps.load()[std::min(g_st.warp, nw - 1)].name, g_st.csel == warpRow, true, false);
        if (!g_cheats.empty())
        {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Custom codes (ps2x_cheats.pnach): %zu", g_cheats.size());
            gameText(buf, Vector2{pg.panel.x + pg.panel.width * 0.5f, pageRowY(pg, row++)}, u * 0.85f, 0.5f, kGrey);
        }
        button(Rectangle{pg.panel.x + pg.panel.width * 0.5f - u * 3.5f, pageRowY(pg, row) + u * 0.35f - u * 0.85f, u * 7.0f, u * 1.7f}, "Back",
               g_st.csel == backRow);
        const char *hint = g_st.csel < n                      ? list[g_st.csel].hint
                           : (nl > 0 && g_st.csel == n)       ? "Left / Right: how many levels, Cross: give them"
                           : g_st.csel < backRow              ? "Left / Right: choose, Cross: go there"
                                                              : "Back to the game";
        if (GetTime() < g_st.flashUntil)
            hint = g_st.flash.c_str();
        pageEnd(pg, hint);
    }

    // ---- mods: on and off at once, like the cheats
    static int modCount() { return g_ps2xModList.load() ? std::min(31, g_ps2xModCount.load()) : 0; }
    static void toggleMod(int i)
    {
        g_set.mods ^= 1u << i;
        g_st.pending.mods = g_set.mods;
        g_ps2xMods.store(g_set.mods);
        save();
        std::fprintf(stderr, "[mods] %s %s\n", g_ps2xModList.load()[i].name, ((g_set.mods >> i) & 1u) ? "on" : "off");
    }

    static void modsInput(int dir, bool fire)
    {
        const int n = modCount();
        if (fire && (dir == 2 || dir == -2))
            g_st.msel = (g_st.msel + dir / 2 + n + 1) % (n + 1);
        else if (fire && g_st.msel < n)
            toggleMod(g_st.msel);
        const bool ok = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_X) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        if (ok && g_st.msel < n)
            toggleMod(g_st.msel);
        else if (ok || IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) || IsKeyPressed(KEY_C) || IsKeyPressed(KEY_TAB) || IsKeyPressed(KEY_F2) ||
                 anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_LEFT))
            closeMenu();
    }

    // The lines of the page, in the game and in the launcher.
    static void modRows(const Page &pg, int sel)
    {
        const Ps2xMod *list = g_ps2xModList.load();
        const int n = modCount();
        const float mid = pg.panel.x + pg.panel.width * 0.5f;
        if (n == 0)
            gameText("No mods for this game yet", Vector2{mid, pageRowY(pg, 0)}, pg.u, 0.5f, kGrey);
        for (int i = 0; i < n; ++i)
        {
            const bool on = ((g_set.mods >> i) & 1u) != 0u;
            pageRow(pg, i, list[i].name, on ? "On" : "Off", i == sel, true, false, on ? 1 : 0);
        }
        if (const char *credit = g_ps2xModCredit.load())
            gameText(credit, Vector2{mid, pageRowY(pg, std::max(1, n)) + pg.u * 0.25f}, pg.u * 0.85f, 0.5f, faded(Color{205, 212, 226, 255}, pg.a));
    }

    static void drawMods()
    {
        const int n = modCount(), rows = std::max(1, n) + 1;
        const Page pg = pageBegin("Mods", rows);
        modRows(pg, g_st.msel);
        button(Rectangle{pg.panel.x + pg.panel.width * 0.5f - pg.u * 3.5f, pageRowY(pg, rows) + pg.u * 0.35f - pg.u * 0.85f, pg.u * 7.0f, pg.u * 1.7f}, "Back", g_st.msel == n);
        pageEnd(pg, g_st.msel < n ? g_ps2xModList.load()[g_st.msel].hint : "Back to the game");
    }

    static void drawPrompt()
    {
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        const float u = std::max(8.0f, std::min(H / 30.0f, W / 40.0f));
        ensureFonts(static_cast<int>(u * 1.1f));
        loadSkin();
        const bool sign = g_signs.id != 0 && g_ps2xButtonStyle.load(std::memory_order_relaxed) != 0;
        // Narrow and two lines high, so that it stays beside the game's own help bar: the button above, what it does below.
        const char *t = "Settings";
        const float fs = u * 0.72f, ks = u * 0.54f;
        const float tw = textSize(t, fs).x, kw = textSize("SELECT", ks).x + u * 0.6f;
        const float bw = std::max(kw, tw) + u * 0.95f, bh = u * 2.15f;
        const Rectangle r{W - bw - u * 0.35f, H - bh - u * 0.45f, bw, bh};
        pill(r, u, kTanL, kTanR, 1.0f, u * 0.55f);
        if (sign)
            buttonIcon(Vector2{r.x + bw * 0.5f, r.y + u * 0.72f}, u * 0.46f, Btn::Select);
        else
            keyTag("SELECT", Rectangle{r.x + (bw - kw) * 0.5f, r.y + u * 0.3f, kw, u * 0.76f}, ks);
        gameText(t, Vector2{r.x + bw * 0.5f, r.y + bh - u * 0.65f}, fs, 0.5f, kInk);
    }

    static void drawFps(uint64_t vsyncTick)
    {
        static double t0 = GetTime();
        static uint64_t v0 = vsyncTick;
        static float gameFps = 0.0f, shownFps = 0.0f, madeFps = 0.0f;
        static uint64_t shown = 0u, made0 = 0u; // this runs once for every picture put on the screen
        ++shown;
        const double now = GetTime();
        if (now - t0 >= 0.5)
        {
            shownFps = static_cast<float>(shown / (now - t0));
            madeFps = static_cast<float>((g_generatedFrames - made0) / (now - t0));
            shown = 0u;
            made0 = g_generatedFrames;
            gameFps = static_cast<float>((vsyncTick - v0) / (now - t0));
            t0 = now;
            v0 = vsyncTick;
        }
        const float H = static_cast<float>(GetScreenHeight());
        const float u = std::max(8.0f, H / 30.0f);
        ensureFonts(static_cast<int>(u * 1.1f));
        loadSkin();
        char buf[96];
        if (g_set.frameGen == 1 || g_ps2xPgsHalfNow.load(std::memory_order_relaxed))
            std::snprintf(buf, sizeof(buf), "Game %.0f   Generated %.0f   Display %.0f", gameFps, madeFps, shownFps);
        else
            std::snprintf(buf, sizeof(buf), "Game %.0f   Display %.0f", gameFps, shownFps);
        const float fs = u * 0.75f;
        const Vector2 m = MeasureTextEx(menuFont(), buf, fs, 1.0f);
        DrawRectangleRounded(Rectangle{u * 0.5f, u * 0.5f, m.x + u, m.y + u * 0.4f}, 0.4f, 8, Color{0, 0, 0, 150});
        gameText(buf, Vector2{u, u * 0.7f + fs * 0.5f}, fs, 0.0f, gameFps >= 58.0f ? Color{150, 235, 140, 255} : Color{255, 190, 90, 255});
    }

    // ---------------------------------------------------------------- per-frame entry points (host thread)
    // ---- Cheats: a PCSX2-style .pnach (PS2X_CHEATS, default ps2x_cheats.pnach next to the runner). Every
    // "patch=1,EE,ADDR,extended|word|short|byte,VALUE" line is written to guest RAM each frame, like PCSX2 does.
    // A section whose header starts with "[-" is off. The file is re-read when it changes.
    static void cheatsReload()
    {
        static long long lastStamp = -1;
        static double lastCheck = -10.0;
        const double now = GetTime();
        if (now - lastCheck < 1.0 || g_cheatPath.empty())
            return;
        lastCheck = now;
        const long long stamp = FileExists(g_cheatPath.c_str()) ? GetFileModTime(g_cheatPath.c_str()) : 0;
        if (stamp == lastStamp)
            return;
        lastStamp = stamp;
        g_cheats.clear();
        std::ifstream in(g_cheatPath);
        std::string line;
        bool on = true;
        while (std::getline(in, line))
        {
            line = trim(line);
            if (line.empty() || line[0] == '/' || line[0] == ';' || line[0] == '#')
                continue;
            if (line[0] == '[')
            {
                on = line.size() < 2 || line[1] != '-';
                continue;
            }
            if (!on || line.rfind("patch", 0) != 0)
                continue;
            const size_t eq = line.find('=');
            std::vector<std::string> f;
            std::stringstream ss(line.substr(eq + 1));
            std::string tok;
            while (std::getline(ss, tok, ','))
                f.push_back(trim(tok));
            if (f.size() < 5 || f[1] != "EE")
                continue;
            uint32_t addr = static_cast<uint32_t>(std::strtoul(f[2].c_str(), nullptr, 16));
            const uint32_t value = static_cast<uint32_t>(std::strtoul(f[4].c_str(), nullptr, 16));
            int size = 4;
            if (f[3] == "extended")
            {
                const uint32_t kind = addr >> 28;
                if (kind > 2u)
                    continue; // only plain writes
                size = kind == 0u ? 1 : (kind == 1u ? 2 : 4);
                addr &= 0x01FFFFFFu;
            }
            else if (f[3] == "short")
                size = 2;
            else if (f[3] == "byte")
                size = 1;
            g_cheats.push_back({addr & 0x01FFFFFFu, value, size});
        }
        std::fprintf(stderr, "[cheats] %zu writes from %s\n", g_cheats.size(), g_cheatPath.c_str());
    }
    static void cheatsApply(uint8_t *rdram)
    {
        cheatsReload();
        if (!rdram)
            return;
        if (const Ps2xCheat *list = g_ps2xCheats.load())
        {
            const int n = std::min(32, g_ps2xCheatCount.load());
            for (int i = 0; i < n; ++i)
                if ((g_set.cheats >> i) & 1u)
                    list[i].apply(rdram);
        }
        for (const auto &c : g_cheats)
        {
            if (c.addr + static_cast<uint32_t>(c.size) > 0x02000000u)
                continue;
            if (c.size == 1)
                rdram[c.addr] = static_cast<uint8_t>(c.value);
            else if (c.size == 2)
            {
                const uint16_t v = static_cast<uint16_t>(c.value);
                std::memcpy(rdram + c.addr, &v, 2);
            }
            else
                std::memcpy(rdram + c.addr, &c.value, 4);
        }
    }
    // PS2X_LIVE_SNAP dir: a file named "ramreq" there makes the next frame dump all 32 MB of guest RAM to
    // ram_<contents of ramreq>.bin (memory search for cheats); ramreq is then removed.
    static void liveRam(const uint8_t *rdram)
    {
        static const char *dir = std::getenv("PS2X_LIVE_SNAP");
        if (!dir || !rdram)
            return;
        static double lastCheck = 0.0;
        if (GetTime() - lastCheck < 0.2)
            return;
        lastCheck = GetTime();
        const std::string req = std::string(dir) + "/ramreq";
        if (!FileExists(req.c_str()))
            return;
        std::string label;
        {
            std::ifstream in(req);
            std::getline(in, label);
            label = trim(label);
        }
        std::remove(req.c_str());
        const std::string out = std::string(dir) + "/ram_" + (label.empty() ? "x" : label) + ".bin";
        if (FILE *f = std::fopen(out.c_str(), "wb"))
        {
            std::fwrite(rdram, 1, 0x02000000u, f);
            std::fclose(f);
        }
        std::fprintf(stderr, "[liveram] %s\n", out.c_str());
    }

    static void start(const std::string &dir)
    {
        if (const char *c = std::getenv("PS2X_CHEATS"))
            g_cheatPath = c;
        else
            g_cheatPath = dir + "/ps2x_cheats.pnach";
        load(dir);
        applyWindow(g_set);
        applyVsync(g_set.vsync);
    }

    // Picture rectangle of aspect ratio `ar` fitted (centred) into W x H.
    static Rectangle fitRect(float W, float H, float ar)
    {
        float dw = W, dh = H;
        if (ar > 0.0f)
        {
            if (W / H > ar)
                dw = H * ar;
            else
                dh = W / ar;
        }
        return Rectangle{(W - dw) * 0.5f, (H - dh) * 0.5f, dw, dh};
    }

    // Output pixels the scaler works at. An M1 needs 2 ms a frame for a 2560x1440 Retina window, and 1.5 million show
    // all there is in the picture (1024x896 at most) there; the display does the rest.
#if defined(__APPLE__)
    static constexpr float kMaxScalerPixels = 1500000.0f;
#else
    static constexpr float kMaxScalerPixels = 3840.0f * 2160.0f;
#endif

    static void pass(Texture2D &from, bool flipped, RenderTexture2D &to, const Shader *shader)
    {
        const float fw = static_cast<float>(from.width), fh = static_cast<float>(from.height);
        BeginTextureMode(to);
        ClearBackground(BLACK);
        if (shader)
            BeginShaderMode(*shader);
        DrawTexturePro(from, Rectangle{0.0f, 0.0f, fw, flipped ? -fh : fh},
                       Rectangle{0.0f, 0.0f, static_cast<float>(to.texture.width), static_cast<float>(to.texture.height)}, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        if (shader)
            EndShaderMode();
        EndTextureMode();
    }

    static float sharpness() { return g_set.filter >= 3 ? 0.18f : 0.55f; } // RCAS. FSR 2 to 4 come sharp already: more of it only shows as grain

    // The game picture at ow x oh real pixels, in a target of its own (null: draw the picture itself, smoothed).
    static Texture2D *scalePicture(Texture2D &tex, int ow, int oh)
    {
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
        g_ps2xShowW.store(ow, std::memory_order_relaxed);
        g_ps2xShowH.store(oh, std::memory_order_relaxed);
        if (ow <= 0 || oh <= 0 || !fsrReady())
            return nullptr;
        const int iw = tex.width, ih = tex.height;
        const bool fits = iw == ow && ih == oh; // made for this window: one to one
        if (fits && g_set.filter < 2)
            return nullptr;
        const bool shrinks = ow < iw || oh < ih; // in one direction is enough: 1024x896 in a 1280x720 window
        if (g_set.filter == 1 && !shrinks)
            return nullptr;
        const float area = static_cast<float>(ow) * static_cast<float>(oh);
        if (g_set.filter >= 2 && area > kMaxScalerPixels)
        {
            const float k = std::sqrt(kMaxScalerPixels / area);
            ow = static_cast<int>(static_cast<float>(ow) * k);
            oh = static_cast<int>(static_cast<float>(oh) * k);
        }
        if (g_fsr.rtW != ow || g_fsr.rtH != oh)
        {
            if (g_fsr.rtW)
            {
                UnloadRenderTexture(g_fsr.rt);
                UnloadRenderTexture(g_fsr.sharp);
            }
            g_fsr.rt = LoadRenderTexture(ow, oh);
            g_fsr.sharp = LoadRenderTexture(ow, oh);
            SetTextureFilter(g_fsr.sharp.texture, TEXTURE_FILTER_BILINEAR);
            SetTextureFilter(g_fsr.rt.texture, TEXTURE_FILTER_BILINEAR);
            g_fsr.rtW = ow;
            g_fsr.rtH = oh;
        }
        const float inSize[2] = {static_cast<float>(iw), static_cast<float>(ih)};
        const float outSize[2] = {static_cast<float>(ow), static_cast<float>(oh)};
        if (fits)
        {
            const float sharp = sharpness();
            SetShaderValue(g_fsr.rcas, g_fsr.rcasSharp, &sharp, SHADER_UNIFORM_FLOAT);
            pass(tex, false, g_fsr.sharp, &g_fsr.rcas);
            return &g_fsr.sharp.texture;
        }
        if (ow < iw || oh < ih)
        {
            SetShaderValue(g_fsr.resample, g_fsr.reIn, inSize, SHADER_UNIFORM_VEC2);
            SetShaderValue(g_fsr.resample, g_fsr.reOut, outSize, SHADER_UNIFORM_VEC2);
            pass(tex, false, g_fsr.rt, &g_fsr.resample);
        }
        else if (g_set.filter == 0)
        {
            SetShaderValue(g_fsr.hard, g_fsr.haIn, inSize, SHADER_UNIFORM_VEC2);
            SetShaderValue(g_fsr.hard, g_fsr.haOut, outSize, SHADER_UNIFORM_VEC2);
            pass(tex, false, g_fsr.rt, &g_fsr.hard);
        }
        else
        {
            SetShaderValue(g_fsr.easu, g_fsr.easuInSize, inSize, SHADER_UNIFORM_VEC2);
            pass(tex, false, g_fsr.rt, &g_fsr.easu);
        }
        if (g_set.filter < 2)
            return &g_fsr.rt.texture;
        const float sharp = sharpness();
        SetShaderValue(g_fsr.rcas, g_fsr.rcasSharp, &sharp, SHADER_UNIFORM_FLOAT);
        pass(g_fsr.rt.texture, true, g_fsr.sharp, &g_fsr.rcas);
        return &g_fsr.sharp.texture;
    }

    // Whole pixels, so that a picture of exactly that size is shown one to one.
    static Rectangle wholePixels(Rectangle r)
    {
        const float x = std::floor(r.x + 0.5f), y = std::floor(r.y + 0.5f);
        return Rectangle{x, y, std::max(1.0f, std::floor(r.x + r.width + 0.5f) - x), std::max(1.0f, std::floor(r.y + r.height + 0.5f) - y)};
    }

    static RenderTexture2D g_fullRt{};
    static int g_fullW = 0, g_fullH = 0;

    // The game image, every frame: sized from the live window (fullscreen / borderless / resized windows).
    static void drawGame(Texture2D &tex, uint32_t srcW, uint32_t srcH)
    {
        if (g_pendingWindowSize)
        {
#if defined(__APPLE__)
            if (!macIsFullscreen())
#endif
            {
                g_pendingWindowSize = false;
                placeWindow(g_set);
            }
        }
        (void)srcW;
        (void)srcH;
        // Sizes in real pixels (a Retina window has two per point); drawing is in points.
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        if (W < 1.0f || H < 1.0f || tex.width < 1 || tex.height < 1)
            return;
        const float dpi = std::max(1.0f, static_cast<float>(GetRenderHeight()) / H);
        const float ar = g_set.aspect == 2 ? 0.0f : (g_set.aspect == 1 || (g_set.aspect == 3 && g_wideNow)) ? 16.0f / 9.0f
                         : (g_set.aspect == 4 && g_wideNow) ? 1.6f : 4.0f / 3.0f;
        const auto show = [dpi](Texture2D &t, bool flipped, Rectangle px)
        {
            const float w = static_cast<float>(t.width), h = static_cast<float>(t.height);
            DrawTexturePro(t, Rectangle{0.0f, 0.0f, w, flipped ? -h : h}, Rectangle{px.x / dpi, px.y / dpi, px.width / dpi, px.height / dpi}, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        };
        const Rectangle screen = fitRect(W * dpi, H * dpi, 0.0f);
        // Fullscreen at a lower resolution than the screen's: the picture is made at that size, then scaled up. At the
        // screen's own size and above there is nothing to gain from a second scaling.
        const float rw = static_cast<float>(std::max(320, g_set.resW)), rh = static_cast<float>(std::max(240, g_set.resH));
        if (g_set.winMode == 1 && (rw < screen.width || rh < screen.height))
        {
            // Its shape is the chosen resolution's; the picture keeps its own shape on the screen in the end.
            const Rectangle out = wholePixels(fitRect(screen.width, screen.height, ar));
            const float k = std::min(1.0f, std::min(rw / screen.width, rh / screen.height));
            const int w = std::max(1, static_cast<int>(out.width * k + 0.5f)), h = std::max(1, static_cast<int>(out.height * k + 0.5f));
            if (g_fullW != w || g_fullH != h)
            {
                if (g_fullW)
                    UnloadRenderTexture(g_fullRt);
                g_fullRt = LoadRenderTexture(w, h);
                SetTextureFilter(g_fullRt.texture, TEXTURE_FILTER_BILINEAR);
                g_fullW = w;
                g_fullH = h;
            }
            Texture2D *made = scalePicture(tex, w, h);
            pass(made ? *made : tex, made != nullptr, g_fullRt, nullptr);
            show(g_fullRt.texture, true, out);
            return;
        }
        const Rectangle out = wholePixels(fitRect(screen.width, screen.height, ar));
        Texture2D *made = scalePicture(tex, static_cast<int>(out.width), static_cast<int>(out.height));
        show(made ? *made : tex, made != nullptr, out);
    }

    // PS2X_OVERLAY_TEST=<dir>: scripted check for test runs. Once the prompt has been offered for 2 s, opens the
    // menu, walks the settings and writes the window (game + overlay) to <dir>/overlay_NN.png after each step.
    // PS2X_OVERLAY_TEST_FULLSCREEN=1 also applies fullscreen for a moment and back.
    static void testDriver(bool allowed)
    {
        static const char *dir = std::getenv("PS2X_OVERLAY_TEST");
        if (!dir || !*dir)
            return;
        static const bool full = std::getenv("PS2X_OVERLAY_TEST_FULLSCREEN") != nullptr;
        static double since = -1.0;
        static int step = 0;
        static double next = 0.0;
        const double now = GetTime();
        if (since < 0.0)
        {
            if (!allowed)
                return;
            since = now;
            next = now + 2.0;
        }
        if (step > 20 || now < next)
            return;
        auto shot = [&](int n)
        {
            rlDrawRenderBatchActive(); // draw what is batched so far, then read the back buffer
            Image img = LoadImageFromScreen();
            char path[600];
            std::snprintf(path, sizeof(path), "%s/overlay_%02d.png", dir, n);
            ExportImage(img, path);
            UnloadImage(img);
            std::fprintf(stderr, "[overlay-test] step %d sel=%d screen %dx%d full=%d shot %s\n", step, g_st.sel, GetScreenWidth(),
                         GetScreenHeight(), IsWindowFullscreen() ? 1 : 0, path);
        };
        switch (step)
        {
        case 0: shot(0); break;                                                   // prompt
        case 1: openMenu(); break;
        case 2: shot(1); break;                                                   // menu open
        case 3: g_st.sel = I_INTERNAL; changeValue(I_INTERNAL, 1); changeValue(I_INTERNAL, 1); break;
        case 4: shot(2); break;                                                   // 3x pending, marked
        case 5: g_st.sel = I_APPLY; break;
        case 6: shot(3); break;                                                   // Apply button selected
        case 7: activate(I_APPLY); closeMenu(); break;                            // 3x FSR applied
        case 8: shot(4); break;                                                   // game upscaled with FSR
        case 9: openMenu(); g_st.pending.filter = 0; g_st.pending.internalRes = 1; applyAll(); closeMenu(); break;
        case 10: shot(5); break;                                                  // sharp pixels for comparison
        case 11:
            if (full) { openMenu(); g_st.pending.winMode = 1; applyAll(); closeMenu(); }
            break;
        case 12: if (full) shot(6); break;                                        // fullscreen
        case 13:
            openMenu();
            g_st.pending = Settings{};
            applyAll();
            closeMenu();
            break;
        case 14: shot(7); break;                                                  // defaults again
        default: break;
        }
        ++step;
        next = now + 1.5;
    }

    // Stall watchdog: the game's vblanks stopped for 3 s while the window still runs. Says what the EE thread is
    // blocked on in host code (if anything) and what the GS thread is doing.
    static void watchdog(uint64_t vsyncTick)
    {
        static uint64_t last = 0;
        static double since = 0.0;
        static bool reported = false;
        const double now = GetTime();
        if (vsyncTick != last || since == 0.0)
        {
            last = vsyncTick;
            since = now;
            reported = false;
            return;
        }
        if (!reported && now - since > 3.0)
        {
            reported = true;
            const char *ee = g_ps2xEeHostWait.load();
            std::fprintf(stderr, "[watchdog] game stalled at vsync %llu for 3 s; EE host wait: %s; GS thread: %s\n",
                         static_cast<unsigned long long>(vsyncTick), ee ? ee : "none (guest code)", g_ps2xPgsWhere.load());
        }
    }

    // PS2X_LIVE_SNAP=<dir>: a screenshot of the window every PS2X_LIVE_SNAP_EVERY seconds (default 1) as
    // live_NNN.png (300 kept, numbered round), the newest number in <dir>/latest, and the game mode word in
    // <dir>/state. Lets a tester (or Claude) watch a bot run.
    static void liveSnap(const uint8_t *rdram)
    {
        static const char *dir = std::getenv("PS2X_LIVE_SNAP");
        if (!dir)
            return;
        static const double every = []() { const char *v = std::getenv("PS2X_LIVE_SNAP_EVERY"); return v && std::atof(v) > 0 ? std::atof(v) : 1.0; }();
        static double next = 0.0;
        static unsigned n = 0;
        const double now = GetTime();
        if (now < next)
            return;
        next = now + every;
        rlDrawRenderBatchActive();
        Image img = LoadImageFromScreen();
        char path[600];
        std::snprintf(path, sizeof(path), "%s/live_%03u.png", dir, n % 300u);
        // Scaling and PNG compression (~150 ms) happen off the display thread: they made the picture stutter.
        static std::atomic<bool> busy{false};
        if (!busy.exchange(true))
            std::thread([img, file = std::string(path)]() mutable
                        {
                if (img.width > 960)
                    ImageResize(&img, img.width / 2, img.height / 2);
                ExportImage(img, file.c_str());
                UnloadImage(img);
                busy.store(false); }).detach();
        else
            UnloadImage(img);
        std::snprintf(path, sizeof(path), "%s/latest", dir);
        if (FILE *f = std::fopen(path, "w"))
        {
            std::fprintf(f, "%u %.1f\n", n, now);
            std::fclose(f);
        }
        std::snprintf(path, sizeof(path), "%s/state", dir);
        if (FILE *f = std::fopen(path, "w"))
        {
            uint32_t mode = 0;
            if (rdram)
                std::memcpy(&mode, rdram + 0x2DDE48u, 4);
            std::fprintf(f, "t=%.1f mode=0x%x\n", now, mode);
            std::fclose(f);
        }
        std::fprintf(stderr, "[livesnap] #%u t=%.1f\n", n, now);
        ++n;
    }

    // Tests, files in the PS2X_LIVE_SNAP folder: "setreq" (lines as in the settings file) applies settings, "shotreq"
    // (a path) saves the window in full size.
    static void testRequests()
    {
        static const char *const dir = std::getenv("PS2X_LIVE_SNAP");
        static int skip = 0;
        if (!dir || (++skip & 7))
            return;
        const std::string sets = std::string(dir) + "/setreq", shot = std::string(dir) + "/shotreq";
        if (FILE *f = std::fopen(sets.c_str(), "r"))
        {
            g_st.pending = g_set;
            Settings &p = g_st.pending;
            char k[64], v[64];
            while (std::fscanf(f, " %63[a-z_] = %63s", k, v) == 2)
            {
                const std::string key(k), val(v);
                const int n = std::atoi(v);
                if (key == "display_mode") p.winMode = val == "fullscreen" ? 1 : val == "borderless" ? 2 : 0;
                else if (key == "resolution") std::sscanf(v, "%dx%d", &p.resW, &p.resH);
                else if (key == "internal_resolution") p.internalRes = std::max(1, std::min(6, n));
                else if (key == "ssaa") p.ssaa = val == "auto" ? 0 : n;
                else if (key == "aspect") p.aspect = val == "16:9" ? 1 : val == "fill" ? 2 : val == "wide" ? 3 : val == "wide16:10" ? 4 : 0;
                else if (key == "filter") p.filter = filterByName(val);
                else if (key == "fsr_quality") p.fsrScale = std::max(0, std::min(3, n));
                else if (key == "frame_generator") p.amdFrames = val == "fsr3";
                else if (key == "vsync") p.vsync = n != 0;
                else if (key == "hud_size") p.hud = n;
                else if (key == "frame_generation") p.frameGen = std::max(0, std::min(3, static_cast<int>(n)));
                else if (key == "button_icons") p.buttons = buttonsByName(val);
                else if (key == "textures") p.newTex = val != "original";
                else if (key == "mods") p.mods = static_cast<uint32_t>(std::strtoul(v, nullptr, 16));
                else if (key == "cheats") p.cheats = static_cast<uint32_t>(std::strtoul(v, nullptr, 16));
            }
            std::fclose(f);
            std::remove(sets.c_str());
            applyAll();
        }
        if (FILE *f = std::fopen(shot.c_str(), "r"))
        {
            char path[600] = {};
            if (std::fgets(path, sizeof(path), f))
                path[std::strcspn(path, "\r\n")] = 0;
            std::fclose(f);
            std::remove(shot.c_str());
            rlDrawRenderBatchActive();
            Image img = LoadImageFromScreen();
            std::fprintf(stderr, "[shot] %s %dx%d screen %dx%d\n", path, img.width, img.height, GetScreenWidth(), GetScreenHeight());
            ExportImage(img, path);
            UnloadImage(img);
        }
    }

    // Tests: "tourreq" ("first count seconds") in the PS2X_LIVE_SNAP folder visits that many places of the warp list one
    // after the other, saves a picture of each (tour_<area>_<scene>.png) and logs how it ran.
    static void testTour(const char *dir, const uint8_t *rdram, uint64_t tick)
    {
        static uint64_t tick0 = 0u;
        static double tickAt = 0.0;
        static int at = -1, end = 0, shown = 0, lateFrames = 0;
        static double stay = 8.0, since = 0.0, arrived = 0.0, last = 0.0, sum = 0.0, worst = 0.0, check = 0.0, press = 0.0;
        static bool there = false, picture = false;
        const double now = GetTime();
        const double dt = now - last;
        last = now;
        if (at < 0)
        {
            if (now < check)
                return;
            check = now + 0.5;
            const std::string req = std::string(dir) + "/tourreq";
            FILE *f = std::fopen(req.c_str(), "r");
            if (!f)
                return;
            int first = 0, count = 0;
            if (std::fscanf(f, "%d %d %lf", &first, &count, &stay) >= 2 && first >= 0)
            {
                at = first;
                end = std::min(first + count, g_ps2xWarpCount.load());
                since = now;
                press = now + 6.0;
                there = false;
            }
            std::fclose(f);
            std::remove(req.c_str());
            return;
        }
        if (at >= end)
        {
            std::fprintf(stderr, "[tour] finished\n");
            at = -1;
            return;
        }
        const Ps2xWarp &w = g_ps2xWarps.load()[at];
        if (!there)
        {
            if (g_ps2xWarpFn.load()(const_cast<uint8_t *>(rdram), w.area, w.scene))
            {
                there = true;
                picture = false;
                arrived = now;
                sum = worst = 0.0;
                shown = lateFrames = 0;
            }
            else if (now > press) // a message or a cutscene holds the game: press Start
            {
                press = now + 4.0;
                if (const char *pad = std::getenv("PS2X_PAD_LIVE"))
                    if (FILE *f = std::fopen(pad, "ab"))
                    {
                        std::fputs("start 0.2\n", f);
                        std::fclose(f);
                    }
                if (now - since > 40.0)
                {
                    std::fprintf(stderr, "[tour] %d %d-%d NOT REACHED %s\n", at, w.area, w.scene, w.name);
                    ++at;
                    since = now;
                }
            }
            return;
        }
        if (now - arrived > stay * 0.5) // loading is over
        {
            if (shown == 0)
            {
                tick0 = tick;
                tickAt = now;
            }
            ++shown;
            sum += dt;
            worst = std::max(worst, dt);
            lateFrames += dt > 0.025 ? 1 : 0;
            if (!picture && now - arrived > stay * 0.8)
            {
                picture = true;
                char name[64];
                std::snprintf(name, sizeof(name), "/tour_%02d_%02d.png", w.area, w.scene);
                Image img = LoadImageFromScreen();
                ImageResize(&img, 640, 640 * img.height / std::max(1, img.width));
                ExportImage(img, (std::string(dir) + name).c_str());
                UnloadImage(img);
                last = GetTime();
            }
        }
        if (now - arrived > stay)
        {
            std::fprintf(stderr, "[tour] %d %d-%d %.1f fps, worst %.1f ms, late %d, game %.1f %s\n", at, w.area, w.scene, sum > 0.0 ? shown / sum : 0.0,
                         worst * 1000.0, lateFrames, now > tickAt ? static_cast<double>(tick - tick0) / (now - tickAt) : 0.0, w.name);
            ++at;
            there = false;
            since = now;
            press = now + 6.0;
        }
    }

    static void frame(const uint8_t *rdram, uint64_t vsyncTick)
    {
        testRequests();
        watchdog(vsyncTick);
        bool (*allowedFn)(const uint8_t *) = g_ps2xOverlayAllowedFn.load();
        const bool allowed = allowedFn && rdram && allowedFn(rdram);
        g_ps2xOverlayPromptVisible.store(allowed && !g_st.open);

        g_ps2xButtonStyle.store(g_set.buttons == 0 ? connectedStyle() : g_set.buttons - 1, std::memory_order_relaxed);
        uiScript();
        if (g_st.releaseGuard && !anythingHeld())
        {
            g_st.releaseGuard = false;
            g_ps2xOverlayOpen.store(false);
        }
        if (g_st.open)
            input();
        else if (!g_st.releaseGuard &&
                 (IsKeyPressed(KEY_F2) || (allowed && (IsKeyPressed(KEY_TAB) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_LEFT)))))
            openMenu();

        if (g_set.fps)
            drawFps(vsyncTick);
        if (g_st.open)
        {
            if (g_st.page == 1)
                drawCheats();
            else if (g_st.page == 2)
                drawMods();
            else
                drawMenu();
        }
        else if (allowed && !g_st.releaseGuard)
            drawPrompt();
        testDriver(allowed); // after drawing, so its screenshots include the overlay
        liveSnap(rdram);
        liveRam(rdram);
        cheatsApply(const_cast<uint8_t *>(rdram));
        if (const auto wide = g_ps2xWideFn.load(); wide && rdram)
            g_wideNow = wide(const_cast<uint8_t *>(rdram), g_set.aspect == 3 ? 16.0f / 9.0f : g_set.aspect == 4 ? 1.6f : 0.0f, g_set.hud);
        if (const auto levelGet = g_ps2xLevelGet.load(); levelGet && rdram)
        {
            if (g_st.levelGo > 0)
            {
                const auto levelSet = g_ps2xLevelSet.load();
                const bool ok = levelSet && levelSet(const_cast<uint8_t *>(rdram), g_st.levelGo);
                setFlash(ok ? "Done: reopen the pause menu to choose the stats" : "Not possible right now");
                std::fprintf(stderr, "[cheats] level %d -> %d: %s\n", g_st.level, g_st.levelGo, ok ? "ok" : "refused");
                g_st.levelGo = 0;
                g_st.levelAdd = 1;
            }
            g_st.level = levelGet(rdram);
        }
        // Tests: a file "levelreq" (levels to add) in the PS2X_LIVE_SNAP folder does what the Level row does.
        static const char *const levelDir = std::getenv("PS2X_LIVE_SNAP");
        if (levelDir && g_st.level > 0)
        {
            static double nextCheck = 0.0;
            if (GetTime() > nextCheck)
            {
                nextCheck = GetTime() + 0.5;
                const std::string req = std::string(levelDir) + "/levelreq";
                if (FILE *f = std::fopen(req.c_str(), "r"))
                {
                    int add = 0;
                    if (std::fscanf(f, "%d", &add) == 1 && add > 0)
                        g_st.levelGo = std::min(30, g_st.level + add);
                    std::fclose(f);
                    std::remove(req.c_str());
                }
            }
        }
        if (g_st.warpGo >= 0 && !g_st.open && rdram && g_st.warpGo < warpCount())
        {
            const Ps2xWarp &w = g_ps2xWarps.load()[g_st.warpGo];
            if (g_ps2xWarpFn.load()(const_cast<uint8_t *>(rdram), w.area, w.scene))
            {
                std::fprintf(stderr, "[warp] %s (area %d scene %d)\n", w.name, w.area, w.scene);
                g_st.warpGo = -1;
            }
        }
        static const char *snapDir = std::getenv("PS2X_LIVE_SNAP");
        if (snapDir && rdram && g_ps2xWarpFn.load() && g_ps2xWarps.load())
            testTour(snapDir, rdram, vsyncTick);
        // Tests: a file "quitreq" ends the game.
        static double nextQuitCheck = 0.0;
        if (snapDir && GetTime() > nextQuitCheck)
        {
            nextQuitCheck = GetTime() + 1.0;
            const std::string quit = std::string(snapDir) + "/quitreq";
            if (FileExists(quit.c_str()))
            {
                std::remove(quit.c_str());
                std::fprintf(stderr, "[test] asked to end\n");
                std::fflush(nullptr);
                std::_Exit(0);
            }
        }
        // Tests: a file "warpreq" ("area scene") in the PS2X_LIVE_SNAP folder warps too.
        static double nextWarpCheck = 0.0;
        if (snapDir && rdram && g_ps2xWarpFn.load() && GetTime() > nextWarpCheck)
        {
            nextWarpCheck = GetTime() + 0.5;
            const std::string req = std::string(snapDir) + "/warpreq";
            int area = -1, scene = -1;
            if (FILE *f = std::fopen(req.c_str(), "r"))
            {
                if (std::fscanf(f, "%d %d", &area, &scene) != 2)
                    area = -1;
                std::fclose(f);
                if (area < 0 || g_ps2xWarpFn.load()(const_cast<uint8_t *>(rdram), area, scene))
                {
                    std::fprintf(stderr, "[warp] file: area %d scene %d\n", area, scene);
                    std::remove(req.c_str());
                }
            }
        }
    }
}
