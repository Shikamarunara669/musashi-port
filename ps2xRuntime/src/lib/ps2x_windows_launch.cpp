// Double-clicking the Windows build: it starts itself again with the game's files, the settings it needs and a log file,
// so no console window or batch file is involved. Started with arguments (tests), it does nothing.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 // GetThreadDescription
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>
#include <filesystem>
#include <string>
#include <vector>

#pragma comment(lib, "comdlg32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "ole32")

namespace fs = std::filesystem;

bool ps2xSetupReady(const fs::path &dir, fs::path &image); // ps2_runtime.cpp

// For the setup: the usual "open file" window, and where a disc image may lie.
bool ps2xPickDiscImage(void *window, fs::path &out, bool textures)
{
    std::wstring name(32768, L'\0');
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.hwndOwner = static_cast<HWND>(window);
    o.lpstrFilter = textures ? L"Texture pack (*.zip;*.pak)\0*.zip;*.pak\0All files\0*.*\0" : L"Disc image (*.iso)\0*.iso\0All files\0*.*\0";
    o.lpstrFile = name.data();
    o.nMaxFile = static_cast<DWORD>(name.size());
    o.lpstrTitle = textures ? L"HD textures - choose the texture pack" : L"Musashi: Samurai Legend - choose your disc image";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (!GetOpenFileNameW(&o))
        return false;
    out = fs::path(name.c_str());
    return true;
}

std::vector<fs::path> ps2xSearchRoots()
{
    std::vector<fs::path> roots;
    for (const KNOWNFOLDERID &id : {FOLDERID_Downloads, FOLDERID_Desktop, FOLDERID_Documents, FOLDERID_Profile})
    {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)))
            roots.emplace_back(p);
        CoTaskMemFree(p);
    }
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
    {
        const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
        const UINT kind = (drives >> i) & 1u ? GetDriveTypeW(root) : DRIVE_UNKNOWN;
        if (kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE)
            roots.emplace_back(root);
    }
    return roots;
}

