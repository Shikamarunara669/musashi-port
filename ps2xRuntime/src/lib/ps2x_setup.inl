// ps2x_setup.inl - the first start: the player gives the disc image (dropped on the window, chosen, or found by itself),
// and everything the game needs is put in place from it, with the game's own "Now Loading" running along the bar.
//
// The program holds the translated game code already, so nothing is compiled here. What it needs from the player:
//   <dir>/<image>.iso            read while playing (linked if it is on the same drive, copied otherwise)
//   <dir>/disc/...               the game's program, its sound and card modules, unpacked and checked one by one
//   <dir>/disc/mc0, mc1          memory cards (never touched if they are there)
//
// Included by ps2_runtime.cpp after ps2x_launcher.inl. textures/menu/loading.png: musashi/tools/loading_art.py.

#include <condition_variable>
#include <deque>
#include <unordered_set>
#include <utility>
#include <filesystem>

#if defined(__ANDROID__)
std::string ps2xAndroidFiles(); // ps2_android_runtime.cpp
bool ps2xAndroidStorageAllowed();
void ps2xAndroidAskStorage();
#endif
#if defined(_WIN32)
bool ps2xPickDiscImage(void *window, std::filesystem::path &out, bool textures);  // ps2x_windows_launch.cpp
std::vector<std::filesystem::path> ps2xSearchRoots();
#endif

#if defined(PS2X_GAME_LIBRARY)
#include "ps2x_builder.inl" // makes the game library on the player's computer
#endif

namespace ps2xsetup
{
    namespace fs = std::filesystem;

    struct NeededFile
    {
        const char *name;
        uint32_t size, crc;
    };
    // Musashi: Samurai Legend, SLUS-20983: what the port opens as files. The rest is read from the image.
    static const char *const kProgram = "SLUS_209.83";
    static const char *const kImageName = "Musashi - Samurai Legend (USA).iso";
    static const NeededFile kFiles[] = {
        {"SLUS_209.83", 2983364u, 0xa89ba77cu},
        {"SYSTEM.CNF", 57u, 0xcd92d25au},
        {"MODULES/CDVDSTM.IRX", 33521u, 0x54382cd7u},
        {"MODULES/IOPRP300.IMG", 278305u, 0x8ed7c1fdu},
        {"MODULES/IOPSOUND.IRX", 151773u, 0x692c7448u},
        {"MODULES/LIBSD.IRX", 28661u, 0xb0a0f759u},
        {"MODULES/MCMAN.IRX", 96181u, 0xcd43a5e0u},
        {"MODULES/MCSERV.IRX", 7385u, 0xfa15980cu},
        {"MODULES/PADMAN.IRX", 45797u, 0x26fcc575u},
        {"MODULES/SIO2MAN.IRX", 6641u, 0x31b4d2acu},
        {"BIN/MC/GAMCPY.ICO", 110136u, 0xac8bb942u},
        {"BIN/MC/GAMDEL.ICO", 110136u, 0x0b4c5eb5u},
        {"BIN/MC/GAMNOL.ICO", 129448u, 0xec474f6fu},
        {"BIN/MC/SYSCPY.ICO", 82248u, 0xde4d6d84u},
        {"BIN/MC/SYSDEL.ICO", 82248u, 0x40c26a13u},
        {"BIN/MC/SYSNOL.ICO", 82248u, 0x29714a3au},
    };
    static constexpr int kFileCount = static_cast<int>(sizeof(kFiles) / sizeof(kFiles[0]));

