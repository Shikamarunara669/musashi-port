// The launcher's page Languages: English is on the American disc, the others come from the player's European one
// (SLES-53521). It is needed once: ps2xLanguageBuild (ps2x_language.cpp) makes languages.pak beside the program.
//
// Included by ps2_runtime.cpp after ps2x_setup.inl.
static std::filesystem::path ps2xLanguageFile();

namespace ps2xov
{
    static const char *const kLanguageNames[kPs2xLanguageCount] = {"English", "Français", "Deutsch", "Español", "Italiano"};

    struct LanguagePage
    {
        ps2xsetup::Work look, work;
        int have = -1; // the file is there: 1, not: 0, not looked yet: -1
        std::string wrong;
    };
    static LanguagePage g_lang;

    static bool languagesThere()
    {
        if (g_lang.have < 0)
            g_lang.have = ps2xLanguageFileGood(ps2xLanguageFile()) ? 1 : 0;
        return g_lang.have == 1;
    }
    static int languageRows() { return languagesThere() ? kPs2xLanguageCount : 2; }

    static std::filesystem::path americanDisc()
    {
        if (const char *p = std::getenv("PS2X_CD_IMAGE"); p && p[0])
            return std::filesystem::path(p);
        return ps2xsetup::imageIn(ps2xLanguageFile().parent_path());
    }

    static void languageTake(const std::filesystem::path &p)
    {
        g_lang.look.end();
        g_lang.wrong = ps2xsetup::whatIsWrong(p, true);
        if (!g_lang.wrong.empty() || g_lang.work.busy.load())
            return;
        g_lang.work.end();
        g_lang.work.done.store(false);
        g_lang.work.busy.store(true);
        std::fprintf(stderr, "[language] disc chosen\n");
        g_lang.work.thread = std::thread([p]()
                                         {
            const std::string e = ps2xLanguageBuild(americanDisc(), p, ps2xLanguageFile(), g_lang.work.at, g_lang.work.all, g_lang.work.stop);
            if (!e.empty())
                g_lang.work.fail(e);
            else
                g_lang.work.done.store(true);
            g_lang.work.busy.store(false); });
    }

    // Once per picture: what the threads found, and discs dropped on the window.
    static void languageWork()
    {
        if (IsFileDropped())
        {
            const FilePathList list = LoadDroppedFiles();
            if (list.count > 0 && !languagesThere())
            {
                if (g_la.page != L_LANG)
                    launcherTurn(L_LANG);
                languageTake(ps2xsetup::fromUtf8(list.paths[0]));
            }
            UnloadDroppedFiles(list);
        }
        static const char *const test = std::getenv("PS2X_LIVE_SNAP");
        if (test) // tests: a file "dropreq" (path) is a file dropped on the window
        {
            const std::string req = std::string(test) + "/dropreq";
            std::string path;
            if (std::ifstream in(req); in && std::getline(in, path))
            {
                in.close();
                std::remove(req.c_str());
                languageTake(ps2xsetup::fromUtf8(trim(path)));
            }
        }
        if (g_lang.look.done.exchange(false))
            languageTake(g_lang.look.found);
        else if (const std::string e = g_lang.look.takeError(); !e.empty())
            g_lang.wrong = e;
        if (const std::string e = g_lang.work.takeError(); !e.empty())
        {
            g_lang.wrong = e;
            std::fprintf(stderr, "[language] %s\n", e.c_str());
        }
        if (g_lang.work.done.exchange(false))
        {
            g_lang.work.end();
            g_lang.have = -1;
            g_la.sel[L_LANG] = g_set.language;
            g_st.anim = 0.55f;
        }
    }

    static void languageChange(int row)
    {
        if (languagesThere())
        {
            g_st.pending.language = std::max(0, std::min(kPs2xLanguageCount - 1, row));
            launcherCommit();
            g_ps2xLanguage.store(g_set.language);
            std::fprintf(stderr, "[language] %s\n", kLanguageCodes[g_set.language]);
            return;
        }
        if (g_lang.work.busy.load())
            return;
        if (row == 0)
        {
            const bool was = g_lang.look.busy.load();
            g_lang.look.end();
            if (was)
                return;
            g_lang.wrong.clear();
            g_lang.look.done.store(false);
            g_lang.look.folders.store(0);
            g_lang.look.busy.store(true);
            g_lang.look.thread = std::thread([]() { ps2xsetup::look(g_lang.look, ps2xLanguageFile().parent_path(), true); g_lang.look.busy.store(false); });
            return;
        }
        g_lang.look.end();
        std::filesystem::path p;
        if (ps2xsetup::pick(p))
            languageTake(p);
    }

