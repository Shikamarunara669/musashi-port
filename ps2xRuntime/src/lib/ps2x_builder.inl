// ps2x_builder.inl - makes the game library (gamelib/game_api.h) on the player's computer from the player's disc image:
// starts musashi/tools/make_game.py with the Python, the recompiler and the Zig compiler that came with this program.
// Only in the build without the game's code (PS2X_GAME_LIBRARY). Included by ps2x_setup.inl.
//
//   <program>/tools/python, zig, ps2_recomp, musashi/, ps2xRuntime/   (macOS: Musashi.app/Contents/Resources/tools)
//   <dir>/game/musashi_game_<version>.dll | .so | .dylib              the result; another version is built anew
//   <dir>/game/work                                                   while it is being made; an interrupted build goes on from there
#include "../../gamelib/game_api.h"
#if defined(__ANDROID__)
// The app brings the library with it (musashi/tools/make_apk.py); nothing is built on the phone.
namespace ps2xbuild { static std::filesystem::path gameFile(const std::filesystem::path &) { return "libmusashi_game.so"; } }
#else
#if !defined(_WIN32)
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#else
int ps2xRunTool(const std::vector<std::filesystem::path> &args, const std::atomic<bool> &stop, const std::function<void(const std::string &)> &line); // ps2x_windows_launch.cpp
void ps2xOpenFolder(const std::filesystem::path &folder);
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(void *, wchar_t *, unsigned long);
#endif

namespace ps2xbuild
{
    namespace fs = std::filesystem;
#define PS2X_STR2(x) #x
#define PS2X_STR(x) PS2X_STR2(x)
    static constexpr const char *kBuild = "3"; // raise it when the runtime and older game libraries no longer fit

    static fs::path gameFile(const fs::path &dir)
    {
#if defined(_WIN32)
        const char *const ext = ".dll";
#elif defined(__APPLE__)
        const char *const ext = ".dylib";
#else
        const char *const ext = ".so";
#endif
        return dir / "game" / (std::string("musashi_game_") + kBuild + ext);
    }

    static fs::path toolsDir()
    {
        if (const char *v = std::getenv("PS2X_TOOLS"))
            return v;
        std::error_code ec;
#if defined(_WIN32)
        std::wstring self(32768, L'\0');
        self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<unsigned long>(self.size())));
        return fs::path(self).parent_path() / "tools";
#elif defined(__APPLE__)
        char buf[4096];
        uint32_t n = sizeof(buf);
        if (_NSGetExecutablePath(buf, &n) != 0)
            return {};
        const fs::path at = fs::canonical(buf, ec).parent_path();
        return at.filename() == "MacOS" ? at.parent_path() / "Resources" / "tools" : at / "tools";
#else
        return fs::read_symlink("/proc/self/exe", ec).parent_path() / "tools";
#endif
    }

#if !defined(_WIN32)
    static int runTool(const std::vector<fs::path> &args, const std::atomic<bool> &stop, const std::function<void(const std::string &)> &line)
    {
        std::vector<std::string> text;
        for (const fs::path &a : args)
            text.push_back(a.string());
        std::vector<char *> argv;
        for (std::string &t : text)
            argv.push_back(t.data());
        argv.push_back(nullptr);
        int fd[2];
        if (pipe(fd) != 0)
            return -1;
        const pid_t pid = fork();
        if (pid < 0)
            return -1;
        if (pid == 0)
        {
            setpgid(0, 0);
            dup2(fd[1], 1);
            dup2(fd[1], 2);
            for (int k = 3; k < 256; ++k)
                close(k);
            if (nice(5) == -1) {}
            execv(argv[0], argv.data());
            _exit(127);
        }
        setpgid(pid, pid);
        close(fd[1]);
        std::string rest;
        bool told = false;
        for (;;)
        {
            if (stop.load() && !told)
            {
                kill(-pid, SIGKILL);
                told = true;
            }
            pollfd p{fd[0], POLLIN, 0};
            if (poll(&p, 1, 50) <= 0)
                continue;
            char buf[4096];
            const ssize_t n = read(fd[0], buf, sizeof(buf));
            if (n <= 0)
                break;
            rest.append(buf, static_cast<size_t>(n));
            for (size_t at; (at = rest.find('\n')) != std::string::npos; rest.erase(0, at + 1))
                line(rest.substr(0, at));
        }
        close(fd[0]);
        if (!rest.empty())
            line(rest);
        int status = 0;
        waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
    }
#endif

    // Empty: the library is there. Otherwise what went wrong, for the player.
    static std::string build(const fs::path &image, const fs::path &dir, const std::atomic<bool> &stop, const std::function<void(double, const std::string &)> &tell)
    {
        std::error_code ec;
        const fs::path tools = toolsDir(), out = gameFile(dir), work = dir / "game" / "work";
#if defined(_WIN32)
        const fs::path python = tools / "python" / "python.exe", recomp = tools / "ps2_recomp.exe", zig = tools / "zig" / "zig.exe";
#else
        const fs::path python = tools / "python" / "bin" / "python3", recomp = tools / "ps2_recomp", zig = tools / "zig" / "zig";
#endif
        for (const fs::path &p : {python, recomp, zig, tools / "musashi" / "tools" / "make_game.py"})
            if (!fs::is_regular_file(p, ec))
                return "The folder \"tools\" is not complete.\nUnpack the whole download, not only the program.";
        fs::create_directories(work, ec);
        if (const fs::space_info s = fs::space(dir, ec); !ec && s.available < (uint64_t(4) << 30))
            return "Not enough space: 4 GB are needed here to build the game.";
        std::vector<fs::path> args{python, "-I", "-B", tools / "musashi" / "tools" / "make_game.py", image, "--recomp", recomp, "--zig", zig, "--out", out, "--work", work};
#if defined(__aarch64__)
        args.push_back("--sse2neon");
        args.push_back(tools / "sse2neon.h");
#endif
        std::fprintf(stderr, "[build] started\n");
        std::string last;
        const auto line = [&](const std::string &t)
        {
            double part = 0.0;
            int n = 0;
            if (std::sscanf(t.c_str(), "@ %lf %n", &part, &n) == 1 && n > 0)
                tell(part, t.substr(static_cast<size_t>(n)));
            else if (!t.empty())
            {
                std::fprintf(stderr, "[build] %s\n", t.c_str());
                last = t;
            }
        };
        tell(0.0, "Starting to build the game");
#if defined(_WIN32)
        const int code = ps2xRunTool(args, stop, line);
#else
        const int code = runTool(args, stop, line);
#endif
        std::fprintf(stderr, "[build] ended, %d\n", code);
        if (code == 0 && fs::is_regular_file(out, ec))
        {
            for (const auto &e : fs::directory_iterator(out.parent_path(), ec)) // libraries of older versions
                if (e.path() != out && e.is_regular_file(ec) && e.path().filename().string().rfind("musashi_game_", 0) == 0)
                    fs::remove(e.path(), ec);
            return "";
        }
        return code == -1 ? "The build could not be started. Is an antivirus program in the way?"
                          : "The game could not be built. The log says why.\nTry again: it goes on where it stopped.";
    }
}
#endif // not Android