    static uint32_t crc32(const uint8_t *p, size_t n)
    {
        static const std::vector<uint32_t> table = []()
        {
            std::vector<uint32_t> t(256);
            for (uint32_t i = 0; i < 256u; ++i)
            {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                    c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                t[i] = c;
            }
            return t;
        }();
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i)
            c = table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
        return ~c;
    }

    static std::string utf8(const fs::path &p)
    {
        const std::u8string s = p.u8string();
        return std::string(s.begin(), s.end());
    }
    static fs::path fromUtf8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }

    static std::string upper(std::string s)
    {
        for (char &c : s)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    }

    // ---- the image: ISO 9660, sectors of 2048 bytes
    class Disc
    {
    public:
        bool open(const fs::path &p)
        {
            m_in.open(p, std::ios::binary);
            std::vector<uint8_t> pvd;
            if (!m_in || !bytes(16u * 2048u, 2048u, pvd) || pvd[0] != 1u || std::memcmp(&pvd[1], "CD001", 5) != 0)
                return false;
            m_root = {le32(&pvd[156 + 2]), le32(&pvd[156 + 10])};
            return true;
        }
        bool find(const std::string &path, uint32_t &sector, uint32_t &size)
        {
            Place at = m_root;
            size_t from = 0;
            while (from <= path.size())
            {
                const size_t slash = std::min(path.find('/', from), path.size());
                if (!entry(at, path.substr(from, slash - from), at))
                    return false;
                from = slash + 1;
            }
            sector = at.sector;
            size = at.size;
            return true;
        }
        bool bytes(uint64_t offset, uint32_t size, std::vector<uint8_t> &out)
        {
            out.resize(size);
            m_in.clear();
            m_in.seekg(static_cast<std::streamoff>(offset));
            m_in.read(reinterpret_cast<char *>(out.data()), size);
            return static_cast<uint32_t>(m_in.gcount()) == size;
        }
        bool file(const std::string &path, std::vector<uint8_t> &out, uint32_t most = 64u << 20)
        {
            uint32_t sector = 0, size = 0;
            return find(path, sector, size) && size <= most && bytes(uint64_t(sector) * 2048u, size, out);
        }

    private:
        struct Place
        {
            uint32_t sector = 0, size = 0;
        };
        static uint32_t le32(const uint8_t *p) { return p[0] | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
        bool entry(Place dir, const std::string &name, Place &found)
        {
            std::vector<uint8_t> d;
            if (dir.size > (8u << 20) || !bytes(uint64_t(dir.sector) * 2048u, dir.size, d))
                return false;
            for (size_t i = 0; i + 33 < d.size();)
            {
                const uint32_t len = d[i], n = d[i + 32];
                if (len == 0) // the rest of the sector is empty
                {
                    i = (i / 2048u + 1u) * 2048u;
                    continue;
                }
                if (i + 33 + n > d.size())
                    return false;
                std::string s(reinterpret_cast<const char *>(&d[i + 33]), n);
                s = upper(s.substr(0, s.find(';')));
                if (s == name)
                {
                    found = {le32(&d[i + 2]), le32(&d[i + 10])};
                    return true;
                }
                i += len;
            }
            return false;
        }
        std::ifstream m_in;
        Place m_root;
    };

    static const char *const kEuropeProgram = "SLES_535.21"; // the European version, for its languages (ps2x_languages.inl)
    static constexpr uint32_t kEuropeSize = 3021636u;

    // Empty: this is the right disc. Otherwise what is wrong with it.
    static std::string whatIsWrong(const fs::path &p, bool europe = false)
    {
        const char *const program = europe ? kEuropeProgram : kProgram;
        std::error_code ec;
        const std::string ext = upper(utf8(p.extension()));
        if (fs::is_directory(p, ec))
            return "That is a folder. Drop the disc image itself.";
        if (ext == ".ZIP" || ext == ".7Z" || ext == ".RAR" || ext == ".GZ")
            return "That is an archive. Unpack it first,\nthen drop the .iso that was inside.";
        if (ext == ".CSO" || ext == ".CHD" || ext == ".ZSO")
            return "That image is compressed. It has to be a plain .iso.";
        Disc disc;
        if (!disc.open(p))
            return "That is not a PS2 disc image (.iso).";
        std::vector<uint8_t> cnf;
        if (!disc.file("SYSTEM.CNF", cnf, 4096u))
            return "That image is not from a PS2 game.";
        const std::string text = upper(std::string(cnf.begin(), cnf.end()));
        if (text.find(program) != std::string::npos)
        {
            uint32_t sector = 0, size = 0;
            if (!disc.find(program, sector, size) || size != (europe ? kEuropeSize : kFiles[0].size))
                return "The game's program in that image\nis not the original one.";
            return "";
        }
        const size_t at = text.find('\\');
        std::string id = at == std::string::npos ? "" : text.substr(at + 1, 11);
        if (id.size() == 11 && id[4] == '_')
        {
            id[4] = '-';
            id.erase(8, 1);
        }
        return "That is another disc" + (id.empty() ? std::string() : " (" + id + ")") +
               (europe ? ".\nIt has to be the European one, SLES-53521." : ".\nIt has to be the American one, SLUS-20983.");
    }

    static bool isImage(const fs::path &p)
    {
        return upper(utf8(p.extension())) == ".ISO" && utf8(p.filename()).rfind("._", 0) != 0;
    }

    // The image beside the program: the one with our name, or any other of the right game.
    static fs::path imageIn(const fs::path &dir)
    {
        std::error_code ec;
        if (fs::is_regular_file(dir / kImageName, ec))
            return dir / kImageName;
        for (const auto &e : fs::directory_iterator(dir, ec))
            if (isImage(e.path()) && whatIsWrong(e.path()).empty())
                return e.path();
        return {};
    }

    static bool ready(const fs::path &dir, fs::path &image)
    {
        std::error_code ec;
        image = imageIn(dir);
        for (const NeededFile &f : kFiles)
            if (fs::file_size(dir / "disc" / f.name, ec) != f.size || ec)
                return false;
#if defined(PS2X_GAME_LIBRARY) && !defined(__ANDROID__)
        if (!fs::is_regular_file(ps2xbuild::gameFile(dir), ec))
            return false;
#endif
        return !image.empty();
    }

    // ---- the work, on its own thread
    struct Work
    {
        std::thread thread;
        std::atomic<bool> stop{false}, busy{false}, done{false};
        std::atomic<uint64_t> at{0}, all{1}, size{1};
        std::atomic<int> stage{0}; // 0 reading the image, 1 unpacking, 2 all there
        std::atomic<int> folders{0};
        std::mutex lock;
        std::string error, detail;
        fs::path found;

        void end()
        {
            stop.store(true);
            if (thread.joinable())
                thread.join();
            stop.store(false);
            busy.store(false);
        }
        void fail(const std::string &e)
        {
            std::lock_guard<std::mutex> l(lock);
            error = e;
        }
        std::string takeError()
        {
            std::lock_guard<std::mutex> l(lock);
            return std::exchange(error, std::string());
        }
    };

    static bool putFile(const fs::path &to, const std::vector<uint8_t> &data)
    {
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        const fs::path part = fs::path(to).concat(".part");
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            out.flush();
            if (!out)
                return false;
        }
        fs::rename(part, to, ec);
        return !ec;
    }

    static void install(Work &w, fs::path from, fs::path dir)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        const uint64_t size = fs::file_size(from, ec);
        if (ec)
            return w.fail("The disc image cannot be opened.");
        uint64_t small = 0;
        for (const NeededFile &f : kFiles)
            small += f.size;
        w.at.store(0);
        w.size.store(size);
        const uint64_t disc = size + small * 8u; // small files cost more than their size
#if defined(PS2X_GAME_LIBRARY) && !defined(__ANDROID__)
        const uint64_t all = fs::is_regular_file(ps2xbuild::gameFile(dir), ec) ? disc : disc * 14u; // building takes by far the longest
#else
        const uint64_t all = disc;
