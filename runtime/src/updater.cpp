#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <runtime.h>
#include <settings.h>
#include "updater.h"
#include <cstring>

#ifndef SCDA_VERSION
#define SCDA_VERSION "0.0.0"
#endif
#ifndef SCDA_UPDATE_REPO
#define SCDA_UPDATE_REPO "" // no release feed: update check off
#endif
#ifndef SCDA_RELEASE_BUILD
#define SCDA_RELEASE_BUILD 0
#endif

namespace updater {

namespace {

constexpr const char* kForge = "https://git.8gramlabs.com";
constexpr const char* kAssetPrefix = "BlacklistRecomp-Setup";

std::mutex g_mutex;
Status g_status;

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

void Set(const Status& s)
{
    std::lock_guard lock(g_mutex);
    g_status = s;
}

// The releases/latest URL; `testUrl` true when SCDA_UPDATE_API replaced it (http allowed).
std::string ApiUrl(bool& testUrl)
{
    if (const char* t = getenv("SCDA_UPDATE_API"); t && *t)
    {
        testUrl = true;
        return t;
    }
    testUrl = false;
    return std::string(kForge) + "/api/v1/repos/" + Repo() + "/releases/latest";
}

// GET `url`. Body to `body`, or to the file `to` (then deleted unless the whole Content-Length
// arrived). `progress` (optional) gets bytes done/total. false with `error` set on any failure;
// `statusCode` is the HTTP status when one came back.
bool HttpGet(const std::string& url, bool allowHttp, DWORD& statusCode, std::string* body, const std::wstring* to, std::string& error,
             void (*progress)(unsigned long long, unsigned long long) = nullptr)
{
    statusCode = 0;
    const std::wstring wurl = Widen(url);
    URL_COMPONENTS uc{ sizeof uc };
    wchar_t host[256], path[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    wchar_t extra[2048];
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
    {
        error = "bad URL";
        return false;
    }
    const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !allowHttp)
    {
        error = "refusing a plain http URL";
        return false;
    }
    const std::wstring fullPath = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    const std::wstring agent = Widen(std::string("BlacklistRecomp/") + SCDA_VERSION);
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET connect = session ? WinHttpConnect(session, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0) : nullptr;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", fullPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     secure ? WINHTTP_FLAG_SECURE : 0)
                                : nullptr;
    bool ok = false;
    FILE* f = nullptr;
    unsigned long long total = 0, want = 0;
    bool sized = false;
    if (request)
    {
        WinHttpSetTimeouts(request, 10000, 10000, 15000, 60000);
        DWORD size = sizeof(statusCode);
        if (WinHttpSendRequest(request, L"Accept: application/json\r\n", DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr) &&
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &size,
                                WINHTTP_NO_HEADER_INDEX))
        {
            ok = statusCode == 200;
            if (!ok)
                error = "the forge answered " + std::to_string(statusCode);
            wchar_t len[32];
            DWORD lenSize = sizeof(len);
            if (ok && WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &lenSize, WINHTTP_NO_HEADER_INDEX))
            {
                want = _wcstoui64(len, nullptr, 10);
                sized = want > 0;
            }
            if (ok && to && !(f = _wfopen(to->c_str(), L"wb")))
            {
                ok = false;
                error = "cannot write the download";
            }
            std::vector<char> chunk(1 << 16);
            while (ok)
            {
                DWORD read = 0;
                if (!WinHttpReadData(request, chunk.data(), DWORD(chunk.size()), &read))
                {
                    ok = false;
                    error = "the connection broke (error " + std::to_string(GetLastError()) + ")";
                    break;
                }
                if (!read)
                    break;
                total += read;
                if (f)
                {
                    if (fwrite(chunk.data(), 1, read, f) != read)
                    {
                        ok = false;
                        error = "disk write failed";
                    }
                    if (progress)
                        progress(total, want);
                }
                else if (body)
                {
                    body->append(chunk.data(), read);
                    if (body->size() > (4u << 20))
                        break; // a release description, not a download
                }
            }
            if (ok && sized && total != want)
            {
                ok = false;
                error = "the download stopped early";
            }
        }
        else
            error = "no connection to the forge (error " + std::to_string(GetLastError()) + ")";
    }
    else
        error = "no connection to the forge (error " + std::to_string(GetLastError()) + ")";
    if (f && fclose(f))
        ok = false;
    if (to && !ok)
        DeleteFileW(to->c_str()); // never run half a download
    if (request)
        WinHttpCloseHandle(request);
    if (connect)
        WinHttpCloseHandle(connect);
    if (session)
        WinHttpCloseHandle(session);
    return ok;
}

