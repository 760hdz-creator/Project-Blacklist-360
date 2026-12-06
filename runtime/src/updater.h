// Update check and in-game update (F1 menu, Update tab, and a notification at startup).
// Asks the forge for the latest release of the port's repository:
//   https://git.8gramlabs.com/api/v1/repos/<repo>/releases/latest
// (repo: SCDA_UPDATE_REPO, [Update] Repo= in settings.ini overrides it; SCDA_UPDATE_API=<full URL>
// replaces the whole URL for tests, plain http allowed only then). A strictly higher tag than this
// build's version (SCDA_VERSION) is an update. Install: the release asset BlacklistRecomp-Setup-*.exe
// is downloaded to %TEMP% (a short download is deleted, never run) and started as
// "--update --dir <this exe's folder> --play"; the game then exits. The setup replaces the program
// only: game data, settings and saves stay.
#pragma once
#include <string>

namespace updater {

enum class State { Idle, Checking, UpToDate, Available, NoReleases, Failed, Downloading, Installing };

struct Status
{
    State state = State::Idle;
    std::string latest;   // the release's version ("0.2.0", tag without a leading v), once checked
    std::string title;    // the release's name
    std::string notes;    // the release's description
    std::string assetUrl; // the setup's download URL (empty: the release has no setup for Windows)
    std::string error;    // Failed: why
    unsigned long long done = 0, total = 0; // Downloading: bytes
};

const char* CurrentVersion();
const std::string& Repo();
// https://git.8gramlabs.com/<repo>/releases (the release list).
std::string ReleasePageUrl();
Status Get();
void Check();   // in the background; ignored while a check or an install runs
void Install(); // Available with an asset: download and start the setup in the background, then exit
void OpenReleasePage();
// Startup check: release builds only, never for scripted runs or RecompLauncher installs.
bool CheckAtStartup();
// Started by RecompLauncher (RECOMPLAUNCHER=1): it installs the updates, the game must not update itself.
bool ManagedByRecompLauncher();

// Pure helpers (tests).
// <0, 0, >0 like strcmp; numeric fields ("0.10.0" > "0.9.1"), a leading v ignored, missing fields 0.
int CompareVersions(const std::string& a, const std::string& b);
// The string value of "key" in a JSON object at or after `from` (first match), unescaped; empty if absent.
std::string JsonString(const std::string& json, const std::string& key, size_t from = 0);
// The browser_download_url of the first asset whose name starts with `prefix` and ends with `suffix`.
std::string FindAsset(const std::string& releaseJson, const std::string& prefix, const std::string& suffix);

} // namespace updater