#endif
        w.all.store(all);
        w.stage.store(0);

        // The image: already here, a second name for it (same drive: no space, no time), or a copy.
        const fs::path parent = fs::weakly_canonical(from.parent_path(), ec);
        const bool here = parent == fs::weakly_canonical(dir, ec);
        const fs::path to = here ? from : dir / kImageName, part = fs::path(to).concat(".part");
        bool copy = false;
        if (!here)
        {
            fs::remove(part, ec);
            fs::create_hard_link(from, part, ec);
            copy = static_cast<bool>(ec);
        }
        if (copy)
        {
            const fs::space_info space = fs::space(dir, ec);
            if (!ec && space.available < size + (64u << 20))
                return w.fail(TextFormat("Not enough space: %.1f GB are needed here.", static_cast<double>(size) / 1e9));
        }
        std::fprintf(stderr, "[setup] image: %s\n", here ? "already here" : copy ? "copied" : "linked");
        {
            // Read once from start to end in every case: a damaged image shows now and not in the middle of the game.
            std::ifstream in(from, std::ios::binary);
            std::ofstream out;
            if (copy)
                out.open(part, std::ios::binary | std::ios::trunc);
            std::vector<char> block(8u << 20);
            uint64_t got = 0;
            while (got < size && !w.stop.load())
            {
                const uint64_t n = std::min<uint64_t>(block.size(), size - got);
                in.read(block.data(), static_cast<std::streamsize>(n));
                if (static_cast<uint64_t>(in.gcount()) != n)
                    break;
                if (copy && !out.write(block.data(), static_cast<std::streamsize>(n)))
                    break;
                got += n;
                w.at.store(got);
            }
            if (copy)
                out.close();
            const bool bad = got < size || (copy && !out);
            if (bad)
            {
                if (!here)
                    fs::remove(part, ec);
                if (!w.stop.load())
                    w.fail(copy && in ? "Writing failed. Is the drive full?" : "The disc image is damaged:\na part of it cannot be read.");
                return;
            }
        }
        // Whatever goes wrong from here on, no half-good image stays behind.
        struct Undo
        {
            fs::path p;
            ~Undo()
            {
                std::error_code e;
                if (!p.empty())
                    fs::remove(p, e);
            }
        } undo{here ? fs::path() : part};
        w.stage.store(1);
        uint64_t at = size;
        {
        Disc disc;
        if (!disc.open(here ? to : part))
            return w.fail("The disc image cannot be opened.");
        for (const NeededFile &f : kFiles)
        {
            if (w.stop.load())
                return;
            {
                std::lock_guard<std::mutex> l(w.lock);
                w.detail = f.name;
            }
            std::vector<uint8_t> data;
            if (!disc.file(f.name, data) || data.size() != f.size || crc32(data.data(), data.size()) != f.crc)
                return w.fail(std::string("The disc image is damaged or changed:\n") + f.name);
            if (!putFile(dir / "disc" / f.name, data))
                return w.fail(std::string("Could not write ") + f.name + ". Is the folder write-protected?");
            at += uint64_t(f.size) * 8u;
            w.at.store(at);
        }
        }
        fs::create_directories(dir / "disc" / "mc0", ec);
        fs::create_directories(dir / "disc" / "mc1", ec);
        if (!here)
        {
            fs::rename(part, to, ec);
            if (ec)
                return w.fail("The disc image could not be put in place.");
            undo.p.clear();
        }
#if defined(PS2X_GAME_LIBRARY) && !defined(__ANDROID__)
        if (all != disc)
        {
            w.stage.store(3);
            const std::string bad = ps2xbuild::build(to, dir, w.stop, [&](double part, const std::string &what)
            {
                w.at.store(disc + static_cast<uint64_t>(static_cast<double>(all - disc) * part));
                std::lock_guard<std::mutex> l(w.lock);
                w.detail = what;
            });
            if (w.stop.load())
                return;
            if (!bad.empty())
                return w.fail(bad);
        }