void RunCheck()
{
    Status s;
    if (Repo().empty() && !getenv("SCDA_UPDATE_API"))
    {
        s.state = State::NoReleases; // no feed configured
        Set(s);
        return;
    }
    bool testUrl = false;
    const std::string api = ApiUrl(testUrl);
    DWORD code = 0;
    std::string body, error;
    if (!HttpGet(api, testUrl, code, &body, nullptr, error))
    {
        if (code == 404)
            s.state = State::NoReleases; // releases/latest ignores drafts and prereleases
        else
        {
            s.state = State::Failed;
            s.error = error;
        }
    }
    else
    {
        s.latest = JsonString(body, "tag_name");
        if (!s.latest.empty() && (s.latest[0] == 'v' || s.latest[0] == 'V'))
            s.latest.erase(0, 1);
        s.title = JsonString(body, "name");
        s.notes = JsonString(body, "body");
        s.assetUrl = FindAsset(body, kAssetPrefix, ".exe");
        if (s.latest.empty())
        {
            s.state = State::Failed;
            s.error = "the release has no tag";
        }
        else
            s.state = CompareVersions(s.latest, CurrentVersion()) > 0 ? State::Available : State::UpToDate;
    }
    RuntimeLog("[update] %s: state %d latest '%s' asset '%s'%s%s\n", api.c_str(), int(s.state), s.latest.c_str(), s.assetUrl.c_str(),
               s.error.empty() ? "" : " ", s.error.c_str());
    Set(s);
    // Test hook: SCDA_UPDATE_INSTALL=1 with a SCDA_UPDATE_API feed installs at once (no menu click).
    if (testUrl && getenv("SCDA_UPDATE_INSTALL") && s.state == State::Available)
        Install();
}

void Progress(unsigned long long done, unsigned long long total)
{
    std::lock_guard lock(g_mutex);
    g_status.done = done;
    g_status.total = total;
}

void RunInstall(Status s)
{
    bool testUrl = false;
    ApiUrl(testUrl);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring setup = std::wstring(tmp) + L"BlacklistRecomp-Setup-" + Widen(s.latest) + L".exe";
    DWORD code = 0;
    std::string error;
    RuntimeLog("[update] downloading %s\n", s.assetUrl.c_str());
    if (!HttpGet(s.assetUrl, testUrl, code, nullptr, &setup, error, Progress))
    {
        s.state = State::Failed;
        s.error = "download failed: " + error;
        RuntimeLog("[update] %s\n", s.error.c_str());
        Set(s);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    dir.resize(dir.find_last_of(L"\\/"));
    std::wstring cmd = L"\"" + setup + L"\" --update --dir \"" + dir + L"\" --play";
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        s.state = State::Failed;
        s.error = "could not start the setup (error " + std::to_string(GetLastError()) + ")";
        RuntimeLog("[update] %s\n", s.error.c_str());
        Set(s);
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    s.state = State::Installing;
    Set(s);
    RuntimeLog("[update] setup started for %s: exiting\n", s.latest.c_str());
    Sleep(300);
    ExitProcess(0); // the setup waits for this exe to unlock, replaces it and starts the game again
}

} // namespace

const char* CurrentVersion() { return SCDA_VERSION; }

const std::string& Repo()
{
    static const std::string repo = []
    {
        std::string r = LoadUpdateSettings(SettingsPath()).repo;
        return r.empty() ? std::string(SCDA_UPDATE_REPO) : r;
    }();
    return repo;
}

