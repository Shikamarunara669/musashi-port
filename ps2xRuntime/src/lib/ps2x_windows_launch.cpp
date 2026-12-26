// Double-clicking the Windows build: it starts itself again with the game's files, the settings it needs and a log file,
// so no console window or batch file is involved. Started with arguments (tests), it does nothing.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static void setDefault(const wchar_t *name, const std::wstring &value)
{
    if (GetEnvironmentVariableW(name, nullptr, 0) == 0)
        SetEnvironmentVariableW(name, value.c_str());
}

static void complain(const std::wstring &text)
{
    MessageBoxW(nullptr, text.c_str(), L"Musashi", MB_OK | MB_ICONERROR);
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
        return false;
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const fs::path dir = fs::path(self).parent_path();
    std::error_code ec;

    const fs::path elf = dir / L"disc" / L"SLUS_209.83";
    fs::path iso;
    for (const auto &e : fs::directory_iterator(dir, ec))
    {
        std::wstring ext = e.path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".iso" && e.path().filename().wstring().rfind(L"._", 0) != 0)
            iso = e.path();
    }
    if (!fs::exists(elf, ec) || iso.empty())
    {
        complain(L"The game's files are missing.\n\nNext to Musashi.exe there must be your disc image (.iso) and the folder \"disc\" with SLUS_209.83 in it.");
        return true;
    }
    HANDLE once = CreateMutexW(nullptr, FALSE, L"MusashiPortRunning");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        complain(L"The game is already running.");
        return true;
    }

    const fs::path base = fs::is_directory(dir.parent_path() / L"logs", ec) ? dir.parent_path() : dir;
    backUpSaves(dir / L"disc" / L"mc0", base / L"saves-backup");
    fs::create_directories(base / L"logs", ec);
    const fs::path log = base / L"logs" / L"play.log";
    fs::rename(log, base / L"logs" / L"play_prev.log", ec);

    setDefault(L"PS2X_CD_IMAGE", iso.wstring());
    for (const wchar_t *on : {L"PS2X_PERF_LOG", L"PS2X_VU_COMPILED", L"PS2X_MTVU", L"PS2X_GS_PGS", L"PS2X_SIF_HWALIGN", L"PS2X_GS_STRIPS",
                              L"PS2X_GS_ROWLOCAL", L"PS2X_GS_TIGHT_SPANS", L"PS2X_GS_GPU"})
        setDefault(on, L"1");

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
    std::wstring cmd = L"\"" + self + L"\" \"" + elf.wstring() + L"\"";
    if (!CreateProcessW(self.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
    {
        complain(L"The game could not be started.");
        return true;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    WaitForSingleObject(pi.hProcess, INFINITE); // holds the "already running" mark
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    if (code != 0)
        complain(L"The game stopped because of an error.\n\nDetails are in " + log.wstring());
    return true;
}
