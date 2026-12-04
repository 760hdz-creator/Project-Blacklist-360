// BlacklistRecomp-Setup.exe: installer and launcher for Blacklist Recomp in one program.
//
//   (no arguments)            the launcher window: set up from the discs, play, settings, updates
//   --install --disc1 <iso> --disc2 <iso> --tu <file> --dir <folder> [--no-shortcuts]   headless install
//   --update --dir <folder> [--play]     replace the program in an install (what the in-game and
//                                        launcher updaters start); game data, settings, saves stay
//   --verify --dir <folder>              check an install
//   --check-update                       print the forge's latest release
//   RecompLauncher (recomplauncher.json): --prepare --disc1=.. --disc2=.. --tu=.. --data=<folder>
//                                         prints "progress <0..1> <text>" lines; --play --data=<folder>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <string>
#include "core.h"
#include "ui.h"

namespace {

void Out(const std::string& s)
{
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s.data(), DWORD(s.size()), &w, nullptr);
}

// Headless: events as plain lines.
void EmitPlain(const std::string& json)
{
    const std::string ev = core::JsonString(json, "ev");
    if (ev == "progress")
        return;
    const std::string text = core::JsonString(json, "text");
    Out((ev == "status" ? "== " : ev == "done" ? "DONE " : "") + text + "\n");
}

// RecompLauncher --prepare: "progress <fraction> <text>" lines.
std::string g_lastText = "Starting";
double g_lastFrac = 0;
void EmitPrepare(const std::string& json)
{
    const std::string ev = core::JsonString(json, "ev");
    if (ev == "progress")
    {
        const size_t p = json.find("\"pct\":");
        g_lastFrac = p == std::string::npos ? g_lastFrac : atof(json.c_str() + p + 6) / 100.0;
    }
    else if (ev == "status" || ev == "log")
        g_lastText = core::JsonString(json, "text");
    else if (ev == "done")
    {
        Out(core::JsonString(json, "text") + "\n");
        return;
    }
    char b[32];
    snprintf(b, sizeof b, "progress %.3f ", g_lastFrac);
    Out(b + g_lastText + "\n");
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool install = false, update = false, verify = false, prepare = false, play = false, check = false, shortcuts = true;
    core::InstallArgs ia;
    std::wstring data;
    // "--key value" or "--key=value"
    auto value = [&](int& i, const wchar_t* key, std::wstring& out)
    {
        const size_t n = wcslen(key);
        if (!wcsncmp(argv[i], key, n) && argv[i][n] == L'=')
            return out = argv[i] + n + 1, true;
        if (!wcscmp(argv[i], key) && i + 1 < argc)
            return out = argv[++i], true;
        return false;
    };
    for (int i = 1; i < argc; i++)
    {
        if (!wcscmp(argv[i], L"--install")) install = true;
        else if (!wcscmp(argv[i], L"--update")) update = true;
        else if (!wcscmp(argv[i], L"--verify")) verify = true;
        else if (!wcscmp(argv[i], L"--prepare")) prepare = true;
        else if (!wcscmp(argv[i], L"--play")) play = true;
        else if (!wcscmp(argv[i], L"--check-update")) check = true;
        else if (!wcscmp(argv[i], L"--no-shortcuts")) shortcuts = false;
        else if (value(i, L"--disc1", ia.disc1) || value(i, L"--disc2", ia.disc2) || value(i, L"--tu", ia.tu) || value(i, L"--dir", ia.dir) ||
                 value(i, L"--data", data))
            continue;
    }
    if (!data.empty())
    {
        core::g_portable = true; // RecompLauncher's folder: it keeps the copy and brings the updates
        ia.dir = data;
    }
    ia.desktop = ia.startMenu = shortcuts;

    if (prepare)
    {
        core::Emit = EmitPrepare;
        if (ia.dir.empty())
            return Out("--prepare needs --data=<folder>\n"), 2;
        if (core::IsInstallDir(ia.dir))
        {
            if (core::InstalledVersion(ia.dir) == core::Version())
                return Out("progress 1 Already set up\n"), 0;
            return core::Update(ia.dir) ? 0 : 1; // a new release over the same game data
        }
        if (ia.disc1.empty() || ia.disc2.empty() || ia.tu.empty())
            return Out("--prepare needs --disc1, --disc2 and --tu\n"), 2;
        return core::Install(ia) ? 0 : 1;
    }
    if (install)
    {
        core::Emit = EmitPlain;
        if (ia.disc1.empty() || ia.disc2.empty() || ia.tu.empty() || ia.dir.empty())
            return Out("--install needs --disc1, --disc2, --tu and --dir\n"), 2;
        return core::Install(ia) ? 0 : 1;
    }
    if (verify)
    {
        core::Emit = EmitPlain;
        return core::Verify(ia.dir.empty() ? core::FindInstall() : ia.dir) ? 0 : 1;
    }
    if (check)
    {
        const core::Release r = core::CheckRelease();
        Out(r.none ? "no release published\n"
            : !r.ok ? "check failed: " + r.error + "\n"
                    : "latest " + r.tag + (r.newer ? " (newer)" : " (not newer)") + " asset " + r.assetUrl + "\n");
        return r.ok ? 0 : 1;
    }
    if (update)
    {
        // Started by an updater: show progress in the window when there is one, else headless.
        const std::wstring dir = ia.dir.empty() ? core::FindInstall() : ia.dir;
        if (core::g_portable)
        {
            core::Emit = EmitPlain;
            const bool ok = core::Update(dir);
            return ok && play ? (core::Play(dir) ? 0 : 3) : ok ? 0 : 1;
        }
        return ui::RunUpdate(dir, play);
    }
    if (play && !install)
    {
        const std::wstring dir = ia.dir.empty() ? core::FindInstall() : ia.dir;
        if (!core::IsInstallDir(dir))
            return 2; // recomplauncher.json exit_codes: not set up
        return core::Play(dir) ? 0 : 3;
    }
    // [Launcher] SkipLauncher=1 in the game's settings.ini (launcher Video panel or in-game F1, Update): an installed
    // game starts at once. Shift held at start shows the launcher anyway.
    if (argc <= 1 && !(GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
        GetPrivateProfileIntW(L"Launcher", L"SkipLauncher", 0, core::SettingsIni().c_str()))
    {
        const std::wstring dir = core::FindInstall();
        if (core::IsInstallDir(dir) && core::Play(dir))
            return 0;
    }
    return ui::Run();
}