// Runs a program without a window and hands over what it prints, line by line. It and everything it started end together
// when "stop" becomes true. Returns its exit code, -1: could not be started.
int ps2xRunTool(const std::vector<fs::path> &args, const std::atomic<bool> &stop, const std::function<void(const std::string &)> &line)
{
    std::wstring cmd;
    for (const fs::path &a : args)
        cmd += (cmd.empty() ? L"\"" : L" \"") + a.wstring() + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in = nullptr, out = nullptr;
    if (!CreatePipe(&in, &out, &sa, 0))
        return -1;
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; // also when this program ends
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(args[0].c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
    CloseHandle(out);
    if (!ok)
    {
        CloseHandle(in);
        CloseHandle(job);
        return -1;
    }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    std::string rest;
    char buf[4096];
    for (;;)
    {
        if (stop.load())
            TerminateJobObject(job, 1);
        DWORD there = 0, n = 0;
        if (!PeekNamedPipe(in, nullptr, 0, nullptr, &there, nullptr))
            break;
        if (there == 0)
        {
            Sleep(30);
            continue;
        }
        if (!ReadFile(in, buf, sizeof(buf), &n, nullptr) || n == 0)
            break;
        rest.append(buf, n);
        for (size_t at; (at = rest.find('\n')) != std::string::npos; rest.erase(0, at + 1))
            line(rest.substr(0, at > 0 && rest[at - 1] == '\r' ? at - 1 : at));
    }
    if (!rest.empty())
        line(rest);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(in);
    CloseHandle(job);
    return static_cast<int>(code);
}

// In the Explorer.
void ps2xOpenFolder(const fs::path &folder) { ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

static void setDefault(const wchar_t *name, const std::wstring &value)
{
    if (GetEnvironmentVariableW(name, nullptr, 0) == 0)
        SetEnvironmentVariableW(name, value.c_str());
}

static void complain(const std::wstring &text)
{
    MessageBoxW(nullptr, text.c_str(), L"Musashi", MB_OK | MB_ICONERROR);
}

// Tests: a file "profreq" (seconds) in the PS2X_LIVE_SNAP folder: where every thread of the game is, a thousand times a
// second, and the processor time each of them used. Goes to profile.txt there (addresses relative to the modules).
static void profileThread(std::string dir)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    for (;;)
    {
        Sleep(1000);
        double seconds = 0.0;
        if (FILE *f = std::fopen((dir + "/profreq").c_str(), "r"))
        {
            if (std::fscanf(f, "%lf", &seconds) != 1)
                seconds = 4.0;
            std::fclose(f);
            std::remove((dir + "/profreq").c_str());
        }
        if (seconds <= 0.0)
            continue;
        struct T { DWORD id; HANDLE h; uint64_t t0; std::map<uintptr_t, uint32_t> at; std::map<std::vector<uintptr_t>, uint32_t> stacks; };
        std::vector<T> all;
        const auto cpu = [](HANDLE h) { FILETIME a, b, k, u; GetThreadTimes(h, &a, &b, &k, &u);
            return ((uint64_t(k.dwHighDateTime) << 32) | k.dwLowDateTime) + ((uint64_t(u.dwHighDateTime) << 32) | u.dwLowDateTime); };
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 e{};
        e.dwSize = sizeof(e);
        for (BOOL ok = Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e))
            if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != GetCurrentThreadId())
                if (HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID))
                    all.push_back(T{e.th32ThreadID, h, cpu(h), {}, {}});
        CloseHandle(snap);
        Sleep(200);
        std::erase_if(all, [&](T &t) { const bool idle = cpu(t.h) == t.t0; if (idle) CloseHandle(t.h); return idle; }); // the busy ones only
        for (T &t : all)
            t.t0 = cpu(t.h);
        const auto t0 = std::chrono::steady_clock::now();
        const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        uint32_t rounds = 0;
        std::vector<uintptr_t> ips(all.size());
        constexpr int kDepth = 14;
        std::vector<uintptr_t> frames(all.size() * kDepth);
        while (elapsed() < seconds)
        {
            for (size_t i = 0; i < all.size(); ++i) // nothing is allocated while a thread is held
            {
                alignas(16) CONTEXT c{};
                c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                ips[i] = 0;
                if (SuspendThread(all[i].h) == DWORD(-1))
                    continue;
                if (GetThreadContext(all[i].h, &c))
                {
                    ips[i] = c.Rip;
                    for (int d = 0; d < kDepth; ++d)
                    {
                        frames[i * kDepth + d] = c.Rip;
                        DWORD64 image = 0;
                        PRUNTIME_FUNCTION fn = c.Rip ? RtlLookupFunctionEntry(c.Rip, &image, nullptr) : nullptr;
                        if (!fn)
                        {
                            for (int k = d + 1; k < kDepth; ++k)
                                frames[i * kDepth + k] = 0;
                            break;
                        }
                        void *data = nullptr;
                        DWORD64 establisher = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &data, &establisher, nullptr);
                    }
                }
                ResumeThread(all[i].h);
            }
            for (size_t i = 0; i < all.size(); ++i)
            {
                ++all[i].at[ips[i]];
                ++all[i].stacks[std::vector<uintptr_t>(frames.begin() + i * kDepth, frames.begin() + (i + 1) * kDepth)];
            }
            ++rounds;
            Sleep(1);
        }
        const double span = elapsed();
        if (FILE *f = std::fopen((dir + "/profile.txt").c_str(), "w"))
        {
            for (T &t : all)
            {
                wchar_t *name = nullptr;
                GetThreadDescription(t.h, &name);
                std::fprintf(f, "thread %lu busy %.1f%% samples %u name %ls\n", t.id, double(cpu(t.h) - t.t0) / 1e5 / span, rounds, name ? name : L"");
                LocalFree(name);
                const auto place = [&](uintptr_t ip)
                {
                    HMODULE m = nullptr;
                    char path[MAX_PATH] = "?";
                    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(ip), &m) && m)
                        GetModuleFileNameA(m, path, MAX_PATH);
                    const char *base = std::strrchr(path, '\\');
                    std::fprintf(f, " %s %llx", base ? base + 1 : path, static_cast<unsigned long long>(ip - reinterpret_cast<uintptr_t>(m)));
                };
                for (const auto &[ip, n] : t.at)
                {
                    std::fprintf(f, "%u", n);
                    place(ip);
                    std::fputc('\n', f);
                }
                for (const auto &[stack, n] : t.stacks)
                {
                    std::fprintf(f, "s %u", n);
                    for (uintptr_t ip : stack)
                        if (ip)
                            place(ip);
                    std::fputc('\n', f);
                }
            }
            std::fclose(f);
        }
        for (T &t : all)
            CloseHandle(t.h);
        std::fprintf(stderr, "[profile] %u rounds in %.1f s\n", rounds, span);
    }
}

