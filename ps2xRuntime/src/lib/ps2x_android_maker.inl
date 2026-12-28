// ps2x_android_maker.inl - the launcher's page "Android": the player's own app, made on this computer from the disc image that is
// here already (musashi/tools/make_apk.py with the tools of ps2x_builder.inl and tools/android/app.apk, an app without game code).
//   <dir>/Musashi for Android/     Musashi.apk, the disc image, HD textures, Read me: goes to the phone as it is
//   <dir>/game/android.key         the player's own key: a newer app replaces an older one only with the same one
//   <dir>/game/android/            the game library for phones, kept: the next app takes seconds
// Only in the build without the game's code, not on Android itself. Included by ps2_runtime.cpp after ps2x_languages.inl.

namespace ps2xov
{
    struct AndroidWork
    {
        std::thread thread;
        std::atomic<bool> busy{false}, stop{false};
        std::atomic<float> at{0.0f};
        std::mutex lock;
        std::string detail, error;
        float shown = 0.0f;
    };
    static AndroidWork g_apk;

    static std::filesystem::path androidFolder() { return ps2xsetup::fromUtf8(textureDir().empty() ? "." : textureDir()) / "Musashi for Android"; }
    static bool androidThere()
    {
        static double next = 0.0;
        static bool there = false;
        if (GetTime() >= next)
        {
            std::error_code ec;
            there = std::filesystem::is_regular_file(androidFolder() / "Musashi.apk", ec);
            next = GetTime() + 0.5;
        }
        return there;
    }

    static void androidStop()
    {
        g_apk.stop.store(true);
        if (g_apk.thread.joinable())
            g_apk.thread.join();
        g_apk.stop.store(false);
    }