    static void launcherLanguagePage()
    {
        const int sel = g_la.sel[L_LANG];
        if (languagesThere())
        {
            const Page pg = pageBegin("Languages", kPs2xLanguageCount);
            for (int i = 0; i < kPs2xLanguageCount; ++i)
            {
                const bool on = i == g_set.language;
                pageRow(pg, i, kLanguageNames[i], nullptr, i == sel, true, false, 0);
                const float y = pageRowY(pg, i), plate = pg.panel.x + pg.u * 14.9f;
                if (on)
                    tick(Vector2{plate + pg.u * 1.6f, y}, pg.u * 0.62f, pg.a);
                spot(Rectangle{pg.panel.x + pg.u * 1.6f, y - pg.rowH * 0.5f, plate - pg.panel.x + pg.u * 1.6f, pg.rowH}, A_FIRE, i);
            }
            pageEnd(pg, sel == g_set.language ? "Chosen: texts and pictures. The voices stay English" : "The game speaks this language from the next start");
            return;
        }
        const Page pg = pageBegin("Languages", 8);
        const float u = pg.u, a = pg.a, mid = pg.panel.x + pg.panel.width * 0.5f;
        const Color white = faded(Color{255, 255, 255, 255}, a), soft = faded(Color{205, 212, 226, 255}, a);
        gameText("Français, Deutsch, Español and Italiano", Vector2{mid, pg.panel.y + u * 2.9f}, u * 1.25f, 0.5f, white, true);
        gameText("are on the European disc of the game, SLES-53521. It is needed once.", Vector2{mid, pg.panel.y + u * 4.4f}, u * 0.92f, 0.5f, soft);
        const float cy = pg.panel.y + u * 7.6f;
        const bool looking = g_lang.look.busy.load();
        if (g_lang.work.busy.load())
        {
            const float part = static_cast<float>(g_lang.work.at.load()) / static_cast<float>(std::max<uint64_t>(1u, g_lang.work.all.load()));
            brassBar(Rectangle{mid - u * 12.0f, cy - u * 0.9f, u * 24.0f, u * 1.8f}, part, a);
        }
        else if (looking)
            gameText(TextFormat("Looking for the disc image: %d folders", g_lang.look.folders.load()), Vector2{mid, cy}, u, 0.5f, white, true);
        else if (g_lang.wrong.empty())
            gameText("Drop its disc image (.iso) on this window, or:", Vector2{mid, cy}, u, 0.5f, white, true);
        else
        {
            const size_t cut = std::min(g_lang.wrong.find('\n'), g_lang.wrong.size());
            const std::string lines[2] = {g_lang.wrong.substr(0, cut), cut < g_lang.wrong.size() ? g_lang.wrong.substr(cut + 1) : std::string()};
            for (int i = 0; i < 2; ++i)
                gameText(fit(lines[i], u * 0.95f, pg.panel.width - u * 4.0f).c_str(), Vector2{mid, cy + u * (static_cast<float>(i) * 1.2f - 0.6f)}, u * 0.95f, 0.5f,
                         faded(Color{255, 128, 116, 255}, a), true);
        }
        const float bw = u * 11.0f, by = pg.panel.y + u * 10.2f;
        for (int i = 0; i < 2; ++i)
        {
            const Rectangle b{mid - bw - u * 1.0f + static_cast<float>(i) * (bw + u * 2.0f), by, bw, u * 1.8f};
            button(b, i == 0 ? (looking ? "Stop" : "Find it for me") : "Choose a file", sel == i);
            spot(b, A_FIRE, i);
        }
        pageEnd(pg, sel == 0 ? (looking ? "Stop looking" : "Looks through your folders and drives") : "Opens a window to choose the .iso");
    }
}