#endif
        fs::path image;
        if (!ready(dir, image))
            return w.fail("Something is still missing. Please try again.");
        w.at.store(w.all.load());
        w.stage.store(2);
        w.done.store(true);
        std::fprintf(stderr, "[setup] done: %d files checked\n", kFileCount);
    }

    // Looks for the image in the likely places first, then a few folders deep on every drive.
    static void look(Work &w, fs::path dir, bool europe = false)
    {
        std::vector<fs::path> roots{dir, dir.parent_path()};
#if defined(_WIN32)
        for (const fs::path &p : ps2xSearchRoots())
            roots.push_back(p);
#elif defined(__ANDROID__)
        for (const char *p : {"/storage/emulated/0/Download", "/storage/emulated/0/Documents", "/storage/emulated/0", "/storage"})
            roots.push_back(p);
#else
        if (const char *home = std::getenv("HOME"))
            for (const char *sub : {"Downloads", "Desktop", "Documents", ""})
                roots.push_back(fs::path(home) / sub);
        for (const char *p : {"/Volumes", "/media", "/run/media", "/mnt"})
            roots.push_back(p);
#endif
        static const std::vector<std::string> kSkip = {"WINDOWS", "PROGRAM FILES", "PROGRAM FILES (X86)", "PROGRAMDATA", "APPDATA", "$RECYCLE.BIN",
                                                       "SYSTEM VOLUME INFORMATION", "NODE_MODULES", "LIBRARY", "PROC", "SYS"};
        std::unordered_set<std::string> seen;
        for (const fs::path &root : roots)
        {
            std::deque<std::pair<fs::path, int>> next{{root, 0}};
            while (!next.empty() && !w.stop.load())
            {
                const auto [at, deep] = next.front();
                next.pop_front();
                if (!seen.insert(utf8(at)).second)
                    continue;
                w.folders.fetch_add(1);
                std::error_code ec;
                fs::directory_iterator it(at, fs::directory_options::skip_permission_denied, ec), end;
                for (; !ec && it != end && !w.stop.load(); it.increment(ec))
                {
                    std::error_code e2;
                    const fs::path &p = it->path();
                    const std::string name = upper(utf8(p.filename()));
                    if (it->is_directory(e2))
                    {
                        if (deep < 4 && !it->is_symlink(e2) && !name.empty() && name[0] != '.' && std::find(kSkip.begin(), kSkip.end(), name) == kSkip.end())
                            next.push_back({p, deep + 1});
                    }
                    else if (isImage(p) && it->file_size(e2) > (256u << 20) && !e2 && whatIsWrong(p, europe).empty())
                    {
                        std::lock_guard<std::mutex> l(w.lock);
                        w.found = p;
                        w.done.store(true);
                        return;
                    }
                }
            }
        }
        if (!w.stop.load())
#if defined(__ANDROID__)
            w.fail("Not found on this device.\nCopy the .iso into the folder Download and look again.");
#else
            w.fail("Not found on this computer.\nDrop the .iso here or choose it.");
#endif
    }

    static bool pick(fs::path &out, bool textures = false)
    {
#if defined(_WIN32)
        return ps2xPickDiscImage(GetWindowHandle(), out, textures);
#elif defined(__ANDROID__)
        (void)out, (void)textures; // the search finds it, once it may look
        ps2xAndroidAskStorage();
        return false;
#else
#if defined(__APPLE__)
        FILE *f = popen(textures ? "osascript -e 'POSIX path of (choose file with prompt \"HD textures (.zip or new.pak)\")' 2>/dev/null"
                                 : "osascript -e 'POSIX path of (choose file with prompt \"Musashi: Samurai Legend, disc image (.iso)\")' 2>/dev/null", "r");
#else
        FILE *f = popen(textures ? "zenity --file-selection --title='HD textures (.zip or new.pak)' --file-filter='*.zip *.ZIP *.pak' 2>/dev/null || kdialog --getopenfilename \"$HOME\" '*.zip *.ZIP *.pak' 2>/dev/null"
                                 : "zenity --file-selection --title='Musashi: Samurai Legend, disc image (.iso)' --file-filter='*.iso *.ISO' 2>/dev/null || kdialog --getopenfilename \"$HOME\" '*.iso *.ISO' 2>/dev/null", "r");
#endif
        if (!f)
            return false;
        char line[4096] = {};
        const bool ok = std::fgets(line, sizeof(line), f) != nullptr;
        pclose(f);
        line[std::strcspn(line, "\r\n")] = 0;
        out = fromUtf8(line);
        return ok && line[0] != 0;
#endif
    }
}

namespace ps2xov
{
    static const char *const kSetupTabs[3] = {"1  Disc", "2  Install", "3  Ready"};

#if defined(__ANDROID__)
    static const char *const kDropHere = "Copy the disc image into Download", *const kChoose = "Allow access";
#else
    static const char *const kDropHere = "Drop the disc image here", *const kChoose = "Choose a file";
#endif
    struct SetupPage
    {
        std::filesystem::path dir, image;
        std::string wrong, name, size;
        int step = 0, sel = 0;
        ps2xsetup::Work look, work;
        float shown = 0.0f; // the bar follows the work, never faster than the eye
        double began = 0.0;
        Texture2D runner{};
        Shader shape{};
    };

    // The game's loading picture: pose 0..8, or the words (9). The color runs from pale gold to red as in the game.
    static void loadingShape(const SetupPage &s, int what, Rectangle to, bool mirrored, float a)
    {
        if (s.runner.id == 0)
            return;
        const float W = static_cast<float>(s.runner.width), H = static_cast<float>(s.runner.height);
        const Rectangle src = what < 9 ? Rectangle{static_cast<float>(what % 3) * 576.0f, static_cast<float>(what / 3) * 352.0f, 576.0f, 352.0f}
                                       : Rectangle{0.0f, 1056.0f, 1728.0f, 224.0f};
        float u0 = (src.x + 1.0f) / W, u1 = (src.x + src.width - 1.0f) / W;
        const float v0 = (src.y + 1.0f) / H, v1 = (src.y + src.height - 1.0f) / H;
        if (mirrored)
            std::swap(u0, u1);
        const Color top = what < 9 ? Color{255, 208, 130, 255} : Color{236, 84, 54, 255}, low = what < 9 ? Color{222, 74, 52, 255} : Color{198, 44, 34, 255};
        const unsigned char al = static_cast<unsigned char>(255.0f * a);
        BeginShaderMode(s.shape);
        rlSetTexture(s.runner.id);
        rlBegin(RL_QUADS);
        rlColor4ub(top.r, top.g, top.b, al);
        rlTexCoord2f(u0, v0);
        rlVertex2f(to.x, to.y);
        rlColor4ub(low.r, low.g, low.b, al);
        rlTexCoord2f(u0, v1);
        rlVertex2f(to.x, to.y + to.height);
        rlTexCoord2f(u1, v1);
        rlVertex2f(to.x + to.width, to.y + to.height);
        rlColor4ub(top.r, top.g, top.b, al);
        rlTexCoord2f(u1, v0);
        rlVertex2f(to.x + to.width, to.y);
        rlEnd();
        rlSetTexture(0);
        EndShaderMode();
    }
    static int loadingPose() { return static_cast<int>(GetTime() * 20.0) % 9; } // as fast as in the game: 3 of 60 each

