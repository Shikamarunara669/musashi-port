// ps2x_touch.inl - Android: the controller's buttons on the screen.
//
// They act as raylib's controller 0 (patches/raylib-android/rcore_android.c calls update() once per frame), so the game
// and the settings menu need to know nothing about them. A real controller hides them, a finger brings them back.
// The launcher and the setup take fingers as mouse clicks: the buttons stay away there (g_on).
// PS2X_TOUCH=1 draws them on a computer too, to look at.
//
// Included by ps2_runtime.cpp after ps2x_overlay_menu.inl.

namespace ps2xtouch
{
    enum Sign { S_CROSS, S_CIRCLE, S_SQUARE, S_TRIANGLE, S_UP, S_DOWN, S_LEFT, S_RIGHT, S_TEXT };
    struct Button
    {
        int id;
        Sign sign;
        const char *text;
        float x, y, r;    // in screen heights; x from the left edge, or from the right one if negative
        bool wide;        // a bar instead of a disc
    };
    static const Button kButtons[] = {
        {GAMEPAD_BUTTON_RIGHT_FACE_DOWN, S_CROSS, "", -0.300f, 0.850f, 0.082f, false},
        {GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, S_CIRCLE, "", -0.135f, 0.690f, 0.082f, false},
        {GAMEPAD_BUTTON_RIGHT_FACE_LEFT, S_SQUARE, "", -0.465f, 0.690f, 0.082f, false},
        {GAMEPAD_BUTTON_RIGHT_FACE_UP, S_TRIANGLE, "", -0.300f, 0.530f, 0.082f, false},
        {GAMEPAD_BUTTON_LEFT_FACE_UP, S_UP, "", 0.245f, 0.285f, 0.050f, false},
        {GAMEPAD_BUTTON_LEFT_FACE_DOWN, S_DOWN, "", 0.245f, 0.465f, 0.050f, false},
        {GAMEPAD_BUTTON_LEFT_FACE_LEFT, S_LEFT, "", 0.155f, 0.375f, 0.050f, false},
        {GAMEPAD_BUTTON_LEFT_FACE_RIGHT, S_RIGHT, "", 0.335f, 0.375f, 0.050f, false},
        {GAMEPAD_BUTTON_LEFT_TRIGGER_1, S_TEXT, "L1", 0.150f, 0.075f, 0.055f, true},
        {GAMEPAD_BUTTON_LEFT_TRIGGER_2, S_TEXT, "L2", 0.390f, 0.075f, 0.055f, true},
        {GAMEPAD_BUTTON_RIGHT_TRIGGER_1, S_TEXT, "R1", -0.150f, 0.075f, 0.055f, true},
        {GAMEPAD_BUTTON_RIGHT_TRIGGER_2, S_TEXT, "R2", -0.390f, 0.075f, 0.055f, true},
        {GAMEPAD_BUTTON_LEFT_THUMB, S_TEXT, "L3", 0.560f, 0.930f, 0.040f, false},
        {GAMEPAD_BUTTON_RIGHT_THUMB, S_TEXT, "R3", -0.560f, 0.930f, 0.040f, false},
        {GAMEPAD_BUTTON_MIDDLE_LEFT, S_TEXT, "SELECT", -0.680f, 0.055f, 0.036f, true},
        {GAMEPAD_BUTTON_MIDDLE_RIGHT, S_TEXT, "START", 0.680f, 0.055f, 0.036f, true},
    };
    static constexpr int kCount = static_cast<int>(sizeof(kButtons) / sizeof(kButtons[0]));
    static constexpr float kStick = 0.150f; // how far the stick goes

    static bool g_on = false;       // the game runs
    static bool g_shown = true;     // fingers, not a real controller
    static bool g_held[kCount]{};
    static int g_moveId = -1, g_lookId = -1;
    static Vector2 g_moveFrom{}, g_moveAt{}, g_lookFrom{}, g_lookAt{};

