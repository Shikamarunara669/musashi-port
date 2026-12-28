// ps2x_textures.inl - "HD textures" without a pack: the player gives one that lies on this computer (chosen, or dropped on the
// launcher) and it is put into <dir>/textures. Taken: a .zip that is only packed, not compressed, or the file new.pak itself with
// its companions (new.pak.more, before.pak, before.pak.more) beside it. Nothing is downloaded: packs are made from the game's art.
// Included by ps2_runtime.cpp after ps2x_setup.inl.

namespace ps2xov
{
    struct TextureWork
    {
        std::thread thread;
        std::atomic<bool> busy{false}, stop{false}, done{false};
        std::atomic<uint64_t> at{0}, all{1};
        std::mutex lock;
        std::string error;
        bool fresh = false; // installed in this run: the graphics engine has to start anew
        ~TextureWork()
        {
            stop.store(true);
            if (thread.joinable())
                thread.join();
        }
    };
    static TextureWork g_tex;

    struct TexturePart
    {
        std::filesystem::path from;
        std::string name;
        uint64_t offset, size;
    };

    // What is in the pack. Empty text: fine.
    static std::string textureParts(const std::filesystem::path &p, std::vector<TexturePart> &out)
    {
        namespace fs = std::filesystem;
        static const char *const kNames[4] = {"new.pak.more", "before.pak", "before.pak.more", "new.pak"}; // the one that switches it on comes last
        std::error_code ec;
        const std::string ext = ps2xsetup::upper(ps2xsetup::utf8(p.extension()));
        if (ext != ".ZIP")
        {
            const fs::path dir = fs::is_directory(p, ec) ? p : p.parent_path();
            for (const char *n : kNames)
                if (const auto size = fs::file_size(dir / n, ec); !ec)
                    out.push_back({dir / n, n, 0, size});
            return !out.empty() && out.back().name == "new.pak" ? "" : "Choose the texture pack: a .zip or the file new.pak";
        }
        std::ifstream in(p, std::ios::binary);
        const uint64_t size = fs::file_size(p, ec);
        const auto le = [](const uint8_t *b, int n) { uint64_t v = 0; for (int i = n; i-- > 0;) v = v << 8 | b[i]; return v; };
        const uint64_t tail = std::min<uint64_t>(size, 66000u);
        std::vector<uint8_t> end(tail), list;
        in.seekg(static_cast<std::streamoff>(size - tail));
        in.read(reinterpret_cast<char *>(end.data()), static_cast<std::streamsize>(tail));
        size_t e = tail;
        for (size_t i = tail >= 22 ? tail - 21 : 0; i-- > 0;)
            if (le(&end[i], 4) == 0x06054b50u) { e = i; break; }
        if (!in || e == tail)
            return "That .zip is not complete";
        const uint64_t count = le(&end[e + 10], 2), bytes = le(&end[e + 12], 4), where = le(&end[e + 16], 4);
        if (where + bytes > size || bytes > (1u << 20))
            return "That .zip cannot be read. Unpack it and choose new.pak";
        list.resize(bytes);
        in.seekg(static_cast<std::streamoff>(where));
        in.read(reinterpret_cast<char *>(list.data()), static_cast<std::streamsize>(bytes));
        std::vector<TexturePart> found;
        for (uint64_t i = 0, k = 0; i < count && k + 46 <= bytes; ++i)
        {
            const uint8_t *h = &list[k];
            const uint64_t nl = le(h + 28, 2), step = 46 + nl + le(h + 30, 2) + le(h + 32, 2);
            if (le(h, 4) != 0x02014b50u || k + step > bytes)
                break;
            std::string name(reinterpret_cast<const char *>(h + 46), nl);
            name = name.substr(name.find_last_of("/\\") + 1);
            for (const char *n : kNames)
                if (name == n)
                {
                    uint8_t local[30] = {};
                    const uint64_t at = le(h + 42, 4), len = le(h + 24, 4);
                    if (le(h + 10, 2) != 0 || len == 0xFFFFFFFFu || at == 0xFFFFFFFFu)
                        return "That .zip is compressed. Unpack it and choose new.pak";
                    in.seekg(static_cast<std::streamoff>(at));
                    in.read(reinterpret_cast<char *>(local), 30);
                    const uint64_t data = at + 30 + le(local + 26, 2) + le(local + 28, 2);
                    if (!in || le(local, 4) != 0x04034b50u || data + len > size)
                        return "That .zip is not complete";
                    found.push_back({p, n, data, len});
                }
            k += step;
        }
        for (const char *n : kNames)
            for (const TexturePart &t : found)
                if (t.name == n)
                    out.push_back(t);
        return !out.empty() && out.back().name == "new.pak" ? "" : "There is no texture pack in that .zip";
    }