// The memory card is copied before every start; the newest 50 copies stay.
static void backUpSaves(const fs::path &card, const fs::path &dir)
{
    std::error_code ec;
    if (!fs::is_directory(card, ec))
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"start-%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    fs::create_directories(dir, ec);
    fs::copy(card, dir / name / L"mc0", fs::copy_options::recursive, ec);
    if (ec) // not even one good new copy: keep all the old ones
        return;
    std::vector<fs::path> old;
    for (const auto &e : fs::directory_iterator(dir, ec))
        if (e.is_directory(ec) && e.path().filename().wstring().rfind(L"start-", 0) == 0)
            old.push_back(e.path());
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 50 < old.size(); ++i)
        fs::remove_all(old[i], ec);
}

// True: this process only started the game (or said why it cannot) and should end.
bool ps2xWindowsLaunch(int argc)
{
    if (argc >= 2)
    {
        if (const char *dir = std::getenv("PS2X_LIVE_SNAP"))
            std::thread(profileThread, std::string(dir)).detach();
        return false;
    }
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const fs::path dir = fs::path(self).parent_path();
    std::error_code ec;

    const fs::path elf = dir / L"disc" / L"SLUS_209.83";
    HANDLE once = CreateMutexW(nullptr, FALSE, L"MusashiPortRunning");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        complain(L"The game is already running.");
        return true;
    }

    const fs::path base = fs::is_directory(dir.parent_path() / L"logs", ec) ? dir.parent_path() : dir;
    fs::create_directories(base / L"logs", ec);
    // This program again with these arguments; it ends before we go on. False: it could not be started.
    const auto run = [&](const std::wstring &args, const fs::path &log, DWORD &code)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        if (out != INVALID_HANDLE_VALUE)
        {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = si.hStdError = out;
        }
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + self + L"\" " + args;
        const BOOL ok = CreateProcessW(self.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
        if (out != INVALID_HANDLE_VALUE)
            CloseHandle(out);
        if (!ok)
        {
            complain(L"The game could not be started.");
            return false;
        }
        AllowSetForegroundWindow(pi.dwProcessId);
        WaitForSingleObject(pi.hProcess, INFINITE); // holds the "already running" mark
        code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    };
    DWORD code = 0;
    fs::path iso;
    if (!ps2xSetupReady(dir, iso)) // the first start
    {
        const fs::path log = base / L"logs" / L"setup.log";
        if (!run(L"--setup", log, code))
            return true;
        if (code != 78 || !ps2xSetupReady(dir, iso))
        {
            if (code != 0)
                complain(L"The setup stopped because of an error.\n\nDetails are in " + log.wstring());
            return true;
        }
    }

    backUpSaves(dir / L"disc" / L"mc0", base / L"saves-backup");
    const fs::path log = base / L"logs" / L"play.log";
    fs::rename(log, base / L"logs" / L"play_prev.log", ec);

    setDefault(L"PS2X_CD_IMAGE", iso.wstring());
    for (const wchar_t *on : {L"PS2X_PERF_LOG", L"PS2X_VU_COMPILED", L"PS2X_MTVU", L"PS2X_GS_PGS", L"PS2X_SIF_HWALIGN", L"PS2X_GS_STRIPS",
                              L"PS2X_GS_ROWLOCAL", L"PS2X_GS_TIGHT_SPANS", L"PS2X_GS_GPU"})
        setDefault(on, L"1");

    if (!run(L"\"" + elf.wstring() + L"\"", log, code))
        return true;
    if (code == 77) // the launcher's settings need a new start, now straight into the game
    {
        SetEnvironmentVariableW(L"PS2X_LAUNCHER", L"0");
        if (!run(L"\"" + elf.wstring() + L"\"", log, code))
            return true;
    }
    if (code != 0)
        complain(L"The game stopped because of an error.\n\nDetails are in " + log.wstring());
    return true;
}