    static Vector2 middle(const Button &b)
    {
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        // Narrow screens (4:3 tablets): everything a little smaller, so left and right do not meet.
        const float k = std::min(1.0f, W / H / 1.7f);
        return {b.x < 0.0f ? W + b.x * H * k : b.x * H * k, b.y < 0.2f ? b.y * H * k : H - (1.0f - b.y) * H * k};
    }
    static float size() { return static_cast<float>(GetScreenHeight()) * std::min(1.0f, static_cast<float>(GetScreenWidth()) / static_cast<float>(GetScreenHeight()) / 1.7f); }

    static float distance(const Button &b, Vector2 p)
    {
        const Vector2 m = middle(b);
        const float r = b.r * size(), dx = std::fabs(p.x - m.x) - (b.wide ? r * 0.9f : 0.0f), dy = p.y - m.y;
        return std::sqrt(std::max(0.0f, dx) * std::max(0.0f, dx) + dy * dy) / r;
    }

    // Fingers in, a controller out. 0: a real controller (or nothing) is in charge.
    static int update(int fingers, const Vector2 *at, const int *ids, char *buttons, float *axes, int realPad)
    {
        if (fingers > 0)
            g_shown = true;
        else if (realPad)
            g_shown = false;
        if (!g_on || !g_shown)
        {
            g_moveId = g_lookId = -1;
            std::fill(std::begin(g_held), std::end(g_held), false);
            return 0;
        }
        const float H = size(), half = static_cast<float>(GetScreenWidth()) * 0.5f;
        std::fill(std::begin(g_held), std::end(g_held), false);
        bool move = false, look = false;
        for (int i = 0; i < std::min(fingers, 8); ++i)
        {
            const Vector2 p = at[i];
            if (ids[i] == g_moveId || ids[i] == g_lookId) // stays a stick until it is lifted
            {
                (ids[i] == g_moveId ? move : look) = true;
                (ids[i] == g_moveId ? g_moveAt : g_lookAt) = p;
                continue;
            }
            bool hit = false;
            for (int b = 0; b < kCount; ++b) // two at once between two face buttons, as with a thumb
                if (distance(kButtons[b], p) < (b < 4 ? 1.12f : 1.25f))
                    hit = g_held[b] = true;
            if (hit)
                continue;
            if (p.x < half && g_moveId < 0 && p.y > static_cast<float>(GetScreenHeight()) * 0.25f)
            {
                g_moveId = ids[i];
                g_moveFrom = g_moveAt = p;
                move = true;
            }
            else if (p.x >= half && g_lookId < 0)
            {
                g_lookId = ids[i];
                g_lookFrom = g_lookAt = p;
                look = true;
            }
        }
        if (!move)
            g_moveId = -1;
        if (!look)
            g_lookId = -1;
        const auto stick = [&](bool on, Vector2 &from, Vector2 now, float reach, float *out)
        {
            out[0] = out[1] = 0.0f;
            if (!on)
                return;
            float dx = now.x - from.x, dy = now.y - from.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d > reach) // the stick follows a finger that went too far
            {
                from.x += dx * (1.0f - reach / d);
                from.y += dy * (1.0f - reach / d);
                dx *= reach / d;
                dy *= reach / d;
            }
            if (d > reach * 0.12f)
            {
                out[0] = dx / reach;
                out[1] = dy / reach;
            }
        };
        stick(move, g_moveFrom, g_moveAt, kStick * H * 0.8f, axes);
        stick(look, g_lookFrom, g_lookAt, kStick * H, axes + 2);
        axes[4] = axes[5] = -1.0f;
        for (int b = 0; b < kCount; ++b)
            buttons[kButtons[b].id] = g_held[b] ? 1 : 0;
#if defined(__ANDROID__)
        if (IsKeyDown(KEY_BACK)) // the phone's own "back": our menu
            buttons[GAMEPAD_BUTTON_MIDDLE_LEFT] = 1;
#endif
        return 1;
    }

    static void draw()
    {
        static const bool look = []() { const char *v = std::getenv("PS2X_TOUCH"); return v && v[0] == '1'; }();
#if defined(__ANDROID__)
        if (!g_shown)
            return;
#else
        if (!look)
            return;
#endif
        (void)look;
        const float H = size();
        const auto shade = [](float a, bool held) { return Color{255, 255, 255, static_cast<unsigned char>(255.0f * (held ? std::min(1.0f, a * 2.2f) : a))}; };
        const float line = std::max(2.0f, H * 0.0055f);
        for (int b = 0; b < kCount; ++b)
        {
            const Button &k = kButtons[b];
            const Vector2 m = middle(k);
            const float r = k.r * H;
            const bool held = g_held[b];
            const Color in = held ? Color{255, 255, 255, 90} : Color{10, 14, 24, 80}, ring = shade(0.38f, held), ink = shade(0.62f, held);
            if (k.wide)
            {
                const Rectangle box{m.x - r * 1.9f, m.y - r, r * 3.8f, r * 2.0f};
                DrawRectangleRounded(box, 1.0f, 12, in);
                DrawRectangleRoundedLinesEx(box, 1.0f, 12, line * 0.7f, ring);
            }
            else
            {
                DrawCircleV(m, r, in);
                DrawRing(m, r - line * 0.7f, r, 0.0f, 360.0f, 48, ring);
            }
            const float s = r * 0.42f;
            switch (k.sign)
            {
            case S_CROSS:
                DrawLineEx({m.x - s, m.y - s}, {m.x + s, m.y + s}, line, ink);
                DrawLineEx({m.x - s, m.y + s}, {m.x + s, m.y - s}, line, ink);
                break;
            case S_CIRCLE:
                DrawRing(m, s * 1.12f - line, s * 1.12f, 0.0f, 360.0f, 40, ink);
                break;
            case S_SQUARE:
                DrawRectangleLinesEx({m.x - s, m.y - s, s * 2.0f, s * 2.0f}, line, ink);
                break;
            case S_TRIANGLE:
            {
                const Vector2 a{m.x, m.y - s * 1.2f}, c{m.x + s * 1.15f, m.y + s * 0.8f}, d{m.x - s * 1.15f, m.y + s * 0.8f};
                DrawLineEx(a, c, line, ink);
                DrawLineEx(c, d, line, ink);
                DrawLineEx(d, a, line, ink);
                break;
            }
            case S_UP:
            case S_DOWN:
            case S_LEFT:
            case S_RIGHT:
                DrawPoly(m, 3, s * 1.1f, k.sign == S_UP ? -90.0f : k.sign == S_DOWN ? 90.0f : k.sign == S_LEFT ? 180.0f : 0.0f, ink);
                break;
            default:
            {
                const float px = r * (k.wide ? 0.95f : 0.85f);
                const Vector2 t = MeasureTextEx(GetFontDefault(), k.text, px, px * 0.1f);
                DrawTextEx(GetFontDefault(), k.text, {m.x - t.x * 0.5f, m.y - t.y * 0.5f}, px, px * 0.1f, ink);
            }
            }
        }
        // The stick: where the finger put it, faint in its place otherwise.
        const bool on = g_moveId >= 0;
        const Vector2 base = on ? g_moveFrom : Vector2{0.245f * H, static_cast<float>(GetScreenHeight()) - 0.215f * H};
        const float r = kStick * H * 0.8f;
        DrawCircleV(base, r, Color{10, 14, 24, 60});
        DrawRing(base, r - line * 0.7f, r, 0.0f, 360.0f, 56, shade(0.30f, on));
        Vector2 d{on ? g_moveAt.x - g_moveFrom.x : 0.0f, on ? g_moveAt.y - g_moveFrom.y : 0.0f};
        const float l = std::sqrt(d.x * d.x + d.y * d.y);
        if (l > r)
            d = {d.x * r / l, d.y * r / l};
        DrawCircleV({base.x + d.x, base.y + d.y}, r * 0.45f, shade(0.28f, on));
    }
}

#if defined(__ANDROID__)
extern "C" int (*ps2xTouchPad)(int fingers, const Vector2 *at, const int *ids, char *buttons, float *axes, int realPad); // rcore_android.c
#endif
static void ps2xTouchStart()
{
    ps2xtouch::g_on = true;
#if defined(__ANDROID__)
    ps2xTouchPad = &ps2xtouch::update;
#endif
}
