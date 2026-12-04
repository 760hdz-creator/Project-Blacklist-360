// Blacklist Recomp launcher core: install from the player's discs and title update, update an
// install, start the game, ask the forge for a newer release. No window here: progress and messages
// go through Emit (the UI forwards them to the page; headless modes print them).
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace core {

// Every event is one JSON object: {"ev":"log","text":..,"tone":..}, {"ev":"progress","pct":..},
// {"ev":"status","text":..,"tone":..}, {"ev":"done","op":..,"ok":..,"text":..}, {"ev":"update",..}.
// Set by the front end before any call; called from worker threads.
extern void (*Emit)(const std::string& json);

extern std::atomic<bool> g_cancel;
extern bool g_portable; // RecompLauncher's data folder: no registry, shortcuts, launcher copy or updates

const wchar_t* Version();
std::string VersionUtf8();

std::string Utf8(const std::wstring& s);
std::wstring Wide(const std::string& s);
std::string JsonEscape(const std::string& s);
std::string JsonString(const std::string& json, const std::string& key, size_t from = 0);
int CompareVersions(const std::string& a, const std::string& b);

// Install layout: <dir>\blacklist.exe, <dir>\launcher.exe (this program), <dir>\game\ (merged discs,
// default.img, content_packages), <dir>\version.txt.
bool IsInstallDir(const std::wstring& dir);
std::wstring FindInstall();           // registry record, else this exe's folder; empty when none
std::wstring DefaultInstallDir();     // %USERPROFILE%\Games\BlacklistRecomp
std::wstring InstalledVersion(const std::wstring& dir);
std::wstring SettingsIni();           // %LOCALAPPDATA%\BlacklistRecomp\settings.ini (the game's)
std::wstring SavesDir();              // %LOCALAPPDATA%\BlacklistRecomp

struct InstallArgs
{
    std::wstring disc1, disc2, tu, dir;
    bool desktop = true, startMenu = true;
};
// Blocking (run it on a worker thread). Emits progress; ends with a "done" event.
bool Install(const InstallArgs& a);
// Replaces blacklist.exe (and launcher.exe) in an install with the embedded ones; game data stay.
// Waits up to 15 s for the running game or launcher to close.
bool Update(const std::wstring& dir);
// Hashes default.img and checks the program files.
bool Verify(const std::wstring& dir);
// Starts the game; false if it could not.
bool Play(const std::wstring& dir);

// Forge releases.
struct Release
{
    bool ok = false, newer = false, none = false;
    std::string tag, title, notes, assetUrl, error;
};
Release CheckRelease();
// Downloads the setup asset to %TEMP% and starts it with "--update --dir <dir>" (+ --play). The
// caller exits afterwards. false with `error` set when the download or start failed.
bool DownloadAndRunSetup(const Release& r, const std::wstring& dir, bool play, std::string& error);

} // namespace core