    static void brassBar(Rectangle bar, float part, float a)
    {
        const float k = bar.height / 96.0f, e = 60.0f;
        if (g_skin.sheet.id)
        {
            piece(g_skin.sheet, Rectangle{512.0f, 928.0f, e, 96.0f}, Rectangle{bar.x, bar.y, e * k, bar.height}, a);
            piece(g_skin.sheet, Rectangle{512.0f + e, 928.0f, 256.0f - 2.0f * e, 96.0f}, Rectangle{bar.x + e * k, bar.y, bar.width - 2.0f * e * k, bar.height}, a);
            piece(g_skin.sheet, Rectangle{768.0f - e, 928.0f, e, 96.0f}, Rectangle{bar.x + bar.width - e * k, bar.y, e * k, bar.height}, a);
        }
        else
            DrawRectangleRounded(bar, 0.3f, 8, faded(Color{12, 8, 10, 235}, a));
        const Rectangle in{bar.x + 54.0f * k, bar.y + 13.0f * k, (bar.width - 108.0f * k) * std::max(0.0f, std::min(1.0f, part)), bar.height - 26.0f * k};
        if (in.width < 2.0f)
            return;
        const float r = std::min(in.height * 0.28f, in.width * 0.5f);
        fillRound(in, r, faded(Color{190, 40, 36, 255}, a), faded(mix(Color{190, 40, 36, 255}, Color{255, 192, 104, 255}, std::min(1.0f, 0.35f + part)), a), true);
        fillRound(Rectangle{in.x + r * 0.5f, in.y + in.height * 0.1f, std::max(1.0f, in.width - r), in.height * 0.3f}, in.height * 0.12f, faded(Color{255, 240, 210, 90}, a), faded(Color{255, 240, 210, 20}, a), false);
    }

    static void tick(Vector2 c, float r, float a)
    {
        DrawCircleV(c, r, faded(Color{66, 150, 78, 255}, a));
        DrawLineEx(Vector2{c.x - r * 0.45f, c.y + r * 0.02f}, Vector2{c.x - r * 0.1f, c.y + r * 0.4f}, r * 0.26f, faded(Color{255, 255, 255, 255}, a));
        DrawLineEx(Vector2{c.x - r * 0.12f, c.y + r * 0.4f}, Vector2{c.x + r * 0.5f, c.y - r * 0.38f}, r * 0.26f, faded(Color{255, 255, 255, 255}, a));
    }

    static void discIcon(Vector2 c, float r, float a, bool good)
    {
        DrawCircleV(Vector2{c.x + r * 0.05f, c.y + r * 0.07f}, r, Color{0, 0, 0, static_cast<unsigned char>(90.0f * a)});
        DrawCircleV(c, r, faded(good ? Color{188, 198, 226, 255} : Color{120, 132, 168, 255}, a));
        const float turn = good ? static_cast<float>(GetTime()) * 40.0f : 20.0f;
        for (int i = 0; i < 2; ++i)
            DrawCircleSector(c, r * 0.97f, turn + 180.0f * static_cast<float>(i), turn + 180.0f * static_cast<float>(i) + 46.0f, 20, Color{255, 255, 255, static_cast<unsigned char>(70.0f * a)});
        DrawRing(c, r * 0.93f, r, 0.0f, 360.0f, 64, faded(Color{236, 150, 78, 255}, a));
        DrawCircleV(c, r * 0.36f, faded(Color{236, 150, 78, 255}, a));
        DrawCircleV(c, r * 0.3f, faded(Color{38, 52, 84, 255}, a));
        DrawCircleV(c, r * 0.14f, faded(Color{16, 20, 34, 255}, a));
    }

    // Longest text that fits, cut in the middle: paths keep their start and their end.
    static std::string fit(const std::string &t, float fs, float w)
    {
        if (textSize(t.c_str(), fs).x <= w)
            return t;
        for (size_t keep = t.size(); keep > 8; --keep)
        {
            const std::string s = t.substr(0, keep / 3) + "..." + t.substr(t.size() - (keep - keep / 3));
            if (textSize(s.c_str(), fs).x <= w)
                return s;
        }
        return "...";
    }

    static void setupTake(SetupPage &s, const std::filesystem::path &p)
    {
        s.look.end();
        s.wrong = ps2xsetup::whatIsWrong(p);
        s.image.clear();
        if (!s.wrong.empty())
        {
            s.sel = 0;
            return;
        }
        std::error_code ec;
        s.image = p;
        s.name = ps2xsetup::utf8(p);
        std::replace(s.name.begin(), s.name.end(), char(92), char(47)); // the game's letters have a Yen sign for the backslash
        s.size = TextFormat("American version, SLUS-20983, %.1f GB", static_cast<double>(std::filesystem::file_size(p, ec)) / 1e9);
        s.sel = 2;
        std::fprintf(stderr, "[setup] disc chosen\n");
    }

    static void setupInstall(SetupPage &s)
    {
        if (s.image.empty())
            return;
        s.look.end();
        s.work.end();
        s.work.done.store(false);
        s.work.at.store(0);
        s.work.busy.store(true);
        s.step = 1;
        s.shown = 0.0f;
        s.began = GetTime();
        g_st.anim = 0.55f;
        s.work.thread = std::thread([&s]() { ps2xsetup::install(s.work, s.image, s.dir); s.work.busy.store(false); });
    }