    static std::string androidMake(const std::filesystem::path &dir)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path tools = ps2xbuild::toolsDir(), app = tools / "android" / "app.apk", script = tools / "musashi" / "tools" / "make_apk.py", image = ps2xsetup::imageIn(dir);
#if defined(_WIN32)
        const fs::path python = tools / "python" / "python.exe", recomp = tools / "ps2_recomp.exe", zig = tools / "zig" / "zig.exe";
#else
        const fs::path python = tools / "python" / "bin" / "python3", recomp = tools / "ps2_recomp", zig = tools / "zig" / "zig";
#endif
        for (const fs::path &p : {app, script, python, recomp, zig, tools / "sse2neon.h"})
            if (!fs::is_regular_file(p, ec))
                return "The folder \"tools\" is not complete. Unpack the whole download.";
        if (image.empty())
            return "Your disc image is not here any more.";
        if (const fs::space_info s = fs::space(dir, ec); !ec && s.available < (uint64_t(4) << 30))
            return "Not enough space: 4 GB are needed here.";
        std::string last;
        const auto line = [&](const std::string &t)
        {
            double part = 0.0;
            int n = 0;
            if (std::sscanf(t.c_str(), "@ %lf %n", &part, &n) == 1 && n > 0)
            {
                g_apk.at.store(static_cast<float>(part));
                std::lock_guard<std::mutex> l(g_apk.lock);
                g_apk.detail = t.substr(static_cast<size_t>(n));
            }
            else if (!t.empty())
                std::fprintf(stderr, "[android] %s\n", t.c_str());
        };
        const std::vector<fs::path> args{python, "-I", "-B", script, fs::absolute(image, ec), "--app", app, "--recomp", recomp, "--zig", zig, "--sse2neon", tools / "sse2neon.h",
                                         "--home", fs::absolute(dir, ec), "--version", ps2xbuild::kBuild};
        std::fprintf(stderr, "[android] started\n");
#if defined(_WIN32)
        const int code = ps2xRunTool(args, g_apk.stop, line);
#else
        const int code = ps2xbuild::runTool(args, g_apk.stop, line);
#endif
        std::fprintf(stderr, "[android] ended, %d\n", code);
        if (g_apk.stop.load())
            return "Stopped. It goes on from here the next time.";
        return code == 0 ? "" : code == -1 ? "It could not be started. Is an antivirus program in the way?" : "The app could not be made. musashi.log says why; try again.";
    }

    static void androidOpenFolder()
    {
        const std::filesystem::path to = androidFolder();
#if defined(_WIN32)
        ps2xOpenFolder(to);
#else
        std::string quoted = "'";
        for (const char c : to.string())
            quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
#if defined(__APPLE__)
        if (std::system(("open " + quoted + "' >/dev/null 2>&1 &").c_str()) != 0) {}
#else
        if (std::system(("xdg-open " + quoted + "' >/dev/null 2>&1 &").c_str()) != 0) {}
#endif
#endif
    }

    static int androidRows() { return !g_apk.busy.load() && androidThere() ? 2 : 1; }
    static void androidFire(int row)
    {
        if (g_apk.busy.load())
        {
            g_apk.stop.store(true); // the thread ends by itself
            return;
        }
        if (androidThere() && row == 0)
            return androidOpenFolder();
        androidStop();
        {
            std::lock_guard<std::mutex> l(g_apk.lock);
            g_apk.error.clear();
            g_apk.detail = "Starting";
        }
        g_apk.at.store(0.0f);
        g_apk.shown = 0.0f;
        g_apk.busy.store(true);
        g_apk.thread = std::thread([dir = androidFolder().parent_path()]()
        {
            const std::string bad = androidMake(dir);
            {
                std::lock_guard<std::mutex> l(g_apk.lock);
                g_apk.error = bad;
            }
            g_apk.busy.store(false);
        });
    }

    static void launcherAndroidPage()
    {
        const int sel = g_la.sel[L_ANDROID];
        const Page pg = pageBegin("Android", 9);
        const float u = pg.u, a = pg.a, mid = pg.panel.x + pg.panel.width * 0.5f, top = pg.panel.y;
        const Color white = faded(Color{255, 255, 255, 255}, a), soft = faded(Color{205, 212, 226, 255}, a), gold = faded(Color{255, 214, 120, 255}, a);
        const bool busy = g_apk.busy.load(), there = androidThere();
        std::string detail, error;
        {
            std::lock_guard<std::mutex> l(g_apk.lock);
            detail = g_apk.detail;
            error = g_apk.error;
        }
        const char *hint = "";
        const float by = top + u * 13.4f;
        if (busy)
        {
            gameText("Making your Android app", Vector2{mid, top + u * 3.4f}, u * 1.25f, 0.5f, white, true);
            g_apk.shown = std::max(g_apk.shown, std::min(g_apk.at.load(), g_apk.shown + std::min(0.05f, GetFrameTime()) * 0.45f));
            const Rectangle bar{pg.panel.x + u * 4.0f, top + u * 6.4f, pg.panel.width - u * 8.0f, u * 1.9f};
            brassBar(bar, g_apk.shown, a);
            gameText(TextFormat("%d%%", static_cast<int>(g_apk.shown * 100.0f + 0.5f)), Vector2{mid, bar.y + bar.height * 0.5f}, u, 0.5f, white, true);
            gameText(fit(detail, u * 0.92f, pg.panel.width - u * 4.0f).c_str(), Vector2{mid, top + u * 10.0f}, u * 0.92f, 0.5f, soft);
            const Rectangle b{mid - u * 5.5f, by, u * 11.0f, u * 1.8f};
            button(b, g_apk.stop.load() ? "Stopping" : "Stop", true);
            spot(b, A_FIRE, 0);
            hint = "You can use the computer meanwhile. Leaving this window stops it";
        }
        else if (there)
        {
            gameText("Your Android app is ready!", Vector2{mid, top + u * 3.2f}, u * 1.35f, 0.5f, gold, true);
            static const char *const kSteps[3] = {"Connect your phone and choose \"File transfer\" on it", "Copy the folder \"Musashi for Android\" into its folder Download",
                                                  "On the phone, open that folder and tap Musashi.apk"};
            for (int i = 0; i < 3; ++i)
            {
                const float y = top + u * (5.8f + 2.1f * static_cast<float>(i));
                const Vector2 c{pg.panel.x + u * 4.2f, y};
                DrawCircleV(c, u * 0.82f, faded(Color{214, 60, 60, 255}, a));
                gameText(TextFormat("%d", i + 1), c, u * 0.95f, 0.5f, white, true);
                gameText(fit(kSteps[i], u, pg.panel.width - u * 8.0f).c_str(), Vector2{pg.panel.x + u * 5.8f, y}, u, 0.0f, white, true);
            }
            const float bw = u * 11.0f;
            for (int i = 0; i < 2; ++i)
            {
                const Rectangle b{mid - bw - u * 1.0f + static_cast<float>(i) * (bw + u * 2.0f), by, bw, u * 1.8f};
                button(b, i == 0 ? "Open the folder" : "Make it again", sel == i);
                spot(b, A_FIRE, i);
            }
            hint = sel == 0 ? "The app, your disc image and the HD textures are in it" : "After an update, or when you added HD textures or languages";
        }
        else
        {
            gameText("Musashi on your phone or tablet", Vector2{mid, top + u * 3.2f}, u * 1.35f, 0.5f, white, true);
            gameText("This computer makes your own Android app from your own disc.", Vector2{mid, top + u * 5.6f}, u * 0.98f, 0.5f, soft);
            gameText("It takes about as long as the first installation, and only once.", Vector2{mid, top + u * 7.1f}, u * 0.98f, 0.5f, soft);
            gameText("Android 10 or newer, 64 bit, Vulkan 1.1", Vector2{mid, top + u * 9.3f}, u * 0.92f, 0.5f, gold);
            const Rectangle b{mid - u * 7.0f, by, u * 14.0f, u * 1.8f};
            button(b, "Make the Android app", true);
            spot(b, A_FIRE, 0);
            hint = "The app holds the game: it is for you alone";
        }
        if (!busy && !error.empty())
            gameText(fit(error, u * 0.9f, pg.panel.width - u * 3.0f).c_str(), Vector2{mid, top + u * 11.9f}, u * 0.9f, 0.5f, faded(Color{255, 128, 116, 255}, a), true);
        pageEnd(pg, hint);
    }
}