std::string ReleasePageUrl() { return std::string(kForge) + "/" + Repo() + "/releases"; }

Status Get()
{
    std::lock_guard lock(g_mutex);
    return g_status;
}

void Check()
{
    {
        std::lock_guard lock(g_mutex);
        if (g_status.state == State::Checking || g_status.state == State::Downloading || g_status.state == State::Installing)
            return;
        g_status = Status{ State::Checking };
    }
    std::thread(RunCheck).detach();
}

void Install()
{
    if (ManagedByRecompLauncher())
        return; // RecompLauncher updates its installs
    Status s;
    {
        std::lock_guard lock(g_mutex);
        if (g_status.state != State::Available || g_status.assetUrl.empty())
            return;
        g_status.state = State::Downloading;
        g_status.done = g_status.total = 0;
        s = g_status;
    }
    std::thread(RunInstall, s).detach();
}

void OpenReleasePage()
{
    const std::wstring url = Widen(ReleasePageUrl());
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool ManagedByRecompLauncher()
{
    const char* v = getenv("RECOMPLAUNCHER");
    return v && *v && strcmp(v, "0") != 0;
}

bool CheckAtStartup()
{
    if (getenv("SCDA_UPDATE_CHECK"))
        return true; // forced (tests)
    if (!SCDA_RELEASE_BUILD || ManagedByRecompLauncher() || getenv("SCDA_AUTOPRESS") || getenv("SCDA_NO_UPDATE_CHECK") || getenv("BL_HIDDEN"))
        return false; // dev builds and scripted runs never ask the forge on their own
    return LoadUpdateSettings(SettingsPath()).checkOnStart;
}

int CompareVersions(const std::string& a, const std::string& b)
{
    size_t i = !a.empty() && (a[0] == 'v' || a[0] == 'V'), j = !b.empty() && (b[0] == 'v' || b[0] == 'V');
    while (i < a.size() || j < b.size())
    {
        unsigned long x = 0, y = 0;
        while (i < a.size() && isdigit((unsigned char)a[i]))
            x = x * 10 + unsigned(a[i++] - '0');
        while (j < b.size() && isdigit((unsigned char)b[j]))
            y = y * 10 + unsigned(b[j++] - '0');
        if (x != y)
            return x < y ? -1 : 1;
        // Next field: past the '.', stop at anything else (a "-rc1" or "+hash" suffix is ignored).
        i = i < a.size() && a[i] == '.' ? i + 1 : a.size();
        j = j < b.size() && b[j] == '.' ? j + 1 : b.size();
    }
    return 0;
}

std::string JsonString(const std::string& json, const std::string& key, size_t from)
{
    const std::string quoted = "\"" + key + "\"";
    size_t p = json.find(quoted, from);
    if (p == std::string::npos)
        return {};
    p = json.find_first_not_of(" \t\r\n", p + quoted.size());
    if (p == std::string::npos || json[p] != ':')
        return {};
    p = json.find_first_not_of(" \t\r\n", p + 1);
    if (p == std::string::npos || json[p] != '"')
        return {};
    std::string out;
    for (p++; p < json.size() && json[p] != '"'; p++)
    {
        if (json[p] == '\\' && p + 1 < json.size())
        {
            const char e = json[++p];
            out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'u' ? '?' : e;
            if (e == 'u')
                p += 4; // non-ASCII in a release name: shown as '?'
        }
        else
            out += json[p];
    }
    return out;
}

std::string FindAsset(const std::string& json, const std::string& prefix, const std::string& suffix)
{
    size_t p = json.find("\"assets\"");
    if (p == std::string::npos)
        return {};
    for (;;)
    {
        p = json.find("\"name\"", p);
        if (p == std::string::npos)
            return {};
        const std::string name = JsonString(json, "name", p);
        p += 6;
        if (name.size() >= prefix.size() + suffix.size() && !name.compare(0, prefix.size(), prefix) &&
            !name.compare(name.size() - suffix.size(), suffix.size(), suffix))
            return JsonString(json, "browser_download_url", p);
    }
}

} // namespace updater
