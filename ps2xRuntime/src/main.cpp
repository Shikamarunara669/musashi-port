#include "ps2_runtime.h"
#include "games_database.h"
#if defined(PS2X_ENABLE_DEBUG_UI) && !defined(PLATFORM_VITA)
#include "ps2_debug_panel.h"
#endif

#ifdef _DEBUG
#include "ps2_log.h"
#endif

#include <iostream>
#include <string>
#include <filesystem>
#include <exception>
#include <algorithm>
#include <cstdlib>
#include <cstdio>

#if defined(__ANDROID__)
#include <android/log.h>
#include <unistd.h>
#include <thread>
#include <cstdio>
#include <cstring>
#endif

namespace
{
#if defined(__ANDROID__)
    int g_logcatPipeFds[2]{-1, -1};
    std::thread g_logcatThread;

    void stopLogcatRedirect()
    {
        std::fflush(stdout);
        std::fflush(stderr);
        close(STDOUT_FILENO);
        close(STDERR_FILENO);
        if (g_logcatPipeFds[1] >= 0)
        {
            close(g_logcatPipeFds[1]);
            g_logcatPipeFds[1] = -1;
        }
        if (g_logcatThread.joinable())
        {
            g_logcatThread.join();
        }
    }

    void redirectStdioToLogcat()
    {
        if (pipe(g_logcatPipeFds) != 0)
        {
            return;
        }

        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        dup2(g_logcatPipeFds[1], STDOUT_FILENO);
        dup2(g_logcatPipeFds[1], STDERR_FILENO);

        g_logcatThread = std::thread([]()
                                     {
                                         FILE *reader = fdopen(g_logcatPipeFds[0], "r");
                                         if (!reader)
                                         {
                                             return;
                                         }
                                         char line[1024];
                                         while (fgets(line, sizeof(line), reader))
                                         {
                                             size_t len = std::strlen(line);
                                             if (len > 0 && line[len - 1] == '\n')
                                             {
                                                 line[len - 1] = '\0';
                                             }
                                             __android_log_write(ANDROID_LOG_INFO, "ps2x", line);
                                         }
                                         fclose(reader);
                                         g_logcatPipeFds[0] = -1;
                                     });
        if (std::atexit(stopLogcatRedirect) != 0)
        {
            close(STDOUT_FILENO);
            close(STDERR_FILENO);
            close(g_logcatPipeFds[1]);
            g_logcatPipeFds[1] = -1;
            if (g_logcatThread.joinable())
            {
                g_logcatThread.join();
            }
        }
    }
#endif

    void setupTerminateLogger() // to help on release build crashs
    {
        std::set_terminate([]()
                           {
                               std::cerr << "[terminate] unhandled exception" << std::endl;
                               const std::exception_ptr ep = std::current_exception();
                               if (ep)
                               {
                                   try
                                   {
                                       std::rethrow_exception(ep);
                                   }
                                   catch (const std::system_error &e)
                                   {
                                       std::cerr << "[terminate] std::system_error code=" << e.code().value()
                                                 << " category=" << e.code().category().name()
                                                 << " message=" << e.what() << std::endl;
                                   }
                                   catch (const std::exception &e)
                                   {
                                       std::cerr << "[terminate] std::exception: " << e.what() << std::endl;
                                   }
                                   catch (...)
                                   {
                                       std::cerr << "[terminate] non-std exception" << std::endl;
                                   }
                               }
                               std::abort(); });
    }

    std::string normalizeGameId(const std::string &folderName)
    {
        std::string result = folderName;

        size_t underscore = result.find('_');
        if (underscore != std::string::npos)
            result[underscore] = '-';

        size_t dot = result.find('.');
        if (dot != std::string::npos)
            result.erase(dot, 1);

        std::ranges::transform(result, result.begin(), [](unsigned char character)
                               { return static_cast<char>(std::toupper(character)); });

        return result;
    }