    static void setupDraw(SetupPage &s, float dark)
    {
        const float W = static_cast<float>(GetScreenWidth()), H = static_cast<float>(GetScreenHeight());
        ensureFonts(static_cast<int>(std::max(8.0f, std::min(H / 30.0f, W / 40.0f)) * 1.1f));
        loadSkin();
        g_ps2xButtonStyle.store(g_set.buttons == 0 ? connectedStyle() : g_set.buttons - 1, std::memory_order_relaxed);
        g_la.spots.clear();
        g_st.page = s.step;
        g_look.help = s.step == 1 ? std::vector<Hint>{{Btn::Circle, "Cancel"}} : std::vector<Hint>{{Btn::Circle, "Quit"}, {Btn::Cross, "OK"}};
        launcherGround(W, H);
        const Page pg = pageBegin("Setup", 12);
        const float u = pg.u, a = pg.a, mid = pg.panel.x + pg.panel.width * 0.5f;
        const Color white = faded(Color{255, 255, 255, 255}, a), soft = faded(Color{205, 212, 226, 255}, a), gold = faded(Color{255, 214, 120, 255}, a);
        const char *hint = "";
        if (s.step == 0)
        {
            gameText("Musashi needs your own game disc once.", Vector2{mid, pg.panel.y + u * 2.7f}, u * 1.25f, 0.5f, white, true);
            gameText("As a disc image (.iso) of the American version, SLUS-20983.", Vector2{mid, pg.panel.y + u * 4.2f}, u * 0.92f, 0.5f, soft);
            const Rectangle zone{pg.panel.x + u * 2.4f, pg.panel.y + u * 5.6f, pg.panel.width - u * 4.8f, u * 11.6f};
            const bool have = !s.image.empty(), busy = s.look.busy.load();
            fillRound(zone, u * 0.9f, faded(Color{16, 22, 42, 130}, a), faded(Color{16, 22, 42, 170}, a), false);
            // Dashed edge; it wanders while something is wanted.
            const std::vector<PathPoint> path = roundPath(zone, u * 0.9f);
            const float dash = u * 0.7f, move = have ? 0.0f : std::fmod(static_cast<float>(GetTime()) * u * 0.8f, dash * 2.0f);
            for (size_t i = 1; i < path.size(); ++i)
                for (float q = path[i - 1].s; q < path[i].s - 0.01f;)
                {
                    const float cell = std::floor((q - move) / dash + 1e-4f), to = std::min(path[i].s, (cell + 1.0f) * dash + move);
                    const float l = path[i].s - path[i - 1].s, k0 = (q - path[i - 1].s) / l, k1 = (to - path[i - 1].s) / l;
                    if (have || (static_cast<int>(cell) & 1) == 0)
                        DrawLineEx(Vector2{path[i - 1].x + (path[i].x - path[i - 1].x) * k0, path[i - 1].y + (path[i].y - path[i - 1].y) * k0},
                                   Vector2{path[i - 1].x + (path[i].x - path[i - 1].x) * k1, path[i - 1].y + (path[i].y - path[i - 1].y) * k1}, u * 0.13f,
                                   faded(have ? Color{110, 200, 120, 255} : Color{236, 150, 78, 255}, a));
                    q = std::max(to, q + 0.05f);
                }
            const float cy = zone.y + zone.height * 0.5f;
            if (busy)
            {
                const float h = u * 5.0f, w = h * 576.0f / 352.0f;
                loadingShape(s, loadingPose(), Rectangle{mid - w * 0.62f, cy - h * 0.72f, w, h}, true, a);
                gameText(TextFormat("Looking for the disc image: %d folders", s.look.folders.load()), Vector2{mid, cy + u * 2.8f}, u * 0.95f, 0.5f, white, true);
            }
            else if (have)
            {
                discIcon(Vector2{zone.x + u * 4.6f, cy}, u * 3.0f, a, true);
                tick(Vector2{zone.x + u * 6.9f, cy + u * 2.1f}, u * 0.95f, a);
                const float x = zone.x + u * 9.2f, w = zone.width - u * 10.4f;
                gameText("Musashi: Samurai Legend", Vector2{x, cy - u * 1.6f}, u * 1.25f, 0.0f, gold, true);
                gameText(fit(s.size, u * 0.86f, w).c_str(), Vector2{x, cy}, u * 0.86f, 0.0f, white);
                gameText(fit(s.name, u * 0.78f, w).c_str(), Vector2{x, cy + u * 1.4f}, u * 0.78f, 0.0f, soft);
            }
            else
            {
                discIcon(Vector2{mid, cy - u * 2.1f}, u * 2.5f, a, false);
                gameText(kDropHere, Vector2{mid, cy + u * 1.6f}, u * 1.2f, 0.5f, white, true);
                if (!s.wrong.empty())
                {
                    const size_t cut = std::min(s.wrong.find('\n'), s.wrong.size());
                    const std::string lines[2] = {s.wrong.substr(0, cut), cut < s.wrong.size() ? s.wrong.substr(cut + 1) : std::string()};
                    for (int i = 0; i < 2; ++i)
                        gameText(fit(lines[i], u * 0.95f, zone.width - u).c_str(), Vector2{mid, cy + u * (3.2f + 1.2f * static_cast<float>(i))}, u * 0.95f, 0.5f,
                                 faded(Color{255, 128, 116, 255}, a), true);
                }
            }
            const float by = zone.y + zone.height + u * 1.0f, bw = u * 9.4f, gap = u * 1.9f;
            const char *names[3] = {busy ? "Stop" : "Find it for me", kChoose, "Install"};
            for (int i = 0; i < 3; ++i)
            {
                const Rectangle b{mid - bw * 1.5f - gap + static_cast<float>(i) * (bw + gap), by, bw, u * 1.8f};
                if (i == 2 && !have)
                {
                    pill(Rectangle{b.x, b.y + u * 0.15f, b.width, u * 1.48f}, u, Color{92, 96, 120, 200}, Color{80, 84, 108, 200}, a);
                    gameText(names[i], Vector2{b.x + bw * 0.5f, b.y + u * 0.9f}, u, 0.5f, faded(Color{170, 174, 190, 255}, a));
                    continue;
                }
                button(b, names[i], s.sel == i);
                spot(b, A_FIRE, i);
            }
            hint = s.sel == 0 ? (busy ? "Stop looking" : "Looks through your folders and drives") : s.sel == 1 ? "Opens a window to choose the .iso" : "Puts everything in place";
        }
        else if (s.step == 1)
        {
            const float goal = static_cast<float>(static_cast<double>(s.work.at.load()) / static_cast<double>(std::max<uint64_t>(1u, s.work.all.load())));
            const float dt = std::min(0.05f, GetFrameTime());
            s.shown = std::min(goal, s.shown + dt * 0.45f);
            const int stage = s.work.stage.load();
            gameText("Installing", Vector2{mid, pg.panel.y + u * 2.9f}, u * 1.3f, 0.5f, white, true);
            const Rectangle bar{pg.panel.x + u * 2.6f, pg.panel.y + u * 12.0f, pg.panel.width - u * 5.2f, u * 1.9f};
            brassBar(bar, s.shown, a);
            // Musashi runs with the end of the bar.
            const float k = bar.height / 96.0f, end = bar.x + 54.0f * k + (bar.width - 108.0f * k) * s.shown;
            const float h = u * 6.2f, w = h * 576.0f / 352.0f;
            const float x = std::max(bar.x - w * 0.06f, end - w * 0.72f);
            loadingShape(s, loadingPose(), Rectangle{x, bar.y - h * 0.905f, w, h}, true, a);
            gameText(TextFormat("%d%%", static_cast<int>(s.shown * 100.0f + 0.5f)), Vector2{mid, bar.y + bar.height * 0.5f}, u * 1.0f, 0.5f, white, true);
            const float nh = u * 1.75f, nw = nh * 1728.0f / 224.0f;
            if (s.runner.id)
                loadingShape(s, 9, Rectangle{mid - nw * 0.5f, bar.y + bar.height + u * 0.9f, nw, nh}, false, a * (0.78f + 0.22f * std::sin(static_cast<float>(GetTime()) * 4.0f)));
            std::string line;
            if (stage == 0)
            {
                const double mb = static_cast<double>(s.work.at.load()) / 1e6, all = static_cast<double>(s.work.size.load()) / 1e6, t = GetTime() - s.began;
                line = TextFormat("Reading the disc image: %.0f of %.0f MB", mb, all);
                if (t > 3.0 && mb > 1.0)
                {
                    const int left = static_cast<int>(t * (all - mb) / mb) + 1;
                    line += left >= 90 ? TextFormat(", about %d min left", (left + 30) / 60) : TextFormat(", about %d s left", left);
                }
            }
            else
            {
                std::lock_guard<std::mutex> l(s.work.lock);
                line = stage == 3 ? s.work.detail : stage == 1 ? "Unpacking and checking " + s.work.detail : "Unpacking and checking the game files";
            }
            gameText(line.c_str(), Vector2{mid, bar.y + bar.height + u * 4.0f}, u * 0.92f, 0.5f, soft);
            hint = stage == 3 ? "Only once. This can take a while: you can use the computer meanwhile" : "Only once. Your disc image itself is not changed";
        }
        else
        {
            const float top = pg.panel.y + u * 3.0f;
            gameText("Musashi is ready!", Vector2{mid, top + u * 0.3f}, u * 1.6f, 0.5f, gold, true);
#if defined(PS2X_GAME_LIBRARY) && !defined(__ANDROID__)
            static const char *const kDone[3] = {"Disc image read from start to end", "Game files unpacked and checked", "Game built for this computer"};
#else
            static const char *const kDone[3] = {"Disc image read from start to end", "Game files unpacked and checked", "Memory cards ready"};
#endif
            for (int i = 0; i < 3; ++i)
            {
                const float y = top + u * (3.4f + 2.1f * static_cast<float>(i));
                tick(Vector2{pg.panel.x + u * 4.0f, y}, u * 0.72f, a);
                gameText(kDone[i], Vector2{pg.panel.x + u * 5.4f, y}, u * 1.05f, 0.0f, white, true);
            }
            const float h = u * 5.4f, w = h * 576.0f / 352.0f;
            loadingShape(s, 7, Rectangle{pg.panel.x + pg.panel.width - w - u * 1.4f, top + u * 2.9f, w, h}, true, a);
            const Rectangle b{mid - u * 6.0f, top + u * 11.6f, u * 12.0f, u * 2.9f};
            bigPlate(b, u, true, true);
            gameText("Continue", Vector2{mid, b.y + b.height * 0.5f}, u * 1.6f, 0.5f, white, true);
            spot(b, A_FIRE, 0);
            hint = "To the launcher";
        }
        pageEnd(pg, hint);
        if (dark > 0.0f)
            DrawRectangle(0, 0, static_cast<int>(W), static_cast<int>(H), Color{0, 0, 0, static_cast<unsigned char>(255.0f * std::min(1.0f, dark))});
    }

