// musashi_pictures.inl - pictures of our own in place of parts the game draws (sprite hook, GS thread): the wide title and the
// button signs of other controllers. Included by game_overrides.cpp, and by the replay tool to try it on recordings.

    // Pictures of textures/menu/pictures.pak.
    constexpr uint32_t kPicTitle = 1u; // the title picture, painted on to 16:9
    constexpr uint32_t kPicSigns = 2u; // button signs of other controllers (musashi/tools/button_signs.py)
    // The game puts a button sign together from letters of its font (16 x 16): a dark disc and a small triangle, circle, square
    // or cross on it; two halves of a plate with L or R and 1, 2 or 3 on them. The last part is on top: in its place comes the
    // whole sign of the other controller, just large enough to cover the parts below.
    inline void musashiSign(const GSSpriteHookInfo &s, bool moved, GSSpriteHookResult &r, int style)
    {
        static float discX = -1.0f, discY = -1.0f, letterX = -1.0f, letterY = -1.0f;
        static bool right = false;
        if (style == 0 || !s.sprite || (s.pictures >> kPicSigns & 1u) == 0u || (s.tex0 & 0x3FFFu) != 3584u ||
            (static_cast<uint32_t>(s.tex0 >> 20) & 0x3Fu) != 0x2Cu)
            return;
        const int cell = static_cast<int>(s.v0 / 16.0f) * 8 + static_cast<int>(s.u0 / 16.0f);
        const float w = s.x1 - s.x0, h = s.y1 - s.y0;
        const auto near = [](float a, float b) { return std::fabs(a - b) < 0.6f; };
        const auto draw = [&](float cx, float cy, float cw, float ch, int col, int row, int cells)
        {
            const float ax = moved ? r.ax : 0.0f, ay = moved ? r.ay : 0.0f, sx = moved ? r.sx : 1.0f, sy = moved ? r.sy : 1.0f;
            r.picture = kPicSigns;
            r.px0 = ax + (cx - cw * 0.5f - ax) * sx;
            r.px1 = ax + (cx + cw * 0.5f - ax) * sx;
            r.py0 = ay + (cy - ch * 0.5f - ay) * sy;
            r.py1 = ay + (cy + ch * 0.5f - ay) * sy;
            row += (style - 1) * 4;
            r.pu0 = static_cast<float>(col) / 8.0f;
            r.pu1 = static_cast<float>(col + cells) / 8.0f;
            r.pv0 = static_cast<float>(row) / 8.0f;
            r.pv1 = static_cast<float>(row + 1) / 8.0f;
            r.pw = r.ph = 512.0f;
            r.plain = true;
        };
        switch (cell)
        {
        case 44: // disc
            discX = s.x0;
            discY = s.y0;
            break;
        case 45: case 46: case 47: case 48: // triangle, circle, square, cross
            if (near(discX, s.x0) && near(discY, s.y0))
                draw((s.x0 + s.x1) * 0.5f, (s.y0 + s.y1) * 0.5f, w * 1.16f, h * 1.16f, cell == 45 ? 3 : cell == 46 ? 1 : cell == 47 ? 2 : 0, 0, 1);
            break;
        case 50: case 51: // R, L
            right = cell == 50;
            letterX = s.x0;
            letterY = s.y0;
            break;
        case 52: case 53: case 54: // 1, 2, 3
            if (letterX >= 0.0f && std::fabs(s.x0 - letterX - w) < w * 0.3f && near(letterY, s.y0))
                draw((letterX + s.x1) * 0.5f, (s.y0 + s.y1) * 0.5f, (s.x1 - letterX) * 1.25f, h * 1.25f,
                     (cell == 53 ? 4 : 0) + (right ? 2 : 0), cell == 54 ? 2 : 1, 2);
            letterX = -1.0f;
            break;
        default:
            break;
        }
    }

    // The title, its menu and its memory card pages in 16:9 / 16:10: the picture over the whole width, all else in the middle.
    inline bool musashiTitlePlace(const GSSpriteHookInfo &s, GSSpriteHookResult &r, float squeeze)
    {
        if (s.reads_frame)
            return false;
        r = {256.0f, 224.0f, squeeze, 1.0f};
        const bool whole = s.x0 <= 1.0f && s.x1 >= 511.0f && s.y0 <= 1.0f && s.y1 >= 447.0f;
        if (whole && s.sprite && (static_cast<uint32_t>(s.tex0 >> 20) & 0x3Fu) <= 1u)
        {
            const float half = 256.0f * squeeze * 4.0f / 3.0f; // 16:9: exactly the frame; 16:10: a little is cut at both sides
            r.picture = kPicTitle;
            r.px0 = 256.0f - half; r.px1 = 256.0f + half;
            r.py0 = 0.0f; r.py1 = 448.0f;
            r.pu0 = r.pv0 = 0.0f; r.pu1 = r.pv1 = 1.0f;
            r.pw = 512.0f * 4.0f / 3.0f; r.ph = 448.0f;
            r.soft = true;
            return true;
        }
        // Fades and clears: columns of tiles as high as the picture.
        return !(!s.textured && s.y0 <= 0.0f && s.y1 >= 447.0f);
    }
