// ps2x_launcher.inl - what opens before the game: Play, HD textures and fullscreen on the first page, then all video
// settings, the controls and the cheats. Same window, same look and same settings file as the menu in the game.
//
// Included by ps2_runtime.cpp after ps2x_overlay_menu.inl. Works with a controller, the keyboard and the mouse.
// Pictures: textures/menu/title.png (behind everything) and icon.png (window), made on the player's computer; without
// them the ground is plain.

namespace ps2xov
{
#if defined(PS2X_GAME_LIBRARY) && !defined(__ANDROID__)
#define PS2X_ANDROID_PAGE 1 // the player's own app is made here (ps2x_android_maker.inl)
    enum LauncherPage { L_PLAY, L_VIDEO, L_CONTROLS, L_CHEATS, L_MODS, L_LANG, L_ANDROID, L_PAGES };
    static const char *const kLauncherTabs[L_PAGES] = {"Play", "Video", "Controls", "Cheats", "Mods", "Languages", "Android"};
#else
    enum LauncherPage { L_PLAY, L_VIDEO, L_CONTROLS, L_CHEATS, L_MODS, L_LANG, L_PAGES };
    static const char *const kLauncherTabs[L_PAGES] = {"Play", "Video", "Controls", "Cheats", "Mods", "Languages"};
#endif
    static const int kVideoRows[] = {I_TEX, I_MODE, I_RES, I_ASPECT, I_INTERNAL, I_SSAA, I_FILTER, I_HUD, I_BLUR, I_VSYNC, I_FGEN, I_FGKIND, I_FPS};
    static constexpr int kVideoCount = static_cast<int>(sizeof(kVideoRows) / sizeof(kVideoRows[0]));

    struct Launcher
    {
        Texture2D title{}, soft{};
        int page = L_PLAY, sel[L_PAGES] = {1}; // Play is chosen
        float deep = 0.0f;                              // 0: the first page's sharp picture, 1: the soft one
        bool canUndo = false;
        bool again = false; // anti-aliasing was off when the graphics engine started: it can only be had by starting anew
        Settings before;                                // what "Best for this screen" replaced
        std::string name;
        struct Spot { Rectangle r; int act, arg; };
        std::vector<Spot> spots;                        // of the picture on the screen, for the mouse
        Vector2 mouse{-1.0f, -1.0f};
    };
    static Launcher g_la;
    enum { A_SELECT, A_LESS, A_MORE, A_FIRE };