    static void setupLook(SetupPage &s)
    {
        const bool was = s.look.busy.load();
        s.look.end();
        if (was)
            return;
        s.wrong.clear();
        s.image.clear();
        s.look.done.store(false);
        s.look.folders.store(0);
        s.look.busy.store(true);
        s.look.thread = std::thread([&s]() { ps2xsetup::look(s.look, s.dir); s.look.busy.store(false); });
    }

    // Returns 1: go on to the launcher, 2: leave, 0: stay.
    static int setupInput(SetupPage &s)
    {
        if (s.step == 0 && IsFileDropped())
        {
            const FilePathList list = LoadDroppedFiles();
            if (list.count > 0)
                setupTake(s, ps2xsetup::fromUtf8(list.paths[0]));
            UnloadDroppedFiles(list);
        }
        const Vector2 m = GetMousePosition();
        const bool moved = std::fabs(m.x - g_la.mouse.x) + std::fabs(m.y - g_la.mouse.y) > 0.5f && g_la.mouse.x >= 0.0f, click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        g_la.mouse = m;
        int fire = -1;
        bool over = false;
        for (const Launcher::Spot &p : g_la.spots)
            if (CheckCollisionPointRec(m, p.r))
            {
                over = true;
                if (moved || click)
                    s.sel = p.arg;
                if (click)
                    fire = p.arg;
            }
        bool back = IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        for (size_t i = 0; i < g_look.helpAt.size(); ++i)
            if (CheckCollisionPointRec(m, g_look.helpAt[i]))
            {
                over = true;
                if (click && i == 0)
                    back = true;
                else if (click)
                    fire = s.sel;
            }
        SetMouseCursor(over ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT);

        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || anyPadPressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN) || anyPadPressed(GAMEPAD_BUTTON_MIDDLE_RIGHT))
            fire = s.sel;
        if (s.step == 0)
        {
            const float lx = padAxis(GAMEPAD_AXIS_LEFT_X);
            const int dir = IsKeyPressed(KEY_LEFT) || anyPadPressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT) || (lx < -0.6f && g_st.repeatDir == 0)  ? -1
                            : IsKeyPressed(KEY_RIGHT) || anyPadPressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) || (lx > 0.6f && g_st.repeatDir == 0) ? 1
                                                                                                                                              : 0;
            g_st.repeatDir = std::fabs(lx) > 0.4f ? 1 : 0;
            s.sel = std::max(0, std::min(s.image.empty() ? 1 : 2, s.sel + dir));
            if (s.look.done.exchange(false))
                setupTake(s, s.look.found);
            else if (const std::string e = s.look.takeError(); !e.empty())
                s.wrong = e;