    static void texturesTake(const std::filesystem::path &p, const std::string &dir)
    {
        namespace fs = std::filesystem;
        if (g_tex.busy.load())
            return;
        if (g_tex.thread.joinable())
            g_tex.thread.join();
        std::vector<TexturePart> parts;
        const std::string bad = textureParts(p, parts);
        {
            std::lock_guard<std::mutex> l(g_tex.lock);
            g_tex.error = bad;
        }
        if (!bad.empty())
            return;
        uint64_t all = 0;
        for (const TexturePart &t : parts)
            all += t.size;
        g_tex.at.store(0);
        g_tex.all.store(std::max<uint64_t>(1u, all));
        g_tex.stop.store(false);
        g_tex.busy.store(true);
        g_tex.thread = std::thread([parts, all, to = ps2xsetup::fromUtf8(dir.empty() ? "." : dir) / "textures"]()
        {
            std::error_code ec;
            fs::create_directories(to, ec);
            std::string bad;
            if (const fs::space_info s = fs::space(to, ec); !ec && s.available < all + (64u << 20))
                bad = TextFormat("Not enough space: %.1f GB are needed", static_cast<double>(all) / 1e9);
            std::vector<char> block(8u << 20);
            for (const TexturePart &t : parts)
            {
                if (!bad.empty())
                    break;
                if (fs::equivalent(t.from, to / t.name, ec)) // it lies there already
                    continue;
                const fs::path part = to / (t.name + ".part");
                std::ifstream in(t.from, std::ios::binary);
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                in.seekg(static_cast<std::streamoff>(t.offset));
                uint64_t left = t.size;
                while (left > 0 && in && out && !g_tex.stop.load())
                {
                    const uint64_t n = std::min<uint64_t>(block.size(), left);
                    in.read(block.data(), static_cast<std::streamsize>(n));
                    out.write(block.data(), in.gcount());
                    left -= static_cast<uint64_t>(in.gcount());
                    g_tex.at.fetch_add(n);
                }
                out.close();
                if (left > 0 || !out)
                {
                    bad = g_tex.stop.load() ? "Stopped" : "The texture pack could not be copied";
                    fs::remove(part, ec);
                    break;
                }
                fs::rename(part, to / t.name, ec);
                if (ec)
                    bad = "The texture pack could not be put in place";
            }
            std::fprintf(stderr, "[textures] %s\n", bad.empty() ? "installed" : bad.c_str());
            if (!bad.empty())
            {
                std::lock_guard<std::mutex> l(g_tex.lock);
                g_tex.error = bad;
            }
            else
                g_tex.done.store(true);
            g_tex.busy.store(false);
        });
    }

    static std::string textureDir() { const size_t cut = g_path.find_last_of("/\\"); return cut == std::string::npos ? std::string() : g_path.substr(0, cut); }

    // "HD textures" was pressed and there is no pack.
    static void texturesAsk()
    {
        if (g_tex.busy.load())
            return;
#if defined(__ANDROID__)
        if (!ps2xAndroidStorageAllowed())
            return ps2xAndroidAskStorage(); // the player presses again afterwards
        std::error_code ec;
        // Download and its folders ("Musashi for Android" from the launcher on the computer).
        std::filesystem::recursive_directory_iterator at("/storage/emulated/0/Download", std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && at != end; at.increment(ec))
        {
            const auto &e = *at;
            if (at.depth() >= 1)
                at.disable_recursion_pending();
            const std::string name = ps2xsetup::upper(ps2xsetup::utf8(e.path().filename()));
            std::vector<TexturePart> parts;
            if ((name == "NEW.PAK" || (name.size() > 4 && name.substr(name.size() - 4) == ".ZIP")) && textureParts(e.path(), parts).empty())
                return texturesTake(e.path(), textureDir());
        }
        std::lock_guard<std::mutex> l(g_tex.lock);
        g_tex.error = "Copy the texture pack into the folder Download first";
#else
        std::filesystem::path p;
        if (ps2xsetup::pick(p, true))
            texturesTake(p, textureDir());
#endif
    }

    // Once per picture of the launcher.
    static void texturesWork()
    {
        if (g_la.page != L_LANG && IsFileDropped())
        {
            const FilePathList list = LoadDroppedFiles();
            if (list.count > 0)
                texturesTake(ps2xsetup::fromUtf8(list.paths[0]), textureDir());
            UnloadDroppedFiles(list);
        }
        if (const char *test = std::getenv("PS2X_LIVE_SNAP")) // tests: a file "texreq" (path) is a file dropped on the launcher
        {
            const std::string req = std::string(test) + "/texreq";
            std::string path;
            if (std::ifstream in(req); in && std::getline(in, path))
            {
                in.close();
                std::remove(req.c_str());
                texturesTake(ps2xsetup::fromUtf8(trim(path)), textureDir());
            }
        }
        if (g_tex.done.exchange(false))
        {
            g_tex.fresh = true;
            g_ps2xPgsTexturePack = textureDir() + "/textures/new.pak";
            g_st.pending.newTex = true;
            launcherCommit();
        }
    }
    static bool texturesFresh() { return g_tex.fresh; }
    // What stands in the row while there is no pack, and the line of help below.
    static const char *texturesState()
    {
        if (!g_tex.busy.load())
            return nullptr;
        static char t[16];
        std::snprintf(t, sizeof(t), "%d%%", static_cast<int>(100u * g_tex.at.load() / g_tex.all.load()));
        return t;
    }
    static std::string texturesHint()
    {
        std::lock_guard<std::mutex> l(g_tex.lock);
        return g_tex.busy.load() ? "Installing the texture pack" : !g_tex.error.empty() ? g_tex.error : "OK: choose a texture pack (.zip) on this computer";
    }
}