    static void launcherPictures()
    {
        const std::string dir = menuArtDir();
        if (FileExists((dir + "/icon.png").c_str()))
        {
            Image im = LoadImage((dir + "/icon.png").c_str());
            ImageFormat(&im, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
#if !defined(__APPLE__)
            SetWindowIcon(im);
#endif
            UnloadImage(im);
        }
        if (!FileExists((dir + "/title.png").c_str()))
            return;
        Image im = LoadImage((dir + "/title.png").c_str());
        if (!im.data)
            return;
        g_la.title = LoadTextureFromImage(im);
        GenTextureMipmaps(&g_la.title);
        SetTextureFilter(g_la.title, TEXTURE_FILTER_TRILINEAR);
        ImageResize(&im, 240, 135);
        ImageBlurGaussian(&im, 2);
        g_la.soft = LoadTextureFromImage(im);
        SetTextureFilter(g_la.soft, TEXTURE_FILTER_BILINEAR);
        SetTextureWrap(g_la.soft, TEXTURE_WRAP_CLAMP);
        UnloadImage(im);
    }

    static void launcherGround(float W, float H)
    {
        const float dt = std::min(0.05f, GetFrameTime());
        const float goal = g_la.page == L_PLAY ? 0.0f : 1.0f;
        g_la.deep += std::max(-dt / 0.25f, std::min(dt / 0.25f, goal - g_la.deep));
        if (g_la.title.id == 0)
        {
            DrawRectangleGradientV(0, 0, static_cast<int>(W), static_cast<int>(H), Color{70, 52, 44, 255}, Color{16, 18, 22, 255});
            if (g_la.page == L_PLAY)
                gameText(g_la.name.c_str(), Vector2{W * 0.5f, H * 0.4f}, H * 0.09f, 0.5f, kCream, true);
            return;
        }
        const auto cover = [&](const Texture2D &t, float a)
        {
            const float k = std::max(W / static_cast<float>(t.width), H / static_cast<float>(t.height));
            const float w = static_cast<float>(t.width) * k, h = static_cast<float>(t.height) * k;
            DrawTexturePro(t, Rectangle{0, 0, static_cast<float>(t.width), static_cast<float>(t.height)}, Rectangle{(W - w) * 0.5f, (H - h) * 0.5f, w, h},
                           Vector2{0, 0}, 0.0f, Color{255, 255, 255, static_cast<unsigned char>(255.0f * a)});
        };
        cover(g_la.title, 1.0f);
        if (g_la.deep > 0.0f)
            cover(g_la.soft, g_la.deep * g_la.deep * (3.0f - 2.0f * g_la.deep));
        // Dust in the light of the lantern.
        for (int i = 0; i < 26; ++i)
        {
            const float n = static_cast<float>(i), t = static_cast<float>(GetTime());
            const float along = std::fmod(n * 0.381966f + t * (0.006f + 0.004f * std::fmod(n * 0.7f, 1.0f)), 1.0f);
            const float x = W * (std::fmod(n * 0.618034f, 1.0f) + 0.02f * std::sin(t * 0.3f + n)), y = H * (1.0f - along);
            const float glow = std::sin(along * 3.14159f) * (0.55f + 0.45f * std::sin(t * 0.9f + n * 2.1f));
            DrawCircleGradient(static_cast<int>(x), static_cast<int>(y), H * (0.004f + 0.003f * std::fmod(n * 0.37f, 1.0f)),
                               Color{255, 214, 150, static_cast<unsigned char>(110.0f * glow)}, Color{255, 200, 120, 0});
        }
    }

    static void spot(Rectangle r, int act, int arg) { g_la.spots.push_back({r, act, arg}); }

    // Settings hold at once and are saved; the window changes when the game starts.
    static void launcherCommit()
    {
        g_set = g_st.pending;
        passOn();
        save();
    }

    static void launcherBest(bool wide)
    {
        Settings &p = g_st.pending;
        if (g_la.canUndo)
        {
            const uint32_t cheats = p.cheats, mods = p.mods;
            const int language = p.language;
            p = g_la.before;
            p.cheats = cheats;
            p.mods = mods;
            p.language = language;
            g_la.canUndo = false;
            launcherCommit();
            return;
        }
        g_la.before = p;
        g_la.canUndo = true;
        const int mon = GetCurrentMonitor();
        const int mw = std::max(1, GetMonitorWidth(mon)), mh = std::max(1, GetMonitorHeight(mon));
        const float shape = static_cast<float>(mw) / static_cast<float>(mh);
        p.winMode = 1;
        p.resW = mw;
        p.resH = mh;
        p.ssaa = 0;
        p.internalRes = 1;
        p.filter = 1;
        p.aspect = shape < 1.45f || !wide ? 0 : shape < 1.69f ? 4 : 3;
        p.newTex = true;
        p.blur = false;
        p.vsync = true;
        launcherCommit();
    }

    static const char *texturesState();
    static std::string texturesHint();

    // ---- first page
    static void bigPlate(Rectangle r, float u, bool selected, bool first)
    {
        const float rad = r.height * 0.5f;
        shadowOf(r, rad, u, 1.0f);
        fillRound(r, rad, selected ? kRoseL : kTanL, selected ? kRoseR : kTanR, true);
        if (g_skin.sheet.id == 0)
            DrawRectangleRoundedLinesEx(r, 1.0f, 12, std::max(1.5f, u * 0.14f), Color{226, 116, 58, 255});
        else if (first)
            band(roundPath(r, rad), 386.0f, 447.0f, u * 0.42f, u * 0.18f, 1.0f, 1.15f);
        else
            band(roundPath(r, rad), 770.0f, 829.0f, u * 0.2f, u * 0.2f, 1.0f);
        if (selected)
            hand(Vector2{r.x + u * 0.15f + std::sin(static_cast<float>(GetTime()) * 5.0f) * u * 0.1f, r.y + rad}, u * (first ? 2.3f : 1.8f), 1.0f);
    }

    static void switchPlate(Rectangle r, float u, const char *label, const char *state, bool on, bool selected)
    {
        bigPlate(r, u, selected, false);
        const float y = r.y + r.height * 0.5f, h = u * 1.75f, w = h * 256.0f / 98.0f;
        const Rectangle box{r.x + r.width - w - u * 0.45f, y - h * 0.5f, w, h};
        const float room = box.x - r.x - u * 1.9f, ls = std::min(u * 1.12f, u * 1.12f * room / std::max(1.0f, textSize(label, u * 1.12f).x));
        gameText(label, Vector2{r.x + u * 1.5f, y}, ls, 0.0f, selected ? Color{255, 255, 255, 255} : kInk);
        if (g_skin.sheet.id)
            piece(g_skin.sheet, Rectangle{512.0f, 319.0f, 256.0f, 98.0f}, box, 1.0f);
        const Rectangle in{box.x + w * 0.2f, box.y + h * 0.2f, w * 0.61f, h * 0.6f};
        fillRound(in, in.height * 0.42f, on ? Color{214, 44, 40, 255} : Color{62, 58, 66, 255}, on ? Color{140, 16, 26, 255} : Color{34, 32, 40, 255}, false);
        float fs = u * 0.98f;
        fs = std::min(fs, fs * in.width * 0.88f / std::max(1.0f, textSize(state, fs).x));
        gameText(state, Vector2{in.x + in.width * 0.5f, in.y + in.height * 0.5f}, fs, 0.5f, on ? Color{255, 255, 255, 255} : Color{190, 186, 196, 255});
    }

    static void launcherPlayPage(float W, float H)
    {
        const float u = std::max(8.0f, std::min(H / 30.0f, W / 40.0f));
        Page p{};
        p.u = u;
        p.a = 1.0f;
        const float pw = std::min(W * 0.9f, u * g_look.width);
        p.panel = Rectangle{(W - pw) * 0.5f, u * 2.0f, pw, H - u * 6.0f};
        const float tw = pw - u * 12.4f;
        drawTabs(Rectangle{(W - tw) * 0.5f, u * 0.9f, tw, u * 2.2f}, u, 1.0f, g_la.page);
        const int sel = g_la.sel[L_PLAY];
        const Settings &s = g_set;
        const bool pack = !g_ps2xPgsTexturePack.empty();
        const float y = H * 0.765f, side = u * 14.7f, mid = u * 10.4f, gap = u * 2.7f;
        const Rectangle play{(W - mid) * 0.5f, y - u * 1.75f, mid, u * 3.5f};
        const Rectangle tex{play.x - gap - side, y - u * 1.2f, side, u * 2.4f}, full{play.x + mid + gap, y - u * 1.2f, side, u * 2.4f};
        switchPlate(tex, u, "HD textures", !pack ? (texturesState() ? texturesState() : "None") : s.newTex ? "ON" : "OFF", pack && s.newTex, sel == 0);
        bigPlate(play, u, sel == 1, true);
        gameText("Play", Vector2{play.x + mid * 0.5f, y}, u * 2.1f, 0.5f, sel == 1 ? Color{255, 255, 255, 255} : kInk, sel == 1);
        switchPlate(full, u, "Fullscreen", s.winMode != 0 ? "ON" : "OFF", s.winMode != 0, sel == 2);
        spot(tex, A_FIRE, 0);
        spot(play, A_FIRE, 1);
        spot(full, A_FIRE, 2);
        const std::string get = texturesHint();
        pageEnd(p, sel == 0 ? (pack ? settingHint(I_TEX, s) : get.c_str()) : sel == 1 ? "Start the game" : s.winMode != 0 ? "The game fills the screen" : "The game opens in a window");
    }

    // ---- the pages with lines
    static void rowSpots(const Page &pg, int row, int arg)
    {
        const float u = pg.u, y = pageRowY(pg, row) - pg.rowH * 0.5f;
        const float x0 = pg.panel.x + u * 1.6f, x1 = pg.panel.x + pg.panel.width - u * 1.0f;
        const float plate = pg.panel.x + u * 14.9f, cx = (plate + pg.panel.x + pg.panel.width) * 0.5f;
        spot(Rectangle{x0, y, plate - x0, pg.rowH}, A_SELECT, arg);
        spot(Rectangle{plate, y, cx - plate, pg.rowH}, A_LESS, arg);
        spot(Rectangle{cx, y, x1 - cx, pg.rowH}, A_MORE, arg);
    }

    static void launcherVideoPage()
    {
        const Page pg = pageBegin("Video", kVideoCount);
        const float u = pg.u;
        const int sel = g_la.sel[L_VIDEO];
        for (int i = 0; i < kVideoCount; ++i)
        {
            const Line l = settingLine(kVideoRows[i], g_set, g_st.pending);
            const bool get = kVideoRows[i] == I_TEX && g_ps2xPgsTexturePack.empty(); // can be had here
            pageRow(pg, i, l.label, get && texturesState() ? texturesState() : l.value, i == sel, l.enabled || get, false);
            rowSpots(pg, i, i);
        }
        const std::string get = texturesHint();
        const Rectangle b{pg.panel.x + pg.panel.width * 0.5f - u * 7.0f, pageRowY(pg, kVideoCount) + u * 0.35f - u * 0.85f, u * 14.0f, u * 1.7f};
        button(b, g_la.canUndo ? "Undo" : "Best for this screen", sel == kVideoCount);
        spot(b, A_FIRE, kVideoCount);
        pageEnd(pg, sel == kVideoCount ? (g_la.canUndo ? "Your settings as they were before" : "Fullscreen, sharp and always 60 fps") : kVideoRows[sel] == I_TEX && g_ps2xPgsTexturePack.empty() ? get.c_str() : settingHint(kVideoRows[sel], g_st.pending));
    }

    // What each button does (Options, Controller, Type A) and its key. A line lights up while its button is held.
    struct Control
    {
        const char *what, *key;
        int sign;       // 0..3 face buttons bottom, right, left, top; 4 select, 5 start, 6 left stick, 7 right stick, 8.. L1 R1 L2 R2
        int button;     // of the controller; -1 left stick, -2 right stick
        int keys[4];
    };
    static const Control kControls[] = {
        {"Move", "W A S D", 6, -1, {KEY_W, KEY_A, KEY_S, KEY_D}},
        {"Camera", "I J K L", 7, -2, {KEY_I, KEY_J, KEY_K, KEY_L}},
        {"Jump, talk", "Space / X", 0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN, {KEY_SPACE, KEY_X, 0, 0}},
        {"Sword", "V", 3, GAMEPAD_BUTTON_RIGHT_FACE_UP, {KEY_V, KEY_KP_1, 0, 0}},
        {"Katana", "Z", 2, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, {KEY_Z, KEY_KP_0, 0, 0}},
        {"Ability", "C / Esc", 1, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, {KEY_C, KEY_ESCAPE, 0, 0}},
        {"Defend", "Q", 8, GAMEPAD_BUTTON_LEFT_TRIGGER_1, {KEY_Q, 0, 0, 0}},
        {"Lock on", "E", 9, GAMEPAD_BUTTON_RIGHT_TRIGGER_1, {KEY_E, 0, 0, 0}},
        {"Latent power", "Left Shift", 10, GAMEPAD_BUTTON_LEFT_TRIGGER_2, {KEY_LEFT_SHIFT, 0, 0, 0}},
        {"Quick menu", "Right Shift", 11, GAMEPAD_BUTTON_RIGHT_TRIGGER_2, {KEY_RIGHT_SHIFT, 0, 0, 0}},
        {"Pause menu", "Enter", 5, GAMEPAD_BUTTON_MIDDLE_RIGHT, {KEY_ENTER, 0, 0, 0}},
        {"Settings, cheats", "Tab", 4, GAMEPAD_BUTTON_MIDDLE_LEFT, {KEY_TAB, 0, 0, 0}},
    };

    static void controlSign(int sign, Vector2 c, float u, float a)
    {
        if (sign < 8 ? signCell(sign, 0, 1, c, u * 1.2f, a) : signCell((sign - 8) * 2, 1, 2, c, u * 1.15f, a))
            return;
        static const Btn kFace[4] = {Btn::Cross, Btn::Circle, Btn::Square, Btn::Triangle};
        if (sign < 4)
        {
            buttonIcon(c, u * 0.5f, kFace[sign]);
            return;
        }
        static const char *const kNames[8] = {"SELECT", "START", "L stick", "R stick", "L1", "R1", "L2", "R2"};
        const char *t = kNames[sign - 4];
        const float fs = u * (sign < 8 ? 0.52f : 0.74f), w = std::max(u * 1.6f, textSize(t, fs).x + u * 0.5f);
        keyTag(t, Rectangle{c.x - w * 0.5f, c.y - u * 0.42f, w, u * 0.84f}, fs);
    }

    static void launcherControlsPage()
    {
        const Page pg = pageBegin("Controls", 12);
        const float u = pg.u;
        const Line l = settingLine(I_BUTTONS, g_set, g_st.pending);
        pageRow(pg, 0, l.label, l.value, g_la.sel[L_CONTROLS] == 0, true, false);
        rowSpots(pg, 0, 0);
        const char *pad = nullptr;
        for (int i = 0; i < 4 && !pad; ++i)
            if (IsGamepadAvailable(i))
                pad = GetGamepadName(i);
        const float mid = pg.panel.x + pg.panel.width * 0.5f;
        char line[96];
        if (pad)
            std::snprintf(line, sizeof(line), "%.60s", pad);
        else
            std::snprintf(line, sizeof(line), "%s", "No controller connected: the keyboard plays");
        gameText(line, Vector2{mid, pageRowY(pg, 1) + u * 0.25f}, u * 0.9f, 0.5f, faded(pad ? Color{255, 214, 120, 255} : Color{205, 212, 226, 255}, pg.a));

        const int n = static_cast<int>(sizeof(kControls) / sizeof(kControls[0])), half = n / 2;
        const float cw = pg.panel.width * 0.5f - u * 2.0f, top = pageRowY(pg, 2) + u * 0.45f, rh = u * 2.5f;
        for (int i = 0; i < n; ++i)
        {
            const Control &c = kControls[i];
            bool held = false;
            if (c.button >= 0)
                held = anyPadDown(c.button);
            else
                held = std::hypot(padAxis(c.button == -1 ? GAMEPAD_AXIS_LEFT_X : GAMEPAD_AXIS_RIGHT_X), padAxis(c.button == -1 ? GAMEPAD_AXIS_LEFT_Y : GAMEPAD_AXIS_RIGHT_Y)) > 0.35f;
            for (int k : c.keys)
                held |= k != 0 && IsKeyDown(k);
            const Rectangle r{pg.panel.x + u * 1.6f + static_cast<float>(i / half) * (cw + u * 0.8f), top + static_cast<float>(i % half) * rh, cw, rh - u * 0.45f};
            fillRound(r, u * 0.45f, faded(held ? kRoseL : Color{16, 22, 42, 120}, pg.a), faded(held ? kRoseR : Color{16, 22, 42, 120}, pg.a), true);
            const float y = r.y + r.height * 0.5f;
            controlSign(c.sign, Vector2{r.x + u * 1.75f, y}, u, pg.a);
            gameText(c.what, Vector2{r.x + u * 3.4f, y}, u * 0.95f, 0.0f, faded(Color{255, 255, 255, 255}, pg.a), true);
            gameText(c.key, Vector2{r.x + r.width - u * 0.7f, y}, u * 0.82f, 1.0f, faded(Color{255, 214, 120, 255}, pg.a));
        }
        pageEnd(pg, settingHint(I_BUTTONS, g_st.pending));
    }

    static void launcherCheatsPage()
    {
        const Ps2xCheat *list = g_ps2xCheats.load();
        const int n = cheatCount(), sel = g_la.sel[L_CHEATS];
        const Page pg = pageBegin("Cheats", std::max(1, n) + 1);
        if (n == 0)
            gameText("No cheats for this game yet", Vector2{pg.panel.x + pg.panel.width * 0.5f, pageRowY(pg, 0)}, pg.u, 0.5f, kGrey);
        for (int i = 0; i < n; ++i)
        {
            const bool on = ((g_set.cheats >> i) & 1u) != 0u;
            pageRow(pg, i, list[i].name, on ? "On" : "Off", i == sel, true, false, on ? 1 : 0);
            rowSpots(pg, i, i);
        }
        const float cx = pg.panel.x + pg.panel.width * 0.5f, y = pageRowY(pg, std::max(1, n)) + pg.u * 0.6f;
        const Color soft = faded(Color{205, 212, 226, 255}, pg.a);
        gameText("More in the game: Level up and Warp.", Vector2{cx, y}, pg.u * 0.88f, 0.5f, soft);
        gameText("Press SELECT at the title or in the pause menu.", Vector2{cx, y + pg.u * 1.15f}, pg.u * 0.88f, 0.5f, soft);
        pageEnd(pg, n > 0 ? list[sel].hint : "");
    }

    static void launcherModsPage()
    {
        const int n = modCount(), sel = g_la.sel[L_MODS];
        const Page pg = pageBegin("Mods", std::max(1, n) + 1);
        modRows(pg, sel);
        for (int i = 0; i < n; ++i)
            rowSpots(pg, i, i);
        pageEnd(pg, n > 0 ? g_ps2xModList.load()[sel].hint : "");
    }

    // The page Languages (ps2x_languages.inl).
    static void launcherLanguagePage();
    static int languageRows();
    static void languageChange(int row);
    static void languageWork();
    // HD textures that are not there yet (ps2x_textures.inl).
    static void texturesAsk();
    static void texturesWork();
    static bool texturesFresh();
#if defined(PS2X_ANDROID_PAGE)
    static void launcherAndroidPage();
    static int androidRows();
    static void androidFire(int row);
    static void androidStop();
#endif

    // ---- what the player does. Returns 1: start the game, 2: leave, 0: go on.
    static int launcherRows()
    {
#if defined(PS2X_ANDROID_PAGE)
        if (g_la.page == L_ANDROID)
            return androidRows();
#endif
        return g_la.page == L_PLAY ? 3 : g_la.page == L_VIDEO ? kVideoCount + 1 : g_la.page == L_CONTROLS ? 1 : g_la.page == L_LANG ? languageRows() : std::max(1, g_la.page == L_MODS ? modCount() : cheatCount());
    }

    static void launcherChange(int row, int dir)
    {
#if defined(PS2X_ANDROID_PAGE)
        if (g_la.page == L_ANDROID)
            return; // buttons only: launcherFire
#endif
        if (g_la.page == L_CHEATS)
        {
            if (row < cheatCount())
            {
                g_set.cheats ^= 1u << row;
                g_st.pending.cheats = g_set.cheats;
                save();
            }
            return;
        }
        if (g_la.page == L_MODS)
        {
            if (row < modCount())
                toggleMod(row);
            return;
        }
        if (g_la.page == L_LANG)
            return languageChange(row);
        if (g_la.page == L_VIDEO && row >= kVideoCount)
            return;
        const int item = g_la.page == L_VIDEO ? kVideoRows[row] : I_BUTTONS;
        if (item == I_RES && g_st.pending.winMode == 2)
            return;
        if (item == I_TEX && g_ps2xPgsTexturePack.empty())
            return texturesAsk();
        changeValue(item, dir);
        if (g_la.page == L_VIDEO)
            g_la.canUndo = false;
        launcherCommit();
    }

    static int launcherFire(int row)
    {
#if defined(PS2X_ANDROID_PAGE)
        if (g_la.page == L_ANDROID)
        {
            androidFire(row);
            return 0;
        }
#endif
        if (g_la.page == L_PLAY)
        {
            if (row == 1)
                return 1;
            if (row == 0 && g_ps2xPgsTexturePack.empty())
            {
                texturesAsk();
                return 0;
            }
            if (row == 0)
                changeValue(I_TEX, 1);
            else
            {
                g_st.pending.winMode = g_st.pending.winMode != 0 ? 0 : 1;
                g_st.modes = availableModes(g_st.pending.winMode);
            }
            launcherCommit();
            return 0;
        }
        if (g_la.page == L_VIDEO && row == kVideoCount)
            launcherBest(g_ps2xWideFn.load() != nullptr);
        else
            launcherChange(row, 1);
        return 0;
    }

    static void launcherTurn(int page)
    {
        g_la.page = (page + L_PAGES) % L_PAGES;
        g_st.page = g_la.page;
        if (g_la.page == L_PLAY)
            g_la.sel[L_PLAY] = 1;
        g_st.anim = std::min(g_st.anim, 0.55f);
        g_la.canUndo = false;
    }

    static int launcherInput()
    {
        int &sel = g_la.sel[g_la.page];
        const int rows = launcherRows();
        sel = std::max(0, std::min(rows - 1, sel));

        // Mouse: the line under it is chosen when it moves; a click does what is there.
        const Vector2 m = GetMousePosition();
        const bool moved = std::fabs(m.x - g_la.mouse.x) + std::fabs(m.y - g_la.mouse.y) > 0.5f && g_la.mouse.x >= 0.0f;
        const bool click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        g_la.mouse = m;
        bool over = false;
        if (click)
            for (size_t i = 0; i < g_look.tabAt.size(); ++i)
                if (CheckCollisionPointRec(m, g_look.tabAt[i]))
                {
                    launcherTurn(static_cast<int>(i));
                    return 0;
                }
        for (const Rectangle &r : g_look.tabAt)
            over |= CheckCollisionPointRec(m, r);
        int help = -1;
        for (size_t i = 0; i < g_look.helpAt.size(); ++i)
            if (CheckCollisionPointRec(m, g_look.helpAt[i]))
            {
                over = true;
                if (click)
                    help = static_cast<int>(i);
            }
        for (const Launcher::Spot &s : g_la.spots)
            if (CheckCollisionPointRec(m, s.r))
            {
                over = true;
                if (moved || click)
                    sel = s.arg;
                if (click && s.act == A_FIRE)
                    return launcherFire(s.arg);
                if (click && s.act != A_SELECT)
                    launcherChange(s.arg, s.act == A_LESS ? -1 : 1);
                break;
            }
        SetMouseCursor(over ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT);

        if (IsKeyPressed(KEY_Q) || IsKeyPressed(KEY_PAGE_UP) || anyPadPressed(GAMEPAD_BUTTON_LEFT_TRIGGER_1))
        {
            launcherTurn(g_la.page - 1);
            return 0;
        }
        if (IsKeyPressed(KEY_E) || IsKeyPressed(KEY_TAB) || IsKeyPressed(KEY_PAGE_DOWN) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_TRIGGER_1))
        {
            launcherTurn(g_la.page + 1);
            return 0;
        }
        const float ly = padAxis(GAMEPAD_AXIS_LEFT_Y), lx = padAxis(GAMEPAD_AXIS_LEFT_X);
        const int dir = IsKeyDown(KEY_UP) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_UP) || ly < -0.6f     ? -2
                        : IsKeyDown(KEY_DOWN) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_DOWN) || ly > 0.6f ? 2
                        : IsKeyDown(KEY_LEFT) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_LEFT) || lx < -0.6f ? -1
                        : IsKeyDown(KEY_RIGHT) || anyPadDown(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) || lx > 0.6f ? 1
                                                                                                        : 0;
        const double now = GetTime();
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
            g_st.repeatAt = now + 0.1;
            fire = true;
        }
        if (fire)
        {
#if defined(PS2X_ANDROID_PAGE)
            const bool beside = g_la.page == L_PLAY || g_la.page == L_ANDROID || (g_la.page == L_LANG && rows == 2);
#else
            const bool beside = g_la.page == L_PLAY || (g_la.page == L_LANG && rows == 2);
#endif
            if (beside)
                sel = std::max(0, std::min(rows - 1, sel + (dir == -1 ? -1 : dir == 1 ? 1 : 0)));
            else if (g_la.page == L_LANG && (dir == 1 || dir == -1))
                ; // a language is chosen with OK
            else if (dir == 2 || dir == -2)
                sel = (sel + dir / 2 + rows) % rows;
            else
                launcherChange(sel, dir);
        }
        if (help == 1 || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_X) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
            return launcherFire(sel);
        if (g_la.page != L_PLAY && anyPadPressed(GAMEPAD_BUTTON_MIDDLE_RIGHT)) // START plays from every page
            return 1;
        if (g_la.page == L_PLAY && anyPadPressed(GAMEPAD_BUTTON_MIDDLE_RIGHT))
            return 1;
        if (help == 0 || IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) || IsKeyPressed(KEY_C) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT))
        {
            if (g_la.page == L_PLAY)
                return 2;
            launcherTurn(L_PLAY);
        }
        return 0;
    }

    static void launcherDraw(float dark)
    {
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        ensureFonts(static_cast<int>(std::max(8.0f, std::min(H / 30.0f, W / 40.0f)) * 1.1f));
        loadSkin();
        g_ps2xButtonStyle.store(g_set.buttons == 0 ? connectedStyle() : g_set.buttons - 1, std::memory_order_relaxed);
        g_la.spots.clear();
        g_look.help = {{Btn::Circle, g_la.page == L_PLAY ? "Quit" : "Back"}, {Btn::Cross, "OK"}};
        launcherGround(W, H);
        if (g_la.page == L_PLAY)
            launcherPlayPage(W, H);
        else if (g_la.page == L_VIDEO)
            launcherVideoPage();
        else if (g_la.page == L_CONTROLS)
            launcherControlsPage();
        else if (g_la.page == L_CHEATS)
            launcherCheatsPage();
        else if (g_la.page == L_LANG)
            launcherLanguagePage();
#if defined(PS2X_ANDROID_PAGE)
        else if (g_la.page == L_ANDROID)
            launcherAndroidPage();
#endif
        else
            launcherModsPage();
        if (dark > 0.0f)
            DrawRectangle(0, 0, static_cast<int>(W), static_cast<int>(H), Color{0, 0, 0, static_cast<unsigned char>(255.0f * std::min(1.0f, dark))});
    }

    static void launcherOpen(const std::string &dir, const char *name)
    {
        load(dir);
        g_la.name = name;
        g_st.pending = g_set;
        g_st.modes = availableModes(g_set.winMode);
        g_st.page = g_la.page;
        g_st.anim = 0.55f;
        g_look = Look{kLauncherTabs, L_PAGES, 50.0f, 70, {}, {}, {}};
        SetExitKey(KEY_NULL);
        SetWindowTitle(name);
        launcherPictures();
    }

    // 1: play, 2: play after starting anew (without this page), 0: the player left.
    static int launcher(const std::string &dir, const char *name)
    {
        // Tests start the game directly, unless a file "launcher" is in their folder.
        const char *test = std::getenv("PS2X_LIVE_SNAP"), *want = std::getenv("PS2X_LAUNCHER");
        const std::string ask = std::string(test ? test : "") + "/launcher";
        if ((want && want[0] == '0') || (test && !FileExists(ask.c_str())))
            return 1;
        if (test)
            std::remove(ask.c_str());
        launcherOpen(dir, name);
        const int startedWith = g_set.ssaa;
        const int mon = GetCurrentMonitor();
        const int mh = GetMonitorHeight(mon);
        const int h = mh >= 2000 ? 1440 : mh >= 1500 ? 1080 : mh >= 1300 ? 900 : mh >= 780 ? 720 : std::max(480, mh * 9 / 10);
        ClearWindowState(FLAG_WINDOW_RESIZABLE); // made for this shape
        Settings own;
        own.resW = h * 16 / 9;
        own.resH = h;
        placeWindow(own);
        SetTargetFPS(60);
        std::fprintf(stderr, "[launcher] open %dx%d\n", own.resW, own.resH);
        int answer = 0;
        float dark = 1.0f;
        while (true)
        {
            const float dt = std::min(0.05f, GetFrameTime());
            dark = answer == 0 ? std::max(0.0f, dark - dt / 0.35f) : dark + dt / 0.3f;
            if (answer != 0 && dark > 1.1f)
                break;
            uiScript();
            languageWork();
            texturesWork();
            if (answer == 0)
                answer = launcherInput();
            if (WindowShouldClose() || (test && FileExists((std::string(test) + "/quitreq").c_str())))
            {
                if (test)
                    std::remove((std::string(test) + "/quitreq").c_str());
                answer = 2;
                break;
            }
            BeginDrawing();
            ClearBackground(BLACK);
            launcherDraw(dark);
            liveSnap(nullptr);
            EndDrawing();
        }
#if defined(PS2X_ANDROID_PAGE)
        androidStop(); // goes on where it was the next time
#endif
        SetMouseCursor(MOUSE_CURSOR_DEFAULT);
        if (g_la.title.id)
        {
            UnloadTexture(g_la.title);
            UnloadTexture(g_la.soft);
            g_la.title = g_la.soft = Texture2D{};
        }
        SetTargetFPS(0); // see PaceDisplay
        SetWindowState(FLAG_WINDOW_RESIZABLE);
        SetExitKey(KEY_ESCAPE);
        g_look = Look{kMenuTabs, 3, 33.0f, 195, {}, {}, {}};
        g_st = State{};
        std::fprintf(stderr, "[launcher] %s\n", answer == 1 ? "play" : "left");
        g_la.again = answer == 1 && ((startedWith == 1 && g_set.ssaa != 1) || texturesFresh());
#if defined(__ANDROID__)
        g_la.again = false; // an app cannot start itself anew: it counts from the next start on
#endif
        if (answer != 1 || g_la.again)
            CloseWindow();
        return g_la.again ? 2 : answer == 1 ? 1 : 0;
    }
}