    std::filesystem::path getExecutablePath(int argc, char *argv[])
    {
        if (argc >= 2 && argv[1] && argv[1][0] != '\0')
        {
            std::cout << "Using argv boot path" << std::endl;
            return std::filesystem::path(argv[1]);
        }
#if defined(PS2X_DEFAULT_BOOT_ELF)
        std::cout << "Using default boot file" << std::endl;
        const std::filesystem::path configuredPath = std::filesystem::path(PS2X_DEFAULT_BOOT_ELF);
#if defined(PLATFORM_VITA)
        return configuredPath;
#endif
        if (configuredPath.is_absolute())
        {
            return configuredPath;
        }
        return (std::filesystem::current_path() / configuredPath).lexically_normal();
#else
        throw std::runtime_error("Unable to determine executable path. Pass the guest ELF as argv[1] or define PS2X_DEFAULT_BOOT_ELF.");
#endif
    }
}

#if defined(_WIN32)
bool ps2xWindowsLaunch(int argc); // ps2x_windows_launch.cpp
#endif

#if !defined(PLATFORM_VITA)
int ps2xLauncher(const char *name); // ps2_runtime.cpp
#if defined(PS2X_GAME_LIBRARY)
std::string ps2xLoadGame(const std::filesystem::path &file); // src/lib/ps2x_game_host.cpp
std::filesystem::path ps2xGameFile(const std::filesystem::path &dir); // ps2_runtime.cpp
#endif
bool ps2xSetup(const std::filesystem::path &dir);
bool ps2xSetupReady(const std::filesystem::path &dir, std::filesystem::path &image);
#if !defined(_WIN32)
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(__APPLE__)
// Where an app keeps the disc's files, saves, settings and textures: beside itself if they are there already (built with
// "Build Musashi"), otherwise ~/Library/Application Support/Musashi. An app is not written to, and macOS may start a
// downloaded one from a hidden read-only place. The menu's pictures and the languages travel in Contents/Resources/files.
static std::filesystem::path macData(const std::filesystem::path &contents)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const char *home = std::getenv("HOME");
    fs::path dir = contents.parent_path().parent_path();
    if (!fs::is_directory(dir / "disc", ec) && !fs::is_directory(dir / "textures" / "menu", ec) && home)
        dir = fs::path(home) / "Library" / "Application Support" / "Musashi";
    fs::create_directories(dir, ec);
    const fs::path from = contents / "Resources" / "files";
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code e;
        const fs::path to = dir / it->path().lexically_relative(from);
        if (it->is_directory(e))
            fs::create_directories(to, e);
        else if (const auto size = it->file_size(e); !e && (fs::file_size(to, e) != size || e))
            fs::copy_file(it->path(), to, fs::copy_options::overwrite_existing, e);
    }
    // Saves of the first Mac version, once.
    const fs::path old = home ? fs::path(home) / "Musashi Port" / "console" / "disc" / "mc0" : fs::path();
    std::error_code e;
    if (!old.empty() && fs::is_directory(old, e) && !fs::exists(dir / "disc" / "mc0", e))
    {
        fs::create_directories(dir / "disc", e);
        fs::copy(old, dir / "disc" / "mc0", fs::copy_options::recursive, e);
        std::cerr << "[main] saves of the earlier version copied" << std::endl;
    }
    // And its remade textures: a second name for the same files, no space needed.
    const fs::path packs = home ? fs::path(home) / "PS2Recomp" / "out" / "release" / "ps2xRuntime" / "textures" : fs::path();
    if (!packs.empty() && !fs::exists(dir / "textures" / "new.pak", e))
        for (const char *name : {"new.pak", "new.pak.more", "before.pak", "before.pak.more"})
        {
            fs::create_directories(dir / "textures", e);
            fs::create_hard_link(packs / name, dir / "textures" / name, e);
        }
    return dir;
}
#endif
#if defined(__ANDROID__)
std::string ps2xAndroidFiles(); // ps2_android_runtime.cpp
void ps2xAndroidUnpack();
#endif

