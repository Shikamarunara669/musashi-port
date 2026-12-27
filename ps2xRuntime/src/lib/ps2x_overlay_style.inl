// ps2x_overlay_style.inl - the look of the settings menu: the game's own letters, frames, plates and hand.
//
// Included by ps2x_overlay_menu.inl inside namespace ps2xov, after its fonts. The pictures are made on the player's
// computer from the player's disc (musashi/tools/menu_assets.py) and lie beside the texture pack in textures/menu:
// font.png + font.txt, sheet.png, icons.png. Without them the same pages appear in plain shapes and the built-in font.

    static const Color kInk{24, 14, 10, 255};
    static const Color kRed{255, 62, 66, 255};
    static const Color kTanL{240, 184, 136, 245}, kTanR{218, 202, 140, 245};
    static const Color kViolet{160, 142, 214, 245}, kViolet2{134, 122, 196, 245};
    static const Color kRoseL{214, 96, 120, 250}, kRoseR{168, 72, 116, 250};
    static const Color kNavyTop{72, 96, 136, 226}, kNavyLow{38, 52, 84, 232};

    struct Skin
    {
        bool tried = false;
        Texture2D sheet{}, icons{};
        Font font{};
        Shader letters{};    // draws the letters from their distance fields
        int spread = 0;      // atlas pixels between "far outside" and "far inside"; 0 = plain letters
    };
    static Skin g_skin;

    // Where the menu's pictures are: beside the texture pack, or in textures/menu beside the settings file without one.
    static std::string menuArtDir()
    {
        if (const char *v = std::getenv("PS2X_MENU_ART"))
            return v;
        if (!g_ps2xPgsTexturePack.empty())
            return g_ps2xPgsTexturePack.substr(0, g_ps2xPgsTexturePack.find_last_of("/\\") + 1) + "menu";
        const size_t cut = g_path.find_last_of("/\\");
        return cut == std::string::npos ? std::string() : g_path.substr(0, cut) + "/textures/menu";
    }

    // Draws a picture whose alpha is the distance to the edge of the shape (spread: atlas pixels from far outside to far
    // inside) with one output pixel of soft edge at every size.
    static Shader fieldShader(int spread, float edge)
    {
        return LoadShaderFromMemory(nullptr, TextFormat(
            "#version 330\nin vec2 fragTexCoord; in vec4 fragColor; uniform sampler2D texture0; out vec4 finalColor;\n"
            "void main() { vec2 s = vec2(textureSize(texture0, 0)); vec2 g = fwidth(fragTexCoord * s);\n"
            "float d = (texture(texture0, fragTexCoord).a - %.3f) * %d.0 / max(max(g.x, g.y), 0.001);\n"
            "finalColor = vec4(fragColor.rgb, fragColor.a * clamp(d + 0.5, 0.0, 1.0)); }\n", static_cast<double>(edge), spread));
    }

    static void loadSkin()
    {
        if (g_skin.tried)
            return;
        g_skin.tried = true;
        const std::string dir = menuArtDir();
        if (dir.empty() || !FileExists((dir + "/font.png").c_str()))
            return;
        const auto picture = [&](const char *name)
        {
            Image im = LoadImage((dir + "/" + name).c_str());
            Texture2D t{};
            if (im.data)
            {
                ImageAlphaPremultiply(&im); // no dark or bright rims when it is made smaller
                t = LoadTextureFromImage(im);
                GenTextureMipmaps(&t);
                SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
                SetTextureWrap(t, TEXTURE_WRAP_CLAMP);
                UnloadImage(im);
            }
            return t;
        };
        g_skin.sheet = picture("sheet.png");
        g_skin.icons = picture("icons.png");
        if (FileExists((dir + "/signs.png").c_str()))
        {
            g_signs = LoadTexture((dir + "/signs.png").c_str());
            GenTextureMipmaps(&g_signs);
            SetTextureFilter(g_signs, TEXTURE_FILTER_TRILINEAR);
        }
        FILE *f = std::fopen((dir + "/font.txt").c_str(), "r");
        if (!f)
            return;
        std::vector<Rectangle> recs;
        std::vector<GlyphInfo> glyphs;
        int size = 0, c = 0, x = 0, y = 0, w = 0, h = 0, ox = 0, oy = 0, adv = 0;
        if (std::fscanf(f, "%d", &size) == 1)
        {
            if (std::fscanf(f, " sdf %d", &g_skin.spread) != 1)
                g_skin.spread = 0;
            while (std::fscanf(f, "%d %d %d %d %d %d %d %d", &c, &x, &y, &w, &h, &ox, &oy, &adv) == 8)
            {
                recs.push_back(Rectangle{static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h)});
                GlyphInfo g{};
                g.value = c;
                g.offsetX = ox;
                g.offsetY = oy;
                g.advanceX = adv;
                glyphs.push_back(g);
            }
        }
        std::fclose(f);
        Image im = LoadImage((dir + "/font.png").c_str());
        if (size > 0 && !glyphs.empty() && im.data)
        {
            Font &fo = g_skin.font;
            fo.baseSize = size;
            fo.glyphCount = static_cast<int>(glyphs.size());
            fo.glyphPadding = 0;
            fo.texture = LoadTextureFromImage(im);
            if (g_skin.spread > 0)
            {
                SetTextureFilter(fo.texture, TEXTURE_FILTER_BILINEAR);
                g_skin.letters = fieldShader(g_skin.spread, 0.516f); // strokes a touch lighter than traced: the menu's text is larger than the game's
            }
            else
            {
                GenTextureMipmaps(&fo.texture);
                SetTextureFilter(fo.texture, TEXTURE_FILTER_TRILINEAR);
            }
            fo.recs = static_cast<Rectangle *>(MemAlloc(static_cast<unsigned>(recs.size() * sizeof(Rectangle))));
            fo.glyphs = static_cast<GlyphInfo *>(MemAlloc(static_cast<unsigned>(glyphs.size() * sizeof(GlyphInfo))));
            std::memcpy(fo.recs, recs.data(), recs.size() * sizeof(Rectangle));
            std::memcpy(fo.glyphs, glyphs.data(), glyphs.size() * sizeof(GlyphInfo));
        }
        if (im.data)
            UnloadImage(im);
        std::fprintf(stderr, "[settings] menu in the game's style: sheet %d icons %d letters %d\n", g_skin.sheet.width, g_skin.icons.width,
                     g_skin.font.glyphCount);
    }

    static Font menuFont() { return g_skin.font.glyphCount > 0 ? g_skin.font : g_fonts.body; }
    static const char *tr(const char *t); // ps2x_translations.inl
    static Vector2 textSize(const char *t, float sz) { return MeasureTextEx(menuFont(), tr(t), sz, 0.0f); }

    // align: 0 left, 0.5 middle, 1 right of p.x; p.y is the middle of the line.
    static void gameText(const char *t, Vector2 p, float sz, float align, Color c, bool shadow = false)
    {
        t = tr(t);
        const Vector2 m = textSize(t, sz);
        const Vector2 at{p.x - m.x * align, p.y - m.y * 0.5f};
        const bool field = g_skin.spread > 0 && g_skin.font.glyphCount > 0;
        if (field)
            BeginShaderMode(g_skin.letters);
        if (shadow)
            DrawTextEx(menuFont(), t, Vector2{at.x + sz * 0.05f, at.y + sz * 0.07f}, sz, 0.0f, Color{0, 0, 0, static_cast<unsigned char>(c.a * 0.6f)});
        DrawTextEx(menuFont(), t, at, sz, 0.0f, c);
        if (field)
            EndShaderMode();
    }

    // ---- shapes. A path runs clockwise around a rounded rectangle.
    struct PathPoint
    {
        float x, y, nx, ny, s; // outward direction, length from the start
    };
    static std::vector<PathPoint> roundPath(Rectangle r, float radius)
    {
        radius = std::min(radius, std::min(r.width, r.height) * 0.5f);
        std::vector<PathPoint> p;
        const float cx[4] = {r.x + r.width - radius, r.x + r.width - radius, r.x + radius, r.x + radius};
        const float cy[4] = {r.y + radius, r.y + r.height - radius, r.y + r.height - radius, r.y + radius};
        const int n = 14;
        for (int k = 0; k < 4; ++k)
            for (int i = 0; i <= n; ++i)
            {
                const float a = (static_cast<float>(k) - 1.0f + static_cast<float>(i) / n) * 1.5707963f;
                p.push_back(PathPoint{cx[k] + std::cos(a) * radius, cy[k] + std::sin(a) * radius, std::cos(a), std::sin(a), 0.0f});
            }
        p.push_back(p.front());
        for (size_t i = 1; i < p.size(); ++i)
            p[i].s = p[i - 1].s + std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
        return p;
    }

    static Color mix(Color a, Color b, float t)
    {
        const auto m = [t](unsigned char x, unsigned char y) { return static_cast<unsigned char>(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t); };
        return Color{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), m(a.a, b.a)};
    }

    static void fillRound(Rectangle r, float radius, Color from, Color to, bool sideways)
    {
        const std::vector<PathPoint> p = roundPath(r, radius);
        const auto vertex = [&](float x, float y)
        {
            const float t = sideways ? (x - r.x) / r.width : (y - r.y) / r.height;
            const Color c = mix(from, to, std::min(1.0f, std::max(0.0f, t)));
            rlColor4ub(c.r, c.g, c.b, c.a);
            rlVertex2f(x, y);
        };
        rlCheckRenderBatchLimit(static_cast<int>(p.size()) * 3);
        rlBegin(RL_TRIANGLES);
        for (size_t i = 1; i < p.size(); ++i)
        {
            vertex(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
            vertex(p[i].x, p[i].y);
            vertex(p[i - 1].x, p[i - 1].y);
        }
        rlEnd();
    }

    // A band of the game's sheet (pixels v0..v1, outer edge first, length 512 pixels) laid along the path.
    static void band(const std::vector<PathPoint> &p, float v0, float v1, float out, float in, float opacity, float longer = 1.6f)
    {
        const Texture2D &t = g_skin.sheet;
        const float total = p.back().s, tile = 512.0f * (out + in) / (v1 - v0) * longer;
        const float stretched = total / std::max(1.0f, std::round(total / tile)); // whole pieces only
        const unsigned char a = static_cast<unsigned char>(255.0f * opacity);
        rlDrawRenderBatchActive();
        BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
        rlSetTexture(t.id);
        for (size_t i = 1; i < p.size(); ++i)
        {
            float s = p[i - 1].s;
            const float end = p[i].s;
            while (s < end - 1e-3f)
            {
                const float base = std::floor(s / stretched + 1e-4f) * stretched;
                const float next = std::min(end, base + stretched);
                const auto at = [&](float q, float side, float u, float v)
                {
                    const float k = (q - p[i - 1].s) / (end - p[i - 1].s);
                    const float nx = p[i - 1].nx + (p[i].nx - p[i - 1].nx) * k, ny = p[i - 1].ny + (p[i].ny - p[i - 1].ny) * k;
                    rlTexCoord2f(u, v);
                    rlVertex2f(p[i - 1].x + (p[i].x - p[i - 1].x) * k + nx * side, p[i - 1].y + (p[i].y - p[i - 1].y) * k + ny * side);
                };
                const float u0 = (1.5f + 509.0f * (s - base) / stretched) / t.width, u1 = (1.5f + 509.0f * (next - base) / stretched) / t.width;
                rlCheckRenderBatchLimit(4);
                rlSetTexture(t.id);
                rlBegin(RL_QUADS);
                rlColor4ub(a, a, a, a);
                at(s, out, u0, v0 / t.height);
                at(s, -in, u0, v1 / t.height);
                at(next, -in, u1, v1 / t.height);
                at(next, out, u1, v0 / t.height);
                rlEnd();
                s = next;
            }
        }
        rlSetTexture(0);
        EndBlendMode();
    }

    static void piece(const Texture2D &t, Rectangle src, Rectangle dst, float opacity)
    {
        const unsigned char a = static_cast<unsigned char>(255.0f * opacity);
        BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
        DrawTexturePro(t, src, dst, Vector2{0.0f, 0.0f}, 0.0f, Color{a, a, a, a});
        EndBlendMode();
    }

    static Color faded(Color c, float a) { return Color{c.r, c.g, c.b, static_cast<unsigned char>(static_cast<float>(c.a) * a)}; }

    static void shadowOf(Rectangle r, float radius, float u, float a)
    {
        fillRound(Rectangle{r.x + u * 0.28f, r.y + u * 0.34f, r.width, r.height}, radius, Color{8, 4, 10, static_cast<unsigned char>(110 * a)},
                  Color{8, 4, 10, static_cast<unsigned char>(110 * a)}, false);
    }

    // Round plate with a copper rim.
    static void pill(Rectangle r, float u, Color l, Color rgt, float a, float corner = 0.0f)
    {
        const float rad = corner > 0.0f ? corner : r.height * 0.5f;
        shadowOf(r, rad, u * 0.55f, a);
        fillRound(r, rad, faded(l, a), faded(rgt, a), true);
        if (g_skin.sheet.id)
            band(roundPath(r, rad), 322.0f, 380.0f, u * 0.12f, u * 0.12f, a, 4.0f);
        else
            DrawRectangleRoundedLinesEx(r, 1.0f, 12, std::max(1.5f, u * 0.1f), faded(Color{226, 116, 58, 255}, a));
    }

    static void keyTag(const char *t, Rectangle r, float fs)
    {
        DrawRectangleRounded(r, 0.5f, 8, Color{58, 50, 56, 255});
        gameText(t, Vector2{r.x + r.width * 0.5f, r.y + r.height * 0.5f}, fs, 0.5f, Color{255, 255, 255, 255});
    }

    static void hand(Vector2 tip, float h, float a) // the finger tip
    {
        if (g_skin.icons.id)
            piece(g_skin.icons, Rectangle{643.0f, 392.0f, 122.0f, 112.0f}, Rectangle{tip.x - h * 122.0f / 112.0f, tip.y - h * 0.46f, h * 122.0f / 112.0f, h}, a);
        else
            DrawTriangle(Vector2{tip.x - h, tip.y - h * 0.35f}, Vector2{tip.x - h, tip.y + h * 0.35f}, tip, faded(kCream, a));
    }

    static void sideArrow(Vector2 c, float h, bool right, float a)
    {
        if (g_skin.icons.id)
            piece(g_skin.icons, right ? Rectangle{904.0f, 386.0f, 104.0f, 122.0f} : Rectangle{774.0f, 386.0f, 90.0f, 122.0f},
                  Rectangle{c.x - h * 0.4f, c.y - h * 0.5f, h * (right ? 104.0f : 90.0f) / 122.0f, h}, a);
        else
            arrow(c, h * 0.5f, right, faded(kOrange, a));
    }

    // ---- pages
    // What stands around the lines of a page: the in-game menu's own, or the launcher's (ps2x_launcher.inl).
    struct Hint
    {
        Btn b;
        const char *t;
    };
    struct Look
    {
        const char *const *tabs;
        int count;
        float width;             // of the panel, in text lines
        unsigned char dim;       // how dark the picture behind gets
        std::vector<Hint> help;  // from right to left; empty: the in-game menu's
        std::vector<Rectangle> tabAt, helpAt; // where they were drawn, for the mouse
        bool turns = true;                    // L1 and R1 go from page to page
    };
    static const char *const kMenuTabs[3] = {"Display", "Cheats", "Mods"};
    static Look g_look{kMenuTabs, 3, 33.0f, 195, {}, {}, {}};

    // The names of the pages between L1 and R1.
    static void drawTabs(Rectangle tabs, float u, float a, int current)
    {
        const float fs = u * 1.02f;
        shadowOf(tabs, tabs.height * 0.5f, u, a);
        fillRound(tabs, tabs.height * 0.5f, faded(kTanL, a), faded(kTanR, a), true);
        if (g_skin.sheet.id)
            band(roundPath(tabs, tabs.height * 0.5f), 770.0f, 829.0f, u * 0.2f, u * 0.2f, a);
        else
            DrawRectangleRoundedLinesEx(tabs, 1.0f, 12, std::max(1.5f, u * 0.14f), faded(Color{236, 140, 64, 255}, a));
        const float ty = tabs.y + tabs.height * 0.5f;
        if (g_look.turns)
        {
        sideArrow(Vector2{tabs.x - u * 0.35f, ty}, u * 1.7f, false, a);
        sideArrow(Vector2{tabs.x + tabs.width + u * 0.25f, ty}, u * 1.7f, true, a);
        if (!signCell(0, 1, 2, Vector2{tabs.x + u * 1.8f, ty}, u * 1.25f, a))
            keyTag("L1", Rectangle{tabs.x + u * 0.95f, ty - u * 0.5f, u * 1.7f, u * 1.0f}, u * 0.8f);
        if (!signCell(2, 1, 2, Vector2{tabs.x + tabs.width - u * 1.8f, ty}, u * 1.25f, a))
            keyTag("R1", Rectangle{tabs.x + tabs.width - u * 2.65f, ty - u * 0.5f, u * 1.7f, u * 1.0f}, u * 0.8f);
        }
        float free = tabs.width - u * 6.2f;
        for (int i = 0; i < g_look.count; ++i)
            free -= textSize(g_look.tabs[i], fs).x;
        const float gap = free / static_cast<float>(g_look.count + 1);
        float x = tabs.x + u * 3.1f + gap;
        g_look.tabAt.clear();
        for (int i = 0; i < g_look.count; ++i)
        {
            const bool on = current == i;
            const float w = textSize(g_look.tabs[i], fs).x;
            gameText(g_look.tabs[i], Vector2{x, ty}, fs, 0.0f, on ? faded(kInk, a) : Color{24, 14, 10, static_cast<unsigned char>(125 * a)});
            if (on)
                DrawRectangleRec(Rectangle{x, ty + u * 0.52f, w, std::max(1.5f, u * 0.09f)}, faded(Color{190, 30, 34, 255}, a));
            g_look.tabAt.push_back(Rectangle{x - gap * 0.5f, tabs.y, w + gap, tabs.height});
            x += w + gap;
        }
    }

    struct Page
    {
        float u, a, rowH, top;
        Rectangle panel;
    };
    static float pageRowY(const Page &p, int row) { return p.top + p.rowH * (static_cast<float>(row) + 0.5f); }

    static Page pageBegin(const char *title, int rows)
    {
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        const float u = std::max(8.0f, std::min(H / 30.0f, W / 40.0f)); // base unit (one text line)
        ensureFonts(static_cast<int>(u * 1.1f));
        loadSkin();
        g_st.anim = std::min(1.0f, g_st.anim + GetFrameTime() * 6.0f);
        Page p{};
        p.u = u;
        const float e = 1.0f - g_st.anim;
        p.a = 1.0f - e * e;
        p.rowH = u * std::min(1.52f, 18.8f / static_cast<float>(std::max(1, rows)));
        const float pw = std::min(W * 0.9f, u * g_look.width);
        const float ph = std::min(u * 24.1f, u * 2.2f + p.rowH * static_cast<float>(rows) + u * 3.1f);
        const float bottom = H * 0.5f + u * 11.9f;
        DrawRectangle(0, 0, static_cast<int>(W), static_cast<int>(H), Color{26, 12, 24, static_cast<unsigned char>(g_look.dim * p.a)});
        p.panel = Rectangle{(W - pw) * 0.5f, H * 0.5f - u * 12.3f + (u * 24.1f - ph) * 0.42f - e * e * u * 1.2f, pw, ph};
        (void)bottom;
        p.top = p.panel.y + u * 2.0f;
        const float radius = u * 2.2f;
        shadowOf(p.panel, radius, u * 1.4f, p.a);
        fillRound(p.panel, radius, faded(kNavyTop, p.a), faded(kNavyLow, p.a), false);
        if (g_skin.sheet.id)
            band(roundPath(p.panel, radius), 770.0f, 829.0f, u * 0.32f, u * 0.32f, p.a);
        else
            DrawRectangleRoundedLinesEx(p.panel, 2.0f * radius / std::min(pw, ph), 12, std::max(2.0f, u * 0.2f), faded(Color{236, 140, 64, 255}, p.a));

        // Name of the page at the left, the two pages with L1 and R1 at the right, both over the frame.
        const float fs = u * 1.02f;
        const Rectangle name{p.panel.x + u * 1.2f, p.panel.y - u * 1.15f, u * 8.2f, u * 2.2f};
        shadowOf(name, name.height * 0.5f, u, p.a);
        fillRound(name, name.height * 0.5f, faded(kTanL, p.a), faded(kTanR, p.a), true);
        if (g_skin.sheet.id)
            band(roundPath(name, name.height * 0.5f), 386.0f, 447.0f, u * 0.36f, u * 0.16f, p.a, 1.15f);
        else
            DrawRectangleRoundedLinesEx(name, 1.0f, 12, std::max(1.5f, u * 0.14f), faded(Color{226, 116, 58, 255}, p.a));
        gameText(title, Vector2{name.x + name.width * 0.5f, name.y + name.height * 0.5f}, fs, 0.5f, faded(kInk, p.a));

        const float tw = g_look.count > 2 ? pw - u * 12.4f : u * 15.6f;
        drawTabs(Rectangle{p.panel.x + pw - tw - u * 1.6f, p.panel.y - u * 1.15f, tw, u * 2.2f}, u, p.a, g_st.page);
        return p;
    }

    // light: 0 white, 1 red (switched on), -1: white, red while selected.
    static void pageRow(const Page &p, int row, const char *label, const char *value, bool selected, bool enabled, bool changed, int light = -1)
    {
        const float u = p.u, y = pageRowY(p, row), fs = u * 0.95f;
        const float nudge = selected ? std::sin(static_cast<float>(GetTime()) * 5.0f) * u * 0.08f : 0.0f;
        const Rectangle plate{p.panel.x + u * 3.3f, y - u * 0.6f, u * 11.6f, u * 1.2f};
        pill(plate, u, selected ? kRoseL : kTanL, selected ? kRoseR : kTanR, enabled ? p.a : p.a * 0.75f);
        gameText(label, Vector2{plate.x + plate.width * 0.5f, y}, std::min(fs, fs * (plate.width - u * 1.1f) / std::max(1.0f, textSize(label, fs).x)), 0.5f, faded(selected ? Color{255, 255, 255, 255} : kInk, enabled ? p.a : p.a * 0.7f));
        if (selected)
            hand(Vector2{plate.x + u * 0.1f + nudge, y}, u * 1.55f, p.a);
        if (!value)
            return;
        const float cx = (plate.x + plate.width + p.panel.x + p.panel.width) * 0.5f;
        const float w = textSize(value, fs).x;
        const bool red = light == 1 || (light < 0 && selected);
        gameText(value, Vector2{cx, y}, fs, 0.5f, faded(!enabled ? kGrey : red ? kRed : Color{255, 255, 255, 255}, p.a), true);
        if (changed) // not applied yet
            DrawCircleV(Vector2{cx + w * 0.5f + u * 0.45f, y - u * 0.3f}, u * 0.17f, faded(kOrange, p.a));
        if (enabled && selected)
        {
            sideArrow(Vector2{cx - std::max(w * 0.5f, u * 3.0f) - u * 1.3f - nudge, y}, u * 1.15f, false, p.a);
            sideArrow(Vector2{cx + std::max(w * 0.5f, u * 3.0f) + u * 1.2f + nudge, y}, u * 1.15f, true, p.a);
        }
    }

    static void button(Rectangle r, const char *t, bool selected)
    {
        const float u = r.height / 1.7f, a = g_st.anim;
        pill(Rectangle{r.x, r.y + u * 0.15f, r.width, u * 1.4f}, u, selected ? kRoseL : kViolet, selected ? kRoseR : kViolet2, a);
        gameText(t, Vector2{r.x + r.width * 0.5f, r.y + u * 0.85f}, std::min(u, u * (r.width - u * 1.4f) / std::max(1.0f, textSize(t, u).x)), 0.5f, selected ? Color{255, 255, 255, 255} : kInk);
        if (selected)
            hand(Vector2{r.x + u * 0.1f + std::sin(static_cast<float>(GetTime()) * 5.0f) * u * 0.08f, r.y + u * 0.85f}, u * 1.55f, a);
    }

    // The help bar with the hint for the selected line, and what the buttons do.
    static void pageEnd(const Page &p, const char *hint)
    {
        const float u = p.u, H = static_cast<float>(GetScreenHeight());
        const float y = std::min(H - u * 2.4f, std::max(H * 0.5f + u * 12.5f, p.panel.y + p.panel.height + u * 0.7f));
        const Rectangle bar{p.panel.x + u * 1.0f, y, p.panel.width - u * 2.0f, u * 1.75f};
        shadowOf(bar, u * 0.4f, u, p.a);
        if (g_skin.sheet.id)
        {
            // Dark box with brass ends: ends as they are, the middle as long as needed.
            const float k = bar.height / 96.0f, e = 60.0f;
            piece(g_skin.sheet, Rectangle{512.0f, 928.0f, e, 96.0f}, Rectangle{bar.x, bar.y, e * k, bar.height}, p.a);
            piece(g_skin.sheet, Rectangle{512.0f + e, 928.0f, 256.0f - 2.0f * e, 96.0f}, Rectangle{bar.x + e * k, bar.y, bar.width - 2.0f * e * k, bar.height}, p.a);
            piece(g_skin.sheet, Rectangle{768.0f - e, 928.0f, e, 96.0f}, Rectangle{bar.x + bar.width - e * k, bar.y, e * k, bar.height}, p.a);
            DrawRectangleRounded(Rectangle{bar.x + 50.0f * k, bar.y + 9.0f * k, bar.width - 100.0f * k, 78.0f * k}, 0.25f, 6, Color{10, 8, 10, static_cast<unsigned char>(150 * p.a)});
        }
        else
        {
            DrawRectangleRounded(bar, 0.3f, 8, Color{12, 8, 10, static_cast<unsigned char>(235 * p.a)});
            DrawRectangleRoundedLinesEx(bar, 0.3f, 8, 2.0f, faded(Color{236, 140, 64, 255}, p.a));
        }
        const Rectangle help{bar.x - u * 0.6f, bar.y - u * 1.0f, u * 4.1f, u * 1.55f};
        if (g_skin.sheet.id)
            piece(g_skin.sheet, Rectangle{512.0f, 768.0f, 226.0f, 128.0f}, help, p.a);
        else
            DrawRectangleRounded(help, 0.2f, 6, faded(Color{136, 200, 226, 255}, p.a));
        gameText("Help", Vector2{help.x + help.width * 0.5f, help.y + help.height * 0.5f}, u * 1.0f, 0.5f, faded(kInk, p.a));

        const float fs = u * 0.88f, cy = bar.y + bar.height * 0.5f;
        float x = bar.x + bar.width - u * 1.4f;
        static const std::vector<Hint> kMenu{{Btn::Circle, "Back"}, {Btn::Triangle, "Apply"}, {Btn::Cross, "OK"}};
        g_look.helpAt.clear();
        for (const Hint &h : g_look.help.empty() ? kMenu : g_look.help)
        {
            if (g_look.help.empty() && g_st.page >= 1 && h.b == Btn::Triangle)
                continue;
            const float right = x;
            gameText(h.t, Vector2{x, cy}, fs, 1.0f, faded(Color{255, 255, 255, 255}, p.a));
            x -= textSize(h.t, fs).x + u * 0.7f;
            buttonIcon(Vector2{x, cy}, u * 0.48f, h.b);
            g_look.helpAt.push_back(Rectangle{x - u * 0.6f, bar.y, right - x + u * 0.8f, bar.height});
            x -= u * 0.95f;
        }
        const float left = help.x + help.width + u * 0.5f;
        float hs = u * 0.95f;
        const float w = textSize(hint, hs).x;
        if (w > x - left)
            hs *= (x - left) / w;
        gameText(hint, Vector2{(left + x) * 0.5f, cy}, hs, 0.5f, faded(Color{255, 255, 255, 255}, p.a));
    }