#if defined(__ANDROID__)
            if (fire == 0 || fire == 1)
            {
                if (ps2xAndroidStorageAllowed())
                    setupLook(s);
                else
                    ps2xAndroidAskStorage(); // the system's own question; afterwards the player taps again
                fire = -1;
            }
#endif
            if (fire == 0)
                setupLook(s);
            else if (fire == 1)
            {
                s.look.end();
                std::filesystem::path p;
                if (ps2xsetup::pick(p))
                    setupTake(s, p);
            }
            else if (fire == 2)
                setupInstall(s);
            return back ? 2 : 0;
        }
        if (s.step == 1)
        {
            if (const std::string e = s.work.takeError(); !e.empty() || back)
            {
                s.work.end();
                std::fprintf(stderr, "[setup] %s\n", back ? "cancelled" : e.c_str());
                s.step = 0;
                g_st.anim = 0.55f;
                s.wrong = e;
                if (!e.empty())
                    s.image.clear();
                s.sel = s.image.empty() ? 0 : 2;
            }
            else if (s.work.done.load() && s.shown > 0.999f)
            {
                s.work.end();
                s.step = 2;
                s.sel = 0;
                g_st.anim = 0.55f;
            }
            return 0;
        }
        return fire >= 0 ? 1 : back ? 2 : 0;
    }

    // Opens its own window. True: everything is in place. False: the player left.
    static bool setup(const std::filesystem::path &dir)
    {
        SetConfigFlags(0);
#if defined(__ANDROID__)
        InitWindow(0, 0, "Musashi: Samurai Legend");
#else
        InitWindow(1280, 720, "Musashi: Samurai Legend");
#endif
        const int mh = GetMonitorHeight(GetCurrentMonitor());
        launcherOpen(ps2xsetup::utf8(dir), "Musashi: Samurai Legend");
        g_look = Look{kSetupTabs, 3, 37.0f, 70, {}, {}, {}, false};
        Settings own;
        own.resH = mh >= 2000 ? 1440 : mh >= 1500 ? 1080 : mh >= 1300 ? 900 : mh >= 780 ? 720 : std::max(480, mh * 9 / 10);
        own.resW = own.resH * 16 / 9;
        placeWindow(own);
        SetTargetFPS(60);
        SetWindowFocused();
        g_la.page = L_VIDEO; // the soft picture
        g_la.deep = 1.0f;
        static SetupPage s;
        s.dir = dir;
        const std::string art = menuArtDir();
        if (FileExists((art + "/loading.png").c_str()))
        {
            s.runner = LoadTexture((art + "/loading.png").c_str());
            SetTextureFilter(s.runner, TEXTURE_FILTER_BILINEAR);
            s.shape = fieldShader(16, 0.5f);
        }
        std::fprintf(stderr, "[setup] open, animation %s\n", s.runner.id ? "yes" : "no");
        // The image is here already and only files are missing: no question to ask.
        if (const std::filesystem::path here = ps2xsetup::imageIn(dir); !here.empty())
        {
            setupTake(s, here);
            // Set up before: this is an update of the launcher, which builds the game anew.
            std::error_code ec;
            for (const auto &e : std::filesystem::directory_iterator(dir / "game", ec))
                if (!s.image.empty() && e.path().filename().string().rfind("musashi_game_", 0) == 0)
                {
                    std::fprintf(stderr, "[setup] an update\n");
                    setupInstall(s);
                    break;
                }
        }
        const char *test = std::getenv("PS2X_LIVE_SNAP");
        int answer = 0;
        float dark = 1.0f;
        while (true)
        {
            const float dt = std::min(0.05f, GetFrameTime());
            dark = answer == 0 ? std::max(0.0f, dark - dt / 0.35f) : dark + dt / 0.3f;
            if (answer != 0 && dark > 1.1f)
                break;
            uiScript();
            if (test) // tests: a file "dropreq" (path) is a file dropped on the window
            {
                const std::string req = std::string(test) + "/dropreq";
                std::string path;
                if (std::ifstream in(req); in && std::getline(in, path))
                {
                    in.close();
                    std::remove(req.c_str());
                    setupTake(s, ps2xsetup::fromUtf8(trim(path)));
                }
            }
            if (answer == 0)
                answer = setupInput(s);
            if (WindowShouldClose())
            {
                answer = 2;
                break;
            }
            BeginDrawing();
            ClearBackground(BLACK);
            setupDraw(s, dark);
            liveSnap(nullptr);
            EndDrawing();
        }
        s.look.end();
        s.work.end();
        if (answer == 1 && !FileExists(g_path.c_str())) // the very first time: what suits this screen
            launcherBest(true);
#if defined(__ANDROID__)
        if (answer == 1) // the window stays for the launcher
        {
            g_la = Launcher{};
            g_st = State{};
        }
        else
#endif
        CloseWindow();
        std::fprintf(stderr, "[setup] %s\n", answer == 1 ? "ready" : "left");
        return answer == 1;
    }
}