[[maybe_unused]] static std::filesystem::path ownProgram(const char *argv0)
{
    std::error_code ec;
#if defined(__APPLE__)
    char buf[4096];
    uint32_t n = sizeof(buf);
    if (_NSGetExecutablePath(buf, &n) == 0)
    {
        const std::filesystem::path p = std::filesystem::canonical(buf, ec);
        if (!ec)
            return p;
    }
#else
    const std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec)
        return p;
#endif
    return std::filesystem::absolute(argv0, ec);
}
#endif
#endif

int main(int argc, char *argv[])
{
#if defined(_WIN32)
    if (ps2xWindowsLaunch(argc))
        return 0;
#endif
#if defined(__ANDROID__)
    redirectStdioToLogcat();
#endif
    setupTerminateLogger();

#if !defined(PLATFORM_VITA)
    // "--setup [folder]": the first start (ps2x_setup.inl). 78: everything is in place now.
    if (argc >= 2 && std::string(argv[1]) == "--setup")
    {
        std::error_code ec;
        const bool done = ps2xSetup(argc >= 3 ? std::filesystem::path(argv[2]) : std::filesystem::current_path(ec));
        std::cerr.flush();
        std::_Exit(done ? 78 : 0);
    }
#if !defined(_WIN32)
    // Started without a game: the files beside the program, after the setup if they are not there yet.
    static std::string bootElf;
    static char *bootArgs[3] = {argv[0], nullptr, nullptr};
    if (argc < 2)
    {
#if defined(__ANDROID__)
        const std::filesystem::path dir = ps2xAndroidFiles();
        if (std::freopen((dir / "musashi.log").c_str(), "w", stderr))
        {
            setvbuf(stderr, nullptr, _IONBF, 0);
            dup2(STDERR_FILENO, STDOUT_FILENO);
        }
        ps2xAndroidUnpack();
#else
        const std::filesystem::path self = ownProgram(argv[0]);
        std::filesystem::path dir = self.parent_path();
#endif
#if defined(__APPLE__)
        // Musashi.app/Contents/MacOS/Musashi: Vulkan (MoltenVK) lies in the app, the game's files where macData() says.
        std::error_code found;
        for (const std::filesystem::path &lib : {dir / "../Frameworks/libMoltenVK.dylib", dir / "libMoltenVK.dylib",
                                                 std::filesystem::path("/opt/homebrew/lib/libMoltenVK.dylib")})
            if (std::filesystem::exists(lib, found))
            {
                setenv("GRANITE_VULKAN_LIBRARY", lib.c_str(), 0);
                break;
            }
        setenv("MVK_CONFIG_FAST_MATH_ENABLED", "0", 0);
        setenv("MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS", "1", 0);
        if (dir.filename() == "MacOS" && dir.parent_path().parent_path().extension() == ".app")
        {
            dir = macData(dir.parent_path());
            setenv("PS2X_HOME", dir.c_str(), 1); // ps2xSettingsDir()
        }
        // The screen stays on while the game runs (a controller does not count as activity).
        if (std::system(("caffeinate -d -w " + std::to_string(getpid()) + " >/dev/null 2>&1 &").c_str()) != 0)
            std::cerr << "[main] no caffeinate" << std::endl;
#endif
#if !defined(__ANDROID__)
        if (!isatty(STDERR_FILENO)) // started by a double-click: what it says goes to a file
        {
            const std::string log = (dir / "musashi.log").string();
            if (std::freopen(log.c_str(), "w", stderr))
            {
                setvbuf(stderr, nullptr, _IONBF, 0);
                dup2(STDERR_FILENO, STDOUT_FILENO);
            }
        }
#endif
        std::filesystem::path image;
        if (!ps2xSetupReady(dir, image))
        {
            if (!ps2xSetup(dir) || !ps2xSetupReady(dir, image))
                std::_Exit(0);
        }
        setenv("PS2X_CD_IMAGE", image.c_str(), 0);
        for (const char *on : {"PS2X_VU_COMPILED", "PS2X_MTVU", "PS2X_GS_PGS", "PS2X_SIF_HWALIGN", "PS2X_GS_STRIPS", "PS2X_GS_ROWLOCAL",
                               "PS2X_GS_TIGHT_SPANS", "PS2X_GS_GPU"})
            setenv(on, "1", 0);
        bootElf = (dir / "disc" / "SLUS_209.83").string();
        bootArgs[1] = bootElf.data();
#if !defined(__ANDROID__)
        execv(self.c_str(), bootArgs); // anew, with a clean window
#endif
        argc = 2;
        argv = bootArgs;
    }
#endif
#endif

    try
    {
        std::filesystem::path pathObj = getExecutablePath(argc, argv);

        std::string filePathStr = pathObj.string();
        std::string elfName = pathObj.filename().string();
        std::string normalizedId = normalizeGameId(elfName);

        std::string windowTitle = "PS2-Recomp | ";
        const char *gameName = getGameName(normalizedId);

#if !defined(PLATFORM_VITA)
        if (gameName)
        {
            windowTitle += std::string(gameName) + " | " + elfName;
        }
        else
#endif
        {
            windowTitle += elfName;
        }

#if defined(PS2X_GAME_LIBRARY)
        if (const std::string bad = ps2xLoadGame(ps2xGameFile(std::filesystem::absolute(pathObj).parent_path().parent_path())); !bad.empty())
        {
            std::cerr << "[main] " << bad << std::endl;
            return 1;
        }
#endif

        PS2Runtime runtime;
#if defined(PS2X_ENABLE_DEBUG_UI) && !defined(PLATFORM_VITA)
        // This hook is to prevent leak rlimgui deps to recompiler etc
        PS2DebugPanel debugPanel;
        // The debugger is for working on the port only: PS2X_DEBUG_UI=1 opens it, F1 hides and shows it.
        if (const char *debugUi = std::getenv("PS2X_DEBUG_UI"); debugUi && debugUi[0] == '1')
        runtime.setDebugUiCallbacks(
            [](PS2Runtime &rt, void *userData)
            {
                (void)rt;
                static_cast<PS2DebugPanel *>(userData)->initialize();
            },
            [](PS2Runtime &rt, void *userData)
            {
                static_cast<PS2DebugPanel *>(userData)->draw(rt);
            },
            [](PS2Runtime &rt, void *userData)
            {
                (void)rt;
                static_cast<PS2DebugPanel *>(userData)->shutdown();
            },
            &debugPanel);
#endif
        if (!runtime.initialize(windowTitle.c_str()))
        {
            std::cerr << "Failed to initialize PS2 runtime" << std::endl;
            return 1;
        }

        if (!runtime.loadELF(filePathStr))
        {
            std::cerr << "Failed to load ELF file: " << filePathStr << std::endl;
            return 1;
        }

#if !defined(PLATFORM_VITA)
        const int start = ps2xLauncher(gameName ? gameName : elfName.c_str());
        if (start == 2) // the settings chosen need a new graphics engine
        {
            std::cerr << "[launcher] starting anew" << std::endl;
#if defined(_WIN32)
            std::_Exit(77); // ps2x_windows_launch.cpp starts the game again
#else
            setenv("PS2X_LAUNCHER", "0", 1);
            execv(argv[0], argv);
#endif
        }
        if (start != 1)
            std::_Exit(0);
#endif

        runtime.run();

#ifdef _DEBUG
        ps2_log::print_saved_location();
#endif
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(0);
    }
    catch (const std::exception &e)
    {
        std::cerr << "[main] fatal exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[main] fatal exception: unknown" << std::endl;
    }

    std::cout.flush();
    std::cerr.flush();
    std::_Exit(1);
}
