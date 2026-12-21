// The launcher window: "PALADIN // 4E-SMI", a Fourth Echelon mission-interface look drawn with Dear
// ImGui on Direct3D 11. Borderless and resizable (the edges resize, the header drags, the X closes).
//   left:   the command deck, six slots (labels editable: double-click one, or EDIT LABELS)
//   right:  the wireframe globe (drag to turn it), or the open panel (install, video, controls, update)
//   bottom: telemetry: status light, progress bar, the log of what the launcher does
// Fonts are Windows' own (Bahnschrift, Consolas); sounds are synthesized (no files).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "core.h"
#include "../../runtime/include/display_devices.h"
#include "../../runtime/include/steam_shortcut.h"
#include <SDL3/SDL.h>
#include "resource.h"
#include "ui.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace ui {
namespace {

constexpr float PI = 3.14159265f;

// ---- palette (the design's CSS tokens) ----
ImU32 Rgba(int r, int g, int b, float a = 1.0f) { return IM_COL32(r, g, b, int(a * 255.0f + 0.5f)); }
const ImU32 kVoid = Rgba(2, 5, 9), kCyan = Rgba(0, 229, 255), kGreen = Rgba(0, 255, 102), kAmber = Rgba(255, 179, 0),
            kCrimson = Rgba(255, 59, 48), kText = Rgba(216, 246, 255), kMuted = Rgba(104, 148, 168), kWhite = Rgba(255, 255, 255);
ImU32 Cyan(float a) { return Rgba(0, 229, 255, a); }
ImU32 Green(float a) { return Rgba(0, 255, 102, a); }

// ---- window / device ----
HWND g_hwnd;
ID3D11Device* g_dev;
ID3D11ShaderResourceView* g_iconSrv; // the app icon (IDI_APP) for the header logo
ID3D11DeviceContext* g_ctx;
IDXGISwapChain1* g_swap;
ID3D11RenderTargetView* g_rtv;
float g_s = 1.0f;          // DPI scale
bool g_rebuildFonts;
bool g_quit;
ImFont *g_fDisplay, *g_fDisplaySm, *g_fUi, *g_fMono, *g_fMonoSm;
float g_captionBottom;     // header bottom in client pixels: drags the window
bool g_overInteractive;    // an ImGui item is under the mouse: not a drag area
float g_brandEnd;          // right end of the header title: the pills never overlap it

// ---- launcher state ----
std::wstring g_dir;        // the install, empty when none
std::mutex g_evMutex;
std::deque<std::string> g_events;
struct LogLine { std::string time, text; ImU32 col; };
std::vector<LogLine> g_log;
bool g_logScroll;
std::string g_statusText = "SMI TELEMETRY // SYSTEM IDLE";
ImU32 g_statusCol = kGreen;
float g_progress = 100.0f;
std::atomic<bool> g_busy;
std::string g_busyOp;

core::Release g_release;
std::atomic<int> g_releaseState; // 0 checking, 1 done
bool g_updateRunning;

enum Panel { PanelMap, PanelInstall, PanelVideo, PanelControls, PanelUpdate, PanelLog, PanelReadme } g_panel = PanelMap;

// install form
char g_disc1[1024], g_disc2[1024], g_tu[1024], g_instDir[1024];
bool g_scDesktop = true, g_scStart = true;

// ---- settings files ----
std::wstring LauncherIni() { return core::SavesDir() + L"\\launcher.ini"; }
std::string IniGet(const std::wstring& file, const char* sec, const char* key, const char* def)
{
    wchar_t b[512];
    GetPrivateProfileStringW(core::Wide(sec).c_str(), core::Wide(key).c_str(), core::Wide(def).c_str(), b, 512, file.c_str());
    return core::Utf8(b);
}
void IniSet(const std::wstring& file, const char* sec, const char* key, const std::string& v)
{
    CreateDirectoryW(core::SavesDir().c_str(), nullptr);
    WritePrivateProfileStringW(core::Wide(sec).c_str(), core::Wide(key).c_str(), core::Wide(v).c_str(), file.c_str());
}

// ---- synthesized UI sounds (the design's Web Audio blips), played with PlaySound from memory ----
struct Sound { std::vector<uint8_t> wav; };
Sound g_sHover, g_sConfirm, g_sExit, g_sPing;
bool g_sfx = true;

Sound MakeSound(float seconds, float gain, float (*freq)(float t), bool triangle)
{
    const int rate = 44100, n = int(seconds * rate);
    Sound s;
    s.wav.resize(44 + n * 2);
    auto put32 = [&](size_t o, uint32_t v) { memcpy(&s.wav[o], &v, 4); };
    auto put16 = [&](size_t o, uint16_t v) { memcpy(&s.wav[o], &v, 2); };
    memcpy(&s.wav[0], "RIFF", 4);
    put32(4, uint32_t(36 + n * 2));
    memcpy(&s.wav[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 1);
    put32(24, rate);
    put32(28, rate * 2);
    put16(32, 2);
    put16(34, 16);
    memcpy(&s.wav[36], "data", 4);
    put32(40, uint32_t(n * 2));
    double phase = 0;
    for (int i = 0; i < n; i++)
    {
        const float t = float(i) / rate;
        phase += freq(t) / rate;
        const double fr = phase - std::floor(phase);
        const double w = triangle ? 4.0 * std::fabs(fr - 0.5) - 1.0 : std::sin(2 * PI * fr);
        const double env = gain * std::exp(-6.0 * t / seconds) * std::min(1.0, i / 40.0); // decay, no click at the start
        put16(44 + i * 2, uint16_t(int16_t(w * env * 32767)));
    }
    return s;
}

void InitSounds()
{
    g_sHover = MakeSound(0.032f, 0.06f, [](float t) { return 1450.0f * std::pow(920.0f / 1450.0f, std::min(t / 0.028f, 1.0f)); }, false);
    g_sConfirm = MakeSound(0.17f, 0.14f, [](float t) { return t < 0.055f ? 760.0f : 1140.0f; }, true);
    g_sExit = MakeSound(0.17f, 0.14f, [](float t) { return 520.0f * std::pow(210.0f / 520.0f, std::min(t / 0.14f, 1.0f)); }, true);
    g_sPing = MakeSound(0.5f, 0.08f, [](float t) { return 1780.0f * std::pow(1720.0f / 1780.0f, std::min(t / 0.45f, 1.0f)); }, false);
}
void Play(const Sound& s)
{
    if (g_sfx)
        PlaySoundW((LPCWSTR)s.wav.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ---- log / events ----
void AddLog(const std::string& text, ImU32 col)
{
    char t[16];
    time_t now = time(nullptr);
    tm lt;
    localtime_s(&lt, &now);
    strftime(t, sizeof t, "%H:%M:%S", &lt);
    g_log.push_back({ t, text, col });
    if (g_log.size() > 500)
        g_log.erase(g_log.begin());
    g_logScroll = true;
}
ImU32 ToneCol(const std::string& tone)
{
    return tone == "success" ? kGreen : tone == "warn" ? kAmber : tone == "dispatch" ? kCyan : Rgba(188, 233, 247);
}
void SetStatus(const std::string& text, ImU32 col)
{
    g_statusText = text;
    g_statusCol = col;
}
void EmitQueue(const std::string& json)
{
    std::lock_guard l(g_evMutex);
    g_events.push_back(json);
}
void OnDone(const std::string& op, bool ok);
void DrainEvents()
{
    std::deque<std::string> evs;
    {
        std::lock_guard l(g_evMutex);
        evs.swap(g_events);
    }
    for (auto& j : evs)
    {
        const std::string ev = core::JsonString(j, "ev");
        if (ev == "log")
            AddLog(core::JsonString(j, "text"), ToneCol(core::JsonString(j, "tone")));
        else if (ev == "status")
        {
            std::string t = core::JsonString(j, "text");
            for (auto& c : t)
                c = char(toupper((unsigned char)c));
            SetStatus(t, ToneCol(core::JsonString(j, "tone")));
        }
        else if (ev == "progress")
        {
            const size_t p = j.find("\"pct\":");
            if (p != std::string::npos)
                g_progress = float(atof(j.c_str() + p + 6));
        }
        else if (ev == "done")
        {
            const bool ok = j.find("\"ok\":true") != std::string::npos;
            AddLog(core::JsonString(j, "text"), ok ? kGreen : kAmber);
            OnDone(core::JsonString(j, "op"), ok);
        }
        else if (ev == "release")
        {
            const core::Release& r = g_release;
            if (r.none)
                AddLog("Uplink: no release published yet. You are on " + core::VersionUtf8() + ".", Rgba(188, 233, 247));
            else if (!r.ok)
                AddLog("Uplink: update check failed (" + r.error + ").", kAmber);
            else if (r.newer)
            {
                AddLog("UPDATE AVAILABLE: " + r.tag + (r.title.empty() ? "" : " - " + r.title) + ". Press UPDATE in the header or the footer.", kAmber);
                Play(g_sPing);
            }
            else
                AddLog("Uplink: version " + core::VersionUtf8() + " is the latest.", kGreen);
        }
    }
}

void RunWorker(const char* op, std::function<void()> f)
{
    if (g_busy.exchange(true))
        return;
    g_busyOp = op;
    g_progress = 0;
    std::thread([f] {
        f();
        g_busy = false;
    }).detach();
}

void OnDone(const std::string& op, bool ok)
{
    if (op == "install" && ok)
    {
        g_dir = core::Wide(g_instDir);
        g_panel = PanelMap;
        Play(g_sPing);
        AddLog("Press LAUNCH GAME to play.", kGreen);
    }
    else if (op == "update" && ok && g_updateRunning)
        Play(g_sPing);
    else if (op == "verify")
        Play(ok ? g_sPing : g_sExit);
}

// ---- file dialogs ----
bool PickFile(char* out, size_t cap, const wchar_t* filter, const wchar_t* title)
{
    wchar_t buf[1024] = L"";
    MultiByteToWideChar(CP_UTF8, 0, out, -1, buf, 1024);
    OPENFILENAMEW of{ sizeof of };
    of.hwndOwner = g_hwnd;
    of.lpstrFilter = filter;
    of.lpstrFile = buf;
    of.nMaxFile = 1024;
    of.lpstrTitle = title;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of))
        return false;
    strncpy_s(out, cap, core::Utf8(buf).c_str(), _TRUNCATE);
    return true;
}
bool PickFolder(char* out, size_t cap)
{
    IFileOpenDialog* d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d))))
        return false;
    DWORD o;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Install Blacklist Recomp in");
    bool ok = false;
    IShellItem* item;
    if (SUCCEEDED(d->Show(g_hwnd)) && SUCCEEDED(d->GetResult(&item)))
    {
        PWSTR p;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
        {
            std::wstring dir = p;
            CoTaskMemFree(p);
            // A folder that is not already ours gets its own subfolder (never spill 12 GB into Desktop).
            if (!core::IsInstallDir(dir) && dir.find(L"BlacklistRecomp") == std::wstring::npos)
                dir += L"\\BlacklistRecomp";
            strncpy_s(out, cap, core::Utf8(dir).c_str(), _TRUNCATE);
            ok = true;
        }
        item->Release();
    }
    d->Release();
    return ok;
}

// ---- command deck ----
struct Slot { const char* tag; const char* defLabel; int hotspot; };
const Slot kSlots[6] = {
    { "SLOT 01", "LAUNCH GAME", 4 },        { "SLOT 02", "INSTALL GAME FILES", 0 }, { "SLOT 03", "RENDERER & VIDEO", 1 },
    { "SLOT 04", "INPUT & CONTROLS", 2 },   { "SLOT 05", "VERIFY INTEGRITY", 3 },   { "SLOT 06", "EXIT SMI", 4 },
};
char g_labels[6][32];
bool g_editAll;
int g_editOne = -1, g_activeSlot = -1;
int g_hoverSlot = -1;

void LoadLabels()
{
    for (int i = 0; i < 6; i++)
    {
        char k[8];
        snprintf(k, sizeof k, "Slot%d", i + 1);
        strncpy_s(g_labels[i], IniGet(LauncherIni(), "Labels", k, kSlots[i].defLabel).c_str(), _TRUNCATE);
    }
    g_sfx = IniGet(LauncherIni(), "Launcher", "Sfx", "1") != "0";
}
void SaveLabel(int i)
{
    char k[8];
    snprintf(k, sizeof k, "Slot%d", i + 1);
    std::string v = g_labels[i];
    for (auto& c : v)
        c = char(toupper((unsigned char)c));
    strncpy_s(g_labels[i], v.c_str(), _TRUNCATE);
    if (v.empty() || v == kSlots[i].defLabel)
    {
        if (v.empty())
            strncpy_s(g_labels[i], kSlots[i].defLabel, _TRUNCATE);
        WritePrivateProfileStringW(L"Labels", core::Wide(k).c_str(), nullptr, LauncherIni().c_str());
    }
    else
        IniSet(LauncherIni(), "Labels", k, v);
}

// ---- globe ----
struct Hotspot { const char* name; float lat, lon; const char* status; };
const Hotspot kHotspots[5] = {
    { "BENGHAZI // SAFEHOUSE", 32.1194f, 20.0868f, "DISC EXTRACTION READY" },
    { "LONDON // MI6 RELAY", 51.5074f, -0.1278f, "D3D11 PIPELINE SYNCED" },
    { "CHICAGO // GRID NODE 07", 41.8781f, -87.6298f, "CONTROLLER MAPPED" },
    { "TEHRAN // QUDS INTEL HUB", 35.6892f, 51.3890f, "SHA-256 CHECK STANDING BY" },
    { "FOURTH ECHELON // PALADIN", 38.8977f, -77.0365f, "PRIMARY DIRECTIVE ONLINE" },
};
const float kContinents[][2] = {
    { 60, -135 }, { 55, -125 }, { 50, -120 }, { 45, -122 }, { 38, -122 }, { 33, -117 }, { 25, -110 }, { 20, -102 }, { 62, -110 }, { 56, -100 },
    { 50, -95 }, { 45, -90 }, { 40, -85 }, { 35, -80 }, { 30, -82 }, { 26, -80 }, { 52, -75 }, { 46, -70 }, { 42, -71 }, { 38, -77 },
    { 48, -62 }, { 65, -90 }, { 68, -130 }, { 58, -150 }, { 10, -74 }, { 5, -76 }, { 0, -78 }, { -6, -79 }, { -12, -77 }, { -18, -70 },
    { -25, -70 }, { -33, -71 }, { -42, -72 }, { -52, -70 }, { 6, -60 }, { 0, -52 }, { -5, -38 }, { -12, -38 }, { -20, -40 }, { -23, -43 },
    { -30, -50 }, { -38, -57 }, { -46, -66 }, { -10, -62 }, { -16, -56 }, { -22, -58 }, { 37, -8 }, { 42, -8 }, { 43, 2 }, { 48, 2 },
    { 52, 5 }, { 55, 10 }, { 59, 10 }, { 63, 14 }, { 68, 18 }, { 60, 25 }, { 54, 18 }, { 50, 14 }, { 47, 16 }, { 45, 12 },
    { 41, 15 }, { 38, 23 }, { 42, 27 }, { 52, 30 }, { 58, 34 }, { 53, -2 }, { 56, -4 }, { 35, -5 }, { 36, 3 }, { 34, 10 },
    { 32, 15 }, { 31, 25 }, { 30, 32 }, { 22, 36 }, { 15, 40 }, { 10, 49 }, { 2, 45 }, { -5, 39 }, { -12, 40 }, { -20, 35 },
    { -26, 32 }, { -33, 26 }, { -34, 18 }, { -26, 15 }, { -17, 12 }, { -6, 12 }, { 4, 8 }, { 6, 0 }, { 10, -14 }, { 16, -16 },
    { 22, -16 }, { 28, -12 }, { 15, 15 }, { 5, 22 }, { -5, 25 }, { -15, 26 }, { 40, 32 }, { 41, 42 }, { 36, 38 }, { 32, 45 },
    { 26, 50 }, { 22, 58 }, { 16, 52 }, { 25, 66 }, { 20, 73 }, { 12, 76 }, { 8, 78 }, { 14, 80 }, { 21, 87 }, { 26, 90 },
    { 22, 94 }, { 14, 100 }, { 6, 102 }, { 1, 104 }, { 12, 108 }, { 20, 106 }, { 23, 114 }, { 28, 120 }, { 32, 121 }, { 36, 120 },
    { 39, 117 }, { 40, 124 }, { 36, 128 }, { 43, 132 }, { 48, 138 }, { 55, 136 }, { 60, 145 }, { 64, 165 }, { 66, 175 }, { 68, 140 },
    { 70, 110 }, { 68, 85 }, { 64, 65 }, { 58, 60 }, { 54, 75 }, { 52, 92 }, { 50, 108 }, { 45, 88 }, { 42, 74 }, { 38, 62 },
    { 34, 135 }, { 36, 139 }, { 42, 142 }, { -12, 131 }, { -15, 125 }, { -22, 114 }, { -28, 114 }, { -33, 116 }, { -34, 122 }, { -35, 137 },
    { -38, 145 }, { -33, 151 }, { -27, 153 }, { -19, 146 }, { -14, 143 }, { -18, 138 }, { -24, 133 }, { -6, 107 }, { -7, 112 }, { -2, 115 },
    { 1, 117 }, { -3, 120 }, { -5, 138 }, { -7, 145 }, { 14, 121 }, { 7, 125 },
};
float g_rotY = -1.25f, g_rotX = 0.28f, g_targetRotY = 1e9f, g_pulse;
int g_activeHotspot = 4;
bool g_dragging;

struct V3 { float x, y, z; };
V3 LatLon(float lat, float lon, float r)
{
    lat *= PI / 180;
    lon *= PI / 180;
    return { r * std::cos(lat) * std::sin(lon), -r * std::sin(lat), r * std::cos(lat) * std::cos(lon) };
}
V3 Rot(V3 p)
{
    const float cy = std::cos(g_rotY), sy = std::sin(g_rotY), cx = std::cos(g_rotX), sx = std::sin(g_rotX);
    const float x1 = p.x * cy - p.z * sy, z1 = p.x * sy + p.z * cy;
    return { x1, p.y * cx - z1 * sx, p.y * sx + z1 * cx };
}
void FocusHotspot(int i)
{
    g_activeHotspot = i;
    g_targetRotY = -kHotspots[i].lon * PI / 180;
}

void DrawGlobe(ImDrawList* dl, ImVec2 a, ImVec2 b, float dim)
{
    const float dt = ImGui::GetIO().DeltaTime;
    g_pulse += 0.045f * 60 * dt;
    if (!g_dragging)
    {
        if (g_targetRotY < 1e8f)
        {
            const float d = std::atan2(std::sin(g_targetRotY - g_rotY), std::cos(g_targetRotY - g_rotY));
            g_rotY += d * std::min(1.0f, 0.08f * 60 * dt);
            if (std::fabs(d) < 0.01f)
                g_targetRotY = 1e9f;
        }
        else
            g_rotY += 0.0032f * 60 * dt;
    }
    const ImVec2 c((a.x + b.x) * 0.5f, a.y + (b.y - a.y) * 0.48f);
    const float r = std::min(b.x - a.x, b.y - a.y) * 0.37f;
    auto A = [dim](ImU32 col)
    {
        ImVec4 v = ImGui::ColorConvertU32ToFloat4(col);
        v.w *= dim;
        return ImGui::ColorConvertFloat4ToU32(v);
    };
    // halo + degree ticks
    dl->AddCircle(c, r + 16 * g_s, A(Cyan(0.16f)), 96, 1.0f * g_s);
    for (int i = 0; i < 36; i++)
    {
        const float ang = i * PI / 18, in = r + (i % 3 == 0 ? 11 : 14) * g_s, out = r + 19 * g_s;
        dl->AddLine({ c.x + std::cos(ang) * in, c.y + std::sin(ang) * in }, { c.x + std::cos(ang) * out, c.y + std::sin(ang) * out },
                    A(Cyan(i % 3 == 0 ? 0.5f : 0.2f)), g_s);
    }
    // inclined orbit (dashed) + satellite
    const float rot = -0.34f, ca = std::cos(rot), sa = std::sin(rot);
    auto orbit = [&](float t)
    {
        const float x = std::cos(t) * r * 1.34f, y = std::sin(t) * r * 0.34f;
        return ImVec2(c.x + x * ca - y * sa, c.y + x * sa + y * ca);
    };
    for (int i = 0; i < 96; i += 2)
        dl->AddLine(orbit(i * 2 * PI / 96), orbit((i + 1) * 2 * PI / 96), A(Green(0.22f)), g_s);
    dl->AddCircleFilled(orbit(g_pulse * 0.45f), 2.8f * g_s, A(kGreen));
    // sphere: shaded body + rim
    // shaded body: discs shrinking toward the upper-left highlight, each inside the rim
    for (int i = 0; i < 7; i++)
    {
        const float k = i / 7.0f, off = r * 0.22f * k;
        dl->AddCircleFilled({ c.x - off * 0.7071f, c.y - off * 0.7071f }, r * (1.0f - k * 0.75f) - off * 0.3f,
                            A(i == 0 ? Rgba(4, 18, 32, 0.55f) : Cyan(0.022f + 0.012f * k)), 96);
    }
    dl->AddCircle(c, r, A(Cyan(0.55f)), 128, 1.3f * g_s);
    // latitude rings, meridians
    auto polyline = [&](auto pointAt, int n, ImU32 col, float th)
    {
        bool on = false;
        ImVec2 prev;
        for (int k = 0; k <= n; k++)
        {
            const V3 p = Rot(pointAt(k));
            const ImVec2 q(c.x + p.x, c.y + p.y);
            if (p.z > 0)
            {
                if (on)
                    dl->AddLine(prev, q, col, th);
                prev = q;
                on = true;
            }
            else
                on = false;
        }
    };
    for (int lat = -60; lat <= 60; lat += 30)
        polyline([&](int k) { return LatLon(float(lat), -180.0f + k * 6, r); }, 60, A(Cyan(lat == 0 ? 0.34f : 0.14f)), (lat == 0 ? 1.1f : 0.8f) * g_s);
    for (int lon = -180; lon < 180; lon += 30)
        polyline([&](int k) { return LatLon(-85.0f + k * 5, float(lon), r); }, 34, A(Cyan(0.14f)), 0.8f * g_s);
    // land
    for (auto& pt : kContinents)
    {
        const V3 p = Rot(LatLon(pt[0], pt[1], r));
        if (p.z > 0)
        {
            const float al = 0.25f + (p.z / r) * 0.65f, h = 1.3f * g_s;
            dl->AddRectFilled({ c.x + p.x - h, c.y + p.y - h }, { c.x + p.x + h, c.y + p.y + h }, A(Cyan(al)));
        }
    }
    // hotspots
    for (int i = 0; i < 5; i++)
    {
        const V3 p = Rot(LatLon(kHotspots[i].lat, kHotspots[i].lon, r));
        if (p.z <= -8)
            continue;
        const bool sel = i == g_activeHotspot;
        const ImVec2 q(c.x + p.x, c.y + p.y);
        const float ring = std::max(2.0f, ((sel ? 7.0f : 4.5f) + std::sin(g_pulse + i) * 2.2f)) * g_s;
        dl->AddCircle(q, ring, A(sel ? Green(0.7f) : Cyan(0.45f)), 32, 1.2f * g_s);
        dl->AddCircleFilled(q, (sel ? 3.2f : 2.2f) * g_s, A(sel ? kGreen : kCyan));
        if (sel && p.z > 10)
        {
            std::string n = kHotspots[i].name;
            n = n.substr(0, n.find(" //"));
            dl->AddText(g_fMonoSm, g_fMonoSm->FontSize, { q.x + 8 * g_s, q.y - 5 * g_s }, A(kGreen), n.c_str());
        }
    }
}

// ---- drawing helpers ----
void Chamfer(ImDrawList* dl, ImVec2 a, ImVec2 b, float tl, float tr, float br, float bl, ImU32 fill, ImU32 border, float th = 1.0f)
{
    ImVec2 p[8] = { { a.x + tl, a.y }, { b.x - tr, a.y }, { b.x, a.y + tr }, { b.x, b.y - br },
                    { b.x - br, b.y }, { a.x + bl, b.y }, { a.x, b.y - bl }, { a.x, a.y + tl } };
    if (fill)
        dl->AddConvexPolyFilled(p, 8, fill);
    if (border)
        dl->AddPolyline(p, 8, border, ImDrawFlags_Closed, th * g_s);
}
void Text(ImDrawList* dl, ImFont* f, ImVec2 at, ImU32 col, const char* s, float spacing = 0)
{
    if (spacing <= 0)
    {
        dl->AddText(f, f->FontSize, at, col, s);
        return;
    }
    char ch[2] = {};
    for (const char* p = s; *p; p++)
    {
        ch[0] = *p;
        dl->AddText(f, f->FontSize, at, col, ch);
        at.x += f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, ch).x + spacing * g_s;
    }
}
float TextW(ImFont* f, const char* s, float spacing = 0)
{
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, s).x + (spacing > 0 ? spacing * g_s * strlen(s) : 0);
}
void Triangle(ImDrawList* dl, ImVec2 c, float s, ImU32 col)
{
    dl->AddTriangleFilled({ c.x - s * 0.5f, c.y - s * 0.6f }, { c.x - s * 0.5f, c.y + s * 0.6f }, { c.x + s * 0.6f, c.y }, col);
}

// ---- Controllers: any pad through SDL3 (Xbox, PlayStation, Switch, generic), mapped like imgui_impl_sdl3 ----
// imgui_impl_win32's own gamepad code (XInput only) is compiled out: IMGUI_IMPL_WIN32_DISABLE_GAMEPAD in build.bat.
// D-pad / left stick move, bottom face button (A / Cross) activates, right face button (B / Circle) goes back.
SDL_Gamepad* g_pad;
bool g_sdlPads;

void PadsInit()
{
    if (g_sdlPads)
        return;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); // no SDL window: input is gated by our own focus check
    g_sdlPads = SDL_Init(SDL_INIT_GAMEPAD);
    if (g_sdlPads)
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;
}

void PadsShutdown()
{
    if (g_pad)
        SDL_CloseGamepad(g_pad), g_pad = nullptr;
    if (g_sdlPads)
        SDL_Quit(), g_sdlPads = false;
}

void PadsFeed(ImGuiIO& io)
{
    if (!g_sdlPads)
        return;
    SDL_UpdateGamepads();
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST); // nothing reads SDL's queue
    if (g_pad && !SDL_GamepadConnected(g_pad))
        SDL_CloseGamepad(g_pad), g_pad = nullptr;
    if (!g_pad)
    {
        int count = 0;
        if (SDL_JoystickID* ids = SDL_GetGamepads(&count))
        {
            if (count > 0)
                g_pad = SDL_OpenGamepad(ids[0]);
            SDL_free(ids);
        }
    }
    const bool on = g_pad && GetForegroundWindow() == g_hwnd;
    auto button = [&](ImGuiKey key, SDL_GamepadButton b) { io.AddKeyEvent(key, on && SDL_GetGamepadButton(g_pad, b)); };
    auto analog = [&](ImGuiKey key, SDL_GamepadAxis a, float v0, float v1)
    {
        float v = on ? (float(SDL_GetGamepadAxis(g_pad, a)) - v0) / (v1 - v0) : 0.0f;
        v = std::clamp(v, 0.0f, 1.0f);
        io.AddKeyAnalogEvent(key, v > 0.1f, v);
    };
    button(ImGuiKey_GamepadStart, SDL_GAMEPAD_BUTTON_START);
    button(ImGuiKey_GamepadBack, SDL_GAMEPAD_BUTTON_BACK);
    button(ImGuiKey_GamepadFaceLeft, SDL_GAMEPAD_BUTTON_WEST);
    button(ImGuiKey_GamepadFaceRight, SDL_GAMEPAD_BUTTON_EAST);
    button(ImGuiKey_GamepadFaceUp, SDL_GAMEPAD_BUTTON_NORTH);
    button(ImGuiKey_GamepadFaceDown, SDL_GAMEPAD_BUTTON_SOUTH);
    button(ImGuiKey_GamepadDpadLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    button(ImGuiKey_GamepadDpadRight, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    button(ImGuiKey_GamepadDpadUp, SDL_GAMEPAD_BUTTON_DPAD_UP);
    button(ImGuiKey_GamepadDpadDown, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    button(ImGuiKey_GamepadL1, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    button(ImGuiKey_GamepadR1, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    button(ImGuiKey_GamepadL3, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    button(ImGuiKey_GamepadR3, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    constexpr float dead = 8000;
    analog(ImGuiKey_GamepadL2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0, 32767);
    analog(ImGuiKey_GamepadR2, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0, 32767);
    analog(ImGuiKey_GamepadLStickLeft, SDL_GAMEPAD_AXIS_LEFTX, -dead, -32768);
    analog(ImGuiKey_GamepadLStickRight, SDL_GAMEPAD_AXIS_LEFTX, dead, 32767);
    analog(ImGuiKey_GamepadLStickUp, SDL_GAMEPAD_AXIS_LEFTY, -dead, -32768);
    analog(ImGuiKey_GamepadLStickDown, SDL_GAMEPAD_AXIS_LEFTY, dead, 32767);
    analog(ImGuiKey_GamepadRStickLeft, SDL_GAMEPAD_AXIS_RIGHTX, -dead, -32768);
    analog(ImGuiKey_GamepadRStickRight, SDL_GAMEPAD_AXIS_RIGHTX, dead, 32767);
    analog(ImGuiKey_GamepadRStickUp, SDL_GAMEPAD_AXIS_RIGHTY, -dead, -32768);
    analog(ImGuiKey_GamepadRStickDown, SDL_GAMEPAD_AXIS_RIGHTY, dead, 32767);
}

// A header button: mono text in a thin box. Returns clicked.
bool HudButton(const char* id, const char* text, ImVec2 pos, ImU32 accent, bool active, float* outW = nullptr)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = TextW(g_fMonoSm, text) + 18 * g_s, h = 22 * g_s;
    ImGui::SetCursorScreenPos(pos);
    const bool click = ImGui::InvisibleButton(id, { w, h }, ImGuiButtonFlags_EnableNav);
    const bool hov = ImGui::IsItemHovered();
    const ImU32 border = active ? accent : hov ? kCyan : Cyan(0.28f);
    dl->AddRectFilled(pos, { pos.x + w, pos.y + h }, active ? Rgba(255, 179, 0, 0.16f) : hov ? Cyan(0.16f) : Rgba(6, 17, 29, 0.9f));
    dl->AddRect(pos, { pos.x + w, pos.y + h }, border, 0, 0, g_s);
    dl->AddText(g_fMonoSm, g_fMonoSm->FontSize, { pos.x + 9 * g_s, pos.y + (h - g_fMonoSm->FontSize) * 0.5f }, active ? accent : hov ? kWhite : kText, text);
    if (outW)
        *outW = w;
    return click;
}

// Window control (minimize / maximize / close) drawn as lines.
bool CaptionButton(const char* id, int kind, ImVec2 pos, float w, float h)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pos);
    const bool click = ImGui::InvisibleButton(id, { w, h });
    const bool hov = ImGui::IsItemHovered();
    if (hov)
        dl->AddRectFilled(pos, { pos.x + w, pos.y + h }, kind == 2 ? Rgba(255, 59, 48, 0.75f) : Cyan(0.16f));
    const ImVec2 c(pos.x + w * 0.5f, pos.y + h * 0.5f);
    const float s = 5 * g_s;
    const ImU32 col = hov ? kWhite : kText;
    if (kind == 0)
        dl->AddLine({ c.x - s, c.y }, { c.x + s, c.y }, col, 1.2f * g_s);
    else if (kind == 1)
        dl->AddRect({ c.x - s, c.y - s }, { c.x + s, c.y + s }, col, 0, 0, 1.2f * g_s);
    else
    {
        dl->AddLine({ c.x - s, c.y - s }, { c.x + s, c.y + s }, col, 1.4f * g_s);
        dl->AddLine({ c.x - s, c.y + s }, { c.x + s, c.y - s }, col, 1.4f * g_s);
    }
    return click;
}

// Slot 02 reads INSTALL GAME FILES until the game is installed, then CHECK FOR UPDATES (unless renamed).
std::string SlotLabel(int i)
{
    if (i == 1 && !g_dir.empty() && !strcmp(g_labels[i], kSlots[i].defLabel))
        return "CHECK FOR UPDATES";
    return g_labels[i];
}

void StartReleaseCheck()
{
    g_releaseState = 0;
    std::thread([] {
        g_release = core::CheckRelease();
        g_releaseState = 1;
        EmitQueue("{\"ev\":\"release\"}");
    }).detach();
}

// ---- actions ----
void Dispatch(int slot)
{
    g_activeSlot = slot;
    FocusHotspot(kSlots[slot].hotspot);
    Play(slot == 5 ? g_sExit : g_sConfirm);
    AddLog(std::string("DISPATCH [") + kSlots[slot].tag + "] :: \"" + SlotLabel(slot) + "\"", kCyan);
    switch (slot)
    {
    case 0:
        if (g_dir.empty())
        {
            AddLog("The game is not installed yet: set it up from your discs first.", kAmber);
            g_panel = PanelInstall;
        }
        else if (g_busy)
            AddLog("Wait for the current operation to finish.", kAmber);
        else if (PadsShutdown(), core::Play(g_dir)) // pads released for the game (HIDAPI devices)
        {
            SetStatus("MISSION LAUNCHED // HANDING OFF TO BLACKLIST.EXE", kGreen);
            AddLog("Game started: " + core::Utf8(g_dir) + "\\blacklist.exe", kGreen);
            g_quit = true; // the launcher's job is done once the game runs
        }
        else
            AddLog("Could not start blacklist.exe.", kAmber);
        break;
    case 1:
        if (g_dir.empty())
            g_panel = PanelInstall;
        else // installed: this slot checks for updates
        {
            g_panel = PanelUpdate;
            if (g_releaseState != 0)
                StartReleaseCheck();
        }
        break;
    case 2: g_panel = PanelVideo; break;
    case 3: g_panel = PanelControls; break;
    case 4:
        if (g_dir.empty())
            AddLog("Nothing to verify: the game is not installed.", kAmber);
        else
            RunWorker("verify", [] { core::Verify(g_dir); });
        break;
    case 5: g_quit = true; break;
    }
}

// ---- panels ----
void PanelHeader(const char* title, const char* sub)
{
    ImGui::PushFont(g_fDisplay);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kCyan), "%s", title);
    ImGui::PopFont();
    if (sub)
    {
        ImGui::PushFont(g_fMonoSm);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "%s", sub);
        ImGui::PopFont();
    }
    ImGui::Spacing();
}
bool SmiButton(const char* label, ImU32 accent = 0, bool enabled = true)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(accent ? Rgba(0, 255, 102, 0.16f) : Cyan(0.10f)));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::ColorConvertU32ToFloat4(accent ? Rgba(0, 255, 102, 0.30f) : Cyan(0.24f)));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::ColorConvertU32ToFloat4(accent ? Rgba(0, 255, 102, 0.45f) : Cyan(0.36f)));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(accent ? accent : Cyan(0.5f)));
    const bool c = ImGui::Button(label);
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (c)
        Play(g_sConfirm);
    return c;
}

void PathField(const char* label, const char* help, char* buf, size_t cap, bool folder, const wchar_t* filter)
{
    ImGui::PushID(label);
    ImGui::PushFont(g_fMonoSm);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kCyan), "%s", label);
    if (help)
    {
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX());
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "%s", help);
        ImGui::PopTextWrapPos();
    }
    ImGui::PopFont();
    const float bw = 84 * g_s;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x);
    ImGui::InputText("##p", buf, cap);
    ImGui::SameLine();
    if (SmiButton("BROWSE"))
        folder ? PickFolder(buf, cap) : PickFile(buf, cap, filter, core::Wide(label).c_str());
    ImGui::PopID();
    ImGui::Spacing();
}

void DrawInstallPanel()
{
    if (!g_dir.empty())
    {
        PanelHeader("INSTALL GAME FILES", ("INSTALLED // " + core::Utf8(g_dir) + " // v" + core::Utf8(core::InstalledVersion(g_dir))).c_str());
        ImGui::PushFont(g_fMonoSm);
        ImGui::TextWrapped("The game is set up. Install again only to repair it or to move it: pick the discs again below.");
        ImGui::PopFont();
        ImGui::Spacing();
    }
    else
        PanelHeader("INSTALL GAME FILES", "YOUR OWN COPY // BOTH DISCS + TITLE UPDATE 3 // ABOUT 12 GB");
    PathField("DISC 1 // DISC IMAGE (.ISO)",
              "Tom Clancy's Splinter Cell - Blacklist (USA, Europe) (En,Fr,Es,Nl,Sv,No,Da) (Disc 1) (Campaign Part 1 & Multiplayer).iso",
              g_disc1, sizeof g_disc1, false, L"Xbox 360 disc image (*.iso)\0*.iso\0All files\0*.*\0");
    PathField("DISC 2 // DISC IMAGE (.ISO)",
              "Tom Clancy's Splinter Cell - Blacklist (USA, Europe) (En,Fr,Es,Nl,Sv,No,Da) (Disc 2) (Campaign Part 2 & HD Texture Pack).iso",
              g_disc2, sizeof g_disc2, false, L"Xbox 360 disc image (*.iso)\0*.iso\0All files\0*.*\0");
    PathField("TITLE UPDATE 3 // FILE",
              "Title Update 3 for Splinter Cell: Blacklist: the file tu00000005_00000000 from the folder 555308B6\\000B0000 "
              "(tu00000003_00000000, tu00000004_00000000 or tu00000007_00000000 work too).",
              g_tu, sizeof g_tu, false, L"Title update (tu*)\0tu*\0All files\0*.*\0");
    PathField("INSTALL FOLDER", nullptr, g_instDir, sizeof g_instDir, true, nullptr);
    ImGui::Checkbox("Desktop shortcut", &g_scDesktop);
    ImGui::SameLine();
    ImGui::Checkbox("Start menu shortcut", &g_scStart);
    ImGui::SameLine(0, 24 * g_s);
    if (g_busy && g_busyOp == "install")
    {
        if (SmiButton("ABORT INSTALL"))
        {
            core::g_cancel = true;
            AddLog("Cancelling: the files written so far are removed.", kAmber);
        }
    }
    else if (SmiButton(g_dir.empty() ? "BEGIN INSTALL" : "INSTALL AGAIN", kGreen, !g_busy && g_disc1[0] && g_disc2[0] && g_tu[0] && g_instDir[0]))
    {
        core::InstallArgs a{ core::Wide(g_disc1), core::Wide(g_disc2), core::Wide(g_tu), core::Wide(g_instDir), g_scDesktop, g_scStart };
        AddLog("Install to " + std::string(g_instDir), kCyan);
        RunWorker("install", [a] { core::Install(a); });
    }
}

// Settings panels: the game's settings.ini ([Display], [Input]); the game reads them at start.
struct Choice { const char* label; const char* value; };
void SettingCombo(const char* label, const char* help, const char* sec, const char* key, const char* def, const std::vector<Choice>& choices)
{
    const std::wstring ini = core::SettingsIni();
    std::string cur = IniGet(ini, sec, key, def);
    for (auto& c : cur)
        c = char(tolower((unsigned char)c));
    int idx = 0, i = 0;
    const std::vector<Choice>& list = choices;
    for (auto& c : list)
    {
        std::string v = c.value;
        for (auto& ch : v)
            ch = char(tolower((unsigned char)ch));
        if (v == cur)
            idx = i;
        i++;
    }
    ImGui::PushID(key);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.42f);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::BeginCombo("##c", list[idx].label))
    {
        for (int k = 0; k < int(list.size()); k++)
            if (ImGui::Selectable(list[k].label, k == idx))
            {
                IniSet(ini, sec, key, list[k].value);
                Play(g_sConfirm);
                AddLog(std::string(label) + " -> " + list[k].label, kGreen);
            }
        ImGui::EndCombo();
    }
    if (help && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", help);
    ImGui::PopID();
}

void DrawVideoPanel()
{
    PanelHeader("RENDERER & VIDEO", "WRITTEN TO %LOCALAPPDATA%\\BLACKLISTRECOMP\\SETTINGS.INI // ALSO IN-GAME: F1");
    SettingCombo("Window", "Borderless fills the screen at its own resolution.", "Display", "Mode", "windowed",
                 { { "Windowed", "windowed" }, { "Borderless", "borderless" }, { "Fullscreen", "fullscreen" } });
    // Graphics card and monitor: listed once per launcher run (labels kept alive for the Choice pointers).
    static std::vector<std::string> gpuNames, monitorLabels, monitorDevices;
    static std::vector<Choice> gpuChoices, monitorChoices;
    if (gpuChoices.empty())
    {
        for (const GpuInfo& g : ListGpus())
            gpuNames.push_back(g.name);
        for (const MonitorEntry& m : ListMonitors())
            monitorLabels.push_back(MonitorLabel(m)), monitorDevices.push_back(m.device);
        gpuChoices.push_back({ "Auto (fastest)", "Auto" });
        for (const std::string& n : gpuNames)
            gpuChoices.push_back({ n.c_str(), n.c_str() });
        monitorChoices.push_back({ "Primary", "Primary" });
        for (size_t i = 0; i < monitorLabels.size(); i++)
            monitorChoices.push_back({ monitorLabels[i].c_str(), monitorDevices[i].c_str() });
    }
    SettingCombo("Graphics card", "The card that renders the game. Auto picks the fastest.", "Display", "GPU", "Auto", gpuChoices);
    SettingCombo("Monitor", "Windowed opens centred on it; borderless and fullscreen cover it.", "Display", "Monitor", "Primary", monitorChoices);
    SettingCombo("Resolution", "1280x720 times this. Higher is sharper and needs a faster graphics card.", "Display", "Scale", "1",
                 { { "1x (720p)", "1" }, { "1.5x (1080p)", "1.5" }, { "2x (1440p)", "2" }, { "3x (2160p)", "3" }, { "4x (2880p)", "4" } });
    SettingCombo("Frame rate", "Same game speed at every cap. 30 is the Xbox's own. Above 60 is experimental: physics may misbehave.",
                 "Display", "FrameRate", "30",
                 { { "30 (original)", "30" }, { "60", "60" }, { "120 (experimental)", "120" }, { "144 (experimental)", "144" },
                   { "240 (experimental)", "240" }, { "Unlimited (experimental)", "0" } });
    SettingCombo("V-Sync", nullptr, "Display", "VSync", "1", { { "On", "1" }, { "Off", "0" } });
    SettingCombo("Field of view", "75 is the game's own.", "Display", "FOV", "75",
                 { { "75 (original)", "75" }, { "85", "85" }, { "95", "95" }, { "105", "105" } });
    SettingCombo("Ultrawide", "Wider than 16:9: the view widens instead of black bars.", "Display", "Ultrawide", "0", { { "Off", "0" }, { "On", "1" } });
    SettingCombo("Anti-aliasing", nullptr, "Display", "AntiAliasing", "off", { { "Off", "off" }, { "FXAA", "fxaa" }, { "SMAA", "smaa" } });
    SettingCombo("Texture filtering", nullptr, "Display", "Anisotropy", "1", { { "Off", "1" }, { "4x", "4" }, { "8x", "8" }, { "16x", "16" } });
    SettingCombo("Texture sharpness", nullptr, "Display", "TextureSharpness", "0", { { "Original", "0" }, { "Sharper", "1" }, { "Sharpest", "2" } });
    SettingCombo("Sharpening", nullptr, "Display", "Sharpening", "0", { { "Off", "0" }, { "Low", "25" }, { "Medium", "50" }, { "High", "100" } });
    SettingCombo("Brightness", "Display gamma on top of the game's own brightness.", "Display", "Gamma", "100",
                 { { "Original", "100" }, { "Brighter", "120" }, { "Brightest", "140" }, { "Darker", "85" } });
    SettingCombo("HDR", "For HDR displays (turn HDR on in Windows too).", "Display", "HDR", "0", { { "Off", "0" }, { "On", "1" } });
    SettingCombo("Master volume", "The whole game's sound, on top of the game's own sliders. Also in-game: F1, Audio.", "Audio", "Volume", "100",
                 { { "100%", "100" }, { "80%", "80" }, { "60%", "60" }, { "40%", "40" }, { "20%", "20" } });
}

// "Add to Steam" (runtime/include/steam_shortcut.h), the ADD TO STEAM header button: a non-Steam shortcut to this
// install. Own thread (Steam is closed first, up to 30 s, and started again); the result goes to the telemetry log.
std::atomic<bool> g_steamAdding{ false };
bool g_steamInHeader; // this frame's header pill is ADD TO STEAM (the globe-stage button is then hidden)
std::mutex g_steamLock;
std::string g_steamResult;

void StartAddToSteam()
{
    if (g_steamAdding)
        return;
    if (g_dir.empty())
    {
        AddLog("Install the game first, then add it to Steam.", kAmber);
        return;
    }
    g_steamAdding = true;
    AddLog("Adding to Steam: Steam closes and reopens if it is running...", Rgba(188, 233, 247));
    std::thread([dir = g_dir]
    {
        const std::string msg = steamsc::AddBlacklist(std::filesystem::path(dir));
        std::lock_guard g(g_steamLock);
        g_steamResult = msg;
        g_steamAdding = false;
    }).detach();
}

// UI thread, every frame: the finished result into the log.
void PollAddToSteam()
{
    std::lock_guard g(g_steamLock);
    if (g_steamResult.empty())
        return;
    AddLog(g_steamResult, g_steamResult.rfind("Added", 0) == 0 ? kGreen : kAmber);
    g_steamResult.clear();
}

void DrawControlsPanel()
{
    PanelHeader("INPUT & CONTROLS", "XBOX AND PLAYSTATION PADS WORK AS THEY ARE // REMAP IN-GAME: F1");
    SettingCombo("Mouse look", "The mouse turns the camera.", "Input", "MouseLook", "1", { { "On", "1" }, { "Off", "0" } });
    SettingCombo("Invert mouse Y", nullptr, "Input", "MouseInvertY", "0", { { "Off", "0" }, { "On", "1" } });
    SettingCombo("Raw mouse aim", "On: the mouse turns the camera directly, like a PC shooter (no top turn speed). Off: the mouse acts as the right stick.",
                 "Input", "MouseDirect", "1", { { "On", "1" }, { "Off", "0" } });
    SettingCombo("Mouse sensitivity", nullptr, "Input", "MouseSensitivity", "1",
                 { { "0.5", "0.5" }, { "1 (default)", "1" }, { "1.5", "1.5" }, { "2", "2" }, { "3", "3" } });
    SettingCombo("Button prompts", "Auto follows the controller in use.", "Input", "ButtonPrompts", "Auto",
                 { { "Auto", "Auto" }, { "Xbox", "Xbox" }, { "PlayStation", "PlayStation" }, { "Keyboard", "Keyboard" } });
    SettingCombo("PlayStation / Switch pads", "Native support through SDL.", "Input", "PlayStationNative", "1",
                 { { "On", "1" }, { "Off", "0" } });
    SettingCombo("Linear stick turning", "On: the camera turns in proportion to the right stick, without the console's slow start.",
                 "Input", "StickLinear", "0", { { "Off (console)", "0" }, { "On", "1" } });
    SettingCombo("Split screen keyboards", "Shared: keyboard and mouse are player 1's, a second controller is player 2. Own player: each keyboard (and its mouse) is a player, like a controller.",
                 "Input", "SplitKeyboards", "0", { { "Shared with player 1", "0" }, { "Each keyboard is its own player", "1" } });
}

void DrawUpdatePanel()
{
    const core::Release& r = g_release;
    if (g_releaseState == 0)
    {
        PanelHeader("SMI UPLINK // UPDATE", ("INSTALLED v" + core::VersionUtf8() + " // CHECKING...").c_str());
        return;
    }
    if (!r.newer)
    {
        PanelHeader("SMI UPLINK // UPDATE",
                    ("INSTALLED v" + core::VersionUtf8() + (r.tag.empty() ? std::string() : " // LATEST v" + r.tag)).c_str());
        const bool ok = r.ok || r.none;
        ImGui::PushFont(g_fMonoSm);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ok ? kGreen : kAmber), "%s",
                           ok ? "You have the latest version." : ("Could not check for updates: " + r.error).c_str());
        ImGui::PopFont();
        ImGui::Spacing();
        if (SmiButton("CHECK AGAIN", 0, !g_busy))
            StartReleaseCheck();
        return;
    }
    PanelHeader("SMI UPLINK // UPDATE", ("INSTALLED v" + core::VersionUtf8() + " // LATEST v" + r.tag).c_str());
    if (!r.title.empty())
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kGreen), "%s", r.title.c_str());
    ImGui::PushFont(g_fMonoSm);
    ImGui::BeginChild("notes", { 0, ImGui::GetContentRegionAvail().y - 60 * g_s }, ImGuiChildFlags_Borders);
    ImGui::TextWrapped("%s", r.notes.empty() ? "(no release notes)" : r.notes.c_str());
    ImGui::EndChild();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "Only the program is replaced. Game data, settings and saves stay.");
    ImGui::PopFont();
    if (SmiButton("DOWNLOAD & INSTALL UPDATE", kGreen, !g_busy && !r.assetUrl.empty()))
    {
        const core::Release rel = r;
        const std::wstring dir = g_dir;
        RunWorker("download", [rel, dir] {
            std::string err;
            if (core::DownloadAndRunSetup(rel, dir, false, err))
            {
                EmitQueue("{\"ev\":\"log\",\"text\":\"Setup started: closing the launcher.\",\"tone\":\"success\"}");
                Sleep(600);
                PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            }
            else
                EmitQueue("{\"ev\":\"log\",\"text\":\"Update download failed: " + core::JsonEscape(err) + "\",\"tone\":\"warn\"}");
        });
    }
    if (r.assetUrl.empty())
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAmber), "This release has no Windows setup attached.");
}

// The game writes <install>\blacklist.log on every start (overwritten each run). The panel shows its last
// 256 KB; attach the file to bug reports.
std::string g_logText;
bool g_logLoaded;
std::wstring GameLogPath() { return g_dir.empty() ? std::wstring() : g_dir + L"\\blacklist.log"; }
void LoadGameLog()
{
    g_logLoaded = true;
    g_logText.clear();
    const std::wstring path = GameLogPath();
    FILE* f = path.empty() ? nullptr : _wfopen(path.c_str(), L"rb");
    if (!f)
        return;
    _fseeki64(f, 0, SEEK_END);
    const long long size = _ftelli64(f);
    const long long keep = std::min<long long>(size, 256 * 1024);
    _fseeki64(f, size - keep, SEEK_SET);
    g_logText.resize(size_t(keep));
    g_logText.resize(fread(g_logText.data(), 1, g_logText.size(), f));
    fclose(f);
    if (keep < size)
        if (size_t nl = g_logText.find('\n'); nl != std::string::npos)
            g_logText = "(start of the log cut: showing the last 256 KB)\n" + g_logText.substr(nl + 1);
}

void DrawLogPanel()
{
    if (!g_logLoaded)
        LoadGameLog();
    PanelHeader("GAME LOG", g_dir.empty() ? "THE GAME IS NOT INSTALLED" : (core::Utf8(GameLogPath()) + " // WRITTEN EACH TIME THE GAME STARTS").c_str());
    ImGui::PushFont(g_fMonoSm);
    ImGui::BeginChild("log", { 0, ImGui::GetContentRegionAvail().y - 44 * g_s }, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    if (g_logText.empty())
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "No log yet: start the game once, then refresh.");
    else
    {
        ImGui::TextUnformatted(g_logText.data(), g_logText.data() + g_logText.size());
        static size_t lastSize;
        if (lastSize != g_logText.size())
            ImGui::SetScrollHereY(1.0f), lastSize = g_logText.size();
    }
    ImGui::EndChild();
    ImGui::PopFont();
    if (SmiButton("REFRESH"))
        LoadGameLog();
    ImGui::SameLine();
    if (SmiButton("COPY LOG", 0, !g_logText.empty()))
    {
        ImGui::SetClipboardText(g_logText.c_str());
        AddLog("Game log copied to the clipboard.", kGreen);
    }
    ImGui::SameLine();
    if (SmiButton("OPEN LOG FOLDER", 0, !g_dir.empty()))
    {
        const std::wstring args = L"/select,\"" + GameLogPath() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

// README: setup steps inside the launcher (the full README is online).
void ReadmeSection(const char* title)
{
    ImGui::Spacing();
    ImGui::PushFont(g_fMonoSm);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kGreen), "// %s", title);
    ImGui::PopFont();
}
void ReadmeLine(const char* text)
{
    ImGui::Bullet();
    ImGui::TextWrapped("%s", text);
}
void DrawReadmePanel()
{
    PanelHeader("README", "SETTING UP THE GAME // THE FULL README IS ONLINE");
    ImGui::BeginChild("##readme", { 0, ImGui::GetContentRegionAvail().y - 40 * g_s }, ImGuiChildFlags_None);
    ReadmeSection("1. WHAT YOU NEED (FROM YOUR OWN XBOX 360 COPY)");
    ReadmeLine("Disc 1 (Campaign Part 1 & Multiplayer) as an .iso, or a folder extracted from it.");
    ReadmeLine("Disc 2 (Campaign Part 2 & HD Texture Pack) as an .iso, or a folder extracted from it.");
    ReadmeLine("Title Update 3: the file tu00000005_00000000 from the folder 555308B6\\000B0000. "
               "tu00000003_00000000, tu00000004_00000000 and tu00000007_00000000 work too.");
    ReadmeLine("About 12 GB of free disk space.");
    ReadmeSection("2. INSTALL");
    ReadmeLine("Click INSTALL GAME FILES on the command deck (it becomes CHECK FOR UPDATES once the game is installed).");
    ReadmeLine("Pick Disc 1, Disc 2, the title update file and an install folder, then click BEGIN INSTALL.");
    ReadmeLine("Discs picked the wrong way round are swapped for you. A wrong disc or title update stops with a "
               "message instead of making a broken install.");
    ReadmeSection("3. PLAY");
    ReadmeLine("Click LAUNCH GAME. The launcher closes when the game starts.");
    ReadmeLine("SKIP LAUNCHER (top bar): the game starts at once next time. Hold Shift while starting to see the launcher again.");
    ReadmeLine("Uplay rewards (suits, gear, customization pack) are unlocked: Uplay no longer works on Xbox 360.");
    ReadmeSection("4. SETTINGS");
    ReadmeLine("RENDERER & VIDEO and INPUT & CONTROLS: resolution, frame rate, window mode, controls.");
    ReadmeLine("In game: press F1 for the same settings, or pick RECOMP SETTINGS in the pause menu.");
    ReadmeSection("5. UPDATES AND PROBLEMS");
    ReadmeLine("CHECK FOR UPDATES downloads and installs a new version. The top bar shows when one is out.");
    ReadmeLine("VERIFY INTEGRITY checks the installed files.");
    ReadmeLine("GAME LOG shows the game's log. COPY LOG puts it on the clipboard for a bug report.");
    ReadmeSection("OFFICIAL DOWNLOADS ONLY");
    ReadmeLine("Download only from the official Forge, GitLab or GitHub release pages, or from RecompLauncher / Quiver.");
    ImGui::EndChild();
    auto open = [](const wchar_t* url) { ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL); };
    if (SmiButton("FULL README (FORGE)"))
        open(L"https://git.8gramlabs.com/8gramlabs/Project-Blacklist-360");
    ImGui::SameLine();
    if (SmiButton("GITLAB"))
        open(L"https://gitlab.com/octagram-labs-group/Project-Blacklist-360");
    ImGui::SameLine();
    if (SmiButton("GITHUB"))
        open(L"https://github.com/760hdz-creator/Project-Blacklist-360");
}

// ---- the frame ----
void Frame()
{
    ImGuiIO& io = ImGui::GetIO();
    const float s = g_s;
    const ImVec2 W = io.DisplaySize;
    ImGui::SetNextWindowPos({ 0, 0 });
    ImGui::SetNextWindowSize(W);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
    static bool focused;
    if (!focused) // gamepad navigation needs a focused window from the first frame
        ImGui::SetNextWindowFocus(), focused = true;
    ImGui::Begin("##smi", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImDrawList* bg = ImGui::GetBackgroundDrawList();

    // chassis: void, grid, radial glow, body gradient, border, corner brackets
    bg->AddRectFilled({ 0, 0 }, W, kVoid);
    bg->AddRectFilledMultiColor({ 0, 0 }, W, Rgba(7, 17, 30), Rgba(4, 8, 14), Rgba(6, 16, 27), Rgba(4, 8, 14));
    for (float x = 0; x < W.x; x += 28 * s)
        bg->AddLine({ x, 0 }, { x, W.y }, Cyan(0.025f));
    for (float y = 0; y < W.y; y += 28 * s)
        bg->AddLine({ 0, y }, { W.x, y }, Cyan(0.025f));
    bg->AddRect({ 0.5f, 0.5f }, { W.x - 0.5f, W.y - 0.5f }, Cyan(0.4f), 0, 0, s);
    const float ca = 14 * s, co = 5 * s;
    for (int i = 0; i < 4; i++)
    {
        const float x = i & 1 ? W.x - co : co, y = i & 2 ? W.y - co : co, dx = i & 1 ? -ca : ca, dy = i & 2 ? -ca : ca;
        bg->AddLine({ x, y }, { x + dx, y }, Cyan(0.85f), 2 * s);
        bg->AddLine({ x, y }, { x, y + dy }, Cyan(0.85f), 2 * s);
    }

    // ---- header ----
    const float H = 46 * s;
    g_captionBottom = H;
    dl->AddRectFilledMultiColor({ 1, 1 }, { W.x * 0.45f, H }, Cyan(0.11f), Rgba(4, 10, 18, 0.95f), Rgba(4, 10, 18, 0.95f), Cyan(0.11f));
    dl->AddRectFilledMultiColor({ W.x * 0.45f, 1 }, { W.x - 1, H }, Rgba(4, 10, 18, 0.95f), Green(0.07f), Green(0.07f), Rgba(4, 10, 18, 0.95f));
    dl->AddLine({ 0, H }, { W.x, H }, Cyan(0.28f), s);
    // emblem: the app icon, else the drawn ring
    const ImVec2 em(22 * s + 12 * s, H * 0.5f);
    if (g_iconSrv)
        dl->AddImage(ImTextureID(g_iconSrv), { em.x - 17 * s, em.y - 17 * s }, { em.x + 17 * s, em.y + 17 * s });
    else
    for (int i = 0; i < 24; i++)
        if (i % 3 != 2)
            dl->PathArcTo(em, 10.5f * s, i * 2 * PI / 24, (i + 1) * 2 * PI / 24), dl->PathStroke(kCyan, 0, 1.2f * s);
    if (!g_iconSrv)
    {
        dl->AddCircleFilled({ em.x, em.y - 4.8f * s }, 2.5f * s, kGreen);
        dl->AddCircleFilled({ em.x - 4.2f * s, em.y + 2.5f * s }, 2.5f * s, kGreen);
        dl->AddCircleFilled({ em.x + 4.2f * s, em.y + 2.5f * s }, 2.5f * s, kGreen);
        dl->AddCircleFilled(em, 1.1f * s, kCyan);
    }
    Text(dl, g_fDisplaySm, { 58 * s, H * 0.5f - g_fDisplaySm->FontSize + 1 * s }, kCyan, "PALADIN // 4E-SMI", 2.0f);
    {
        const ImVec2 p(58 * s, H * 0.5f + 2 * s);
        const char* a = "8GRAMLABS \xE2\x80\xA2 ";
        Text(dl, g_fMonoSm, p, kMuted, a);
        const float w = TextW(g_fMonoSm, a);
        Text(dl, g_fMonoSm, { p.x + w, p.y }, kGreen, "PROJECT BLACKLIST 360");
        Text(dl, g_fMonoSm, { p.x + w + TextW(g_fMonoSm, "PROJECT BLACKLIST 360 "), p.y }, kMuted, "RECOMP");
        g_brandEnd = p.x + w + TextW(g_fMonoSm, "PROJECT BLACKLIST 360 RECOMP") + 16 * s;
    }
    // right side: window controls, then the HUD buttons and pills
    const float cbw = 40 * s;
    float x = W.x - 3 * cbw - 4 * s;
    if (CaptionButton("##min", 0, { x, 1 }, cbw, H - 2))
        ShowWindow(g_hwnd, SW_MINIMIZE);
    if (CaptionButton("##max", 1, { x + cbw, 1 }, cbw, H - 2))
        ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
    if (CaptionButton("##close", 2, { x + 2 * cbw, 1 }, cbw, H - 2))
        g_quit = true;
    x -= 10 * s;
    const float by = (H - 22 * s) * 0.5f;
    auto rightButton = [&](const char* id, const char* text, ImU32 accent, bool active)
    {
        const float w = TextW(g_fMonoSm, text) + 18 * s;
        if (x - w < g_brandEnd) // no room left of the title: drop the button (the last ones drawn go first)
            return false;
        x -= w;
        const bool c = HudButton(id, text, { x, by }, accent, active);
        x -= 8 * s;
        return c;
    };
    if (rightButton("##sfx", g_sfx ? "SFX: ON" : "SFX: OFF", kAmber, false))
    {
        g_sfx = !g_sfx;
        IniSet(LauncherIni(), "Launcher", "Sfx", g_sfx ? "1" : "0");
        Play(g_sConfirm);
    }
    // Skip launcher toggle ([Launcher] SkipLauncher in the game's settings.ini, read by main.cpp at start).
    {
        const bool skip = IniGet(core::SettingsIni(), "Launcher", "SkipLauncher", "0") == "1";
        if (rightButton("##skip", skip ? "SKIP LAUNCHER: ON" : "SKIP LAUNCHER: OFF", kGreen, skip))
        {
            IniSet(core::SettingsIni(), "Launcher", "SkipLauncher", skip ? "0" : "1");
            Play(g_sConfirm);
            AddLog(skip ? "Launcher will show at start." : "Launcher skipped at start: the game starts directly. Hold Shift while starting to see the launcher.",
                   skip ? kAmber : kGreen);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Start the game directly. Hold Shift while starting to see the launcher. Also in-game: F1, Update.");
    }
    PollAddToSteam();
    if (rightButton("##readme", "README", kAmber, g_panel == PanelReadme))
    {
        g_panel = PanelReadme;
        Play(g_sConfirm);
    }
    if (rightButton("##log", "GAME LOG", kAmber, g_panel == PanelLog))
    {
        g_panel = PanelLog;
        LoadGameLog();
        Play(g_sConfirm);
    }
    if (rightButton("##edit", g_editAll ? "DONE EDITING" : "EDIT LABELS", kAmber, g_editAll))
    {
        if (g_editAll)
            for (int i = 0; i < 6; i++)
                SaveLabel(i);
        g_editAll = !g_editAll;
        g_editOne = -1;
        Play(g_sConfirm);
        AddLog(g_editAll ? "Command deck label edit mode enabled." : "Command deck labels saved.", g_editAll ? kAmber : Rgba(188, 233, 247));
    }
    // Uplink pill: UPDATE vX AVAILABLE (opens the update panel) when there is one, else ADD TO STEAM. Skipped when
    // the window is too narrow: then the globe stage shows the ADD TO STEAM button (g_steamInHeader).
    g_steamInHeader = false;
    do
    {
        const bool avail = g_releaseState == 1 && g_release.newer;
        std::string pill = avail ? "UPDATE v" + g_release.tag + " AVAILABLE" : g_steamAdding ? "ADDING TO STEAM..." : "ADD TO STEAM";
        const ImU32 col = avail ? kAmber : kGreen;
        const float w = TextW(g_fMonoSm, pill.c_str()) + 16 * s;
        if (x - w < g_brandEnd)
            break; // the update still shows in the log
        g_steamInHeader = !avail;
        x -= w;
        ImGui::SetCursorScreenPos({ x, by });
        if (ImGui::InvisibleButton("##uplink", { w, 22 * s }, ImGuiButtonFlags_EnableNav))
        {
            Play(g_sConfirm);
            if (avail)
                g_panel = PanelUpdate;
            else
                StartAddToSteam();
        }
        const bool hov = ImGui::IsItemHovered();
        dl->AddRectFilled({ x, by }, { x + w, by + 22 * s }, avail ? Rgba(255, 179, 0, hov ? 0.25f : 0.10f) : Green(hov ? 0.22f : 0.07f));
        dl->AddRect({ x, by }, { x + w, by + 22 * s }, avail ? kAmber : hov ? kGreen : Green(0.25f), 0, 0, s);
        Text(dl, g_fMonoSm, { x + 8 * s, by + (22 * s - g_fMonoSm->FontSize) * 0.5f }, col, pill.c_str());
        x -= 8 * s;
        const char* t = "TARGET: 555308B6 X360";
        const float tw = TextW(g_fMonoSm, t) + 16 * s;
        if (x - tw > g_brandEnd)
        {
            x -= tw;
            dl->AddRectFilled({ x, by }, { x + tw, by + 22 * s }, Cyan(0.06f));
            dl->AddRect({ x, by }, { x + tw, by + 22 * s }, Cyan(0.28f), 0, 0, s);
            Text(dl, g_fMonoSm, { x + 8 * s, by + (22 * s - g_fMonoSm->FontSize) * 0.5f }, kCyan, t);
        }
    } while (false);

    // ---- footer ----
    const float F = 30 * s;
    dl->AddRectFilled({ 1, W.y - F }, { W.x - 1, W.y - 1 }, Rgba(3, 8, 15, 0.96f));
    dl->AddLine({ 0, W.y - F }, { W.x, W.y - F }, Cyan(0.22f), s);
    {
        const float fy = W.y - F + (F - g_fMonoSm->FontSize) * 0.5f;
        float fx = 22 * s;
        auto seg = [&](const char* k, const char* v, ImU32 col)
        {
            Text(dl, g_fMonoSm, { fx, fy }, kMuted, k);
            fx += TextW(g_fMonoSm, k);
            Text(dl, g_fMonoSm, { fx, fy }, col, v);
            fx += TextW(g_fMonoSm, v) + 16 * s;
        };
        seg("DEV: ", "8GRAMLABS", kCyan);
        seg("ARCH: ", "PPC64 \xE2\x86\x92 X86_64", kCyan);
        seg("BUILD: ", ("v" + core::VersionUtf8()).c_str(), kGreen);
        if (g_releaseState == 1 && g_release.newer)
        {
            const std::string u = "UPDATE v" + g_release.tag + " AVAILABLE";
            ImGui::SetCursorScreenPos({ fx, fy });
            if (ImGui::InvisibleButton("##fupd", { TextW(g_fMonoSm, u.c_str()), g_fMonoSm->FontSize }, ImGuiButtonFlags_EnableNav))
            {
                g_panel = PanelUpdate;
                Play(g_sConfirm);
            }
            const ImU32 uc = ImGui::IsItemHovered() ? kWhite : kAmber;
            Text(dl, g_fMonoSm, { fx, fy }, uc, u.c_str());
            dl->AddLine({ fx, fy + g_fMonoSm->FontSize + 1 }, { fx + TextW(g_fMonoSm, u.c_str()), fy + g_fMonoSm->FontSize + 1 }, uc, s);
            fx += TextW(g_fMonoSm, u.c_str()) + 16 * s;
        }
        seg("INSTALL: ", g_dir.empty() ? "NONE" : core::Utf8(g_dir).c_str(), g_dir.empty() ? kAmber : kGreen);
        char clock[32];
        time_t now = time(nullptr);
        tm u;
        gmtime_s(&u, &now);
        strftime(clock, sizeof clock, "UTC %H:%M:%S", &u);
        Text(dl, g_fMonoSm, { W.x - 22 * s - TextW(g_fMonoSm, clock), fy }, kMuted, clock);
    }

    // ---- body ----
    const float pad = 14 * s, top = H + pad, bottom = W.y - F - pad;
    const float deckW = std::clamp(W.x * 0.33f, 260 * s, 340 * s);
    const ImVec2 deckA(18 * s, top), deckB(18 * s + deckW, bottom);
    Chamfer(dl, deckA, deckB, 0, 12 * s, 0, 12 * s, Rgba(7, 17, 29, 0.86f), Cyan(0.28f));
    {
        const float ix = deckA.x + 12 * s, iw = deckW - 24 * s;
        Text(dl, g_fMonoSm, { ix, top + 10 * s }, kCyan, "// COMMAND DECK [06]", 1.0f);
        const char* hint = g_editAll ? "TYPE NEW LABELS" : "DBL-CLICK TO RENAME";
        if (TextW(g_fMonoSm, "// COMMAND DECK [06]", 1.0f) + TextW(g_fMonoSm, hint) + 12 * s < iw)
            Text(dl, g_fMonoSm, { ix + iw - TextW(g_fMonoSm, hint), top + 10 * s }, g_editAll ? kAmber : kMuted, hint);
        dl->AddLine({ ix, top + 28 * s }, { ix + iw, top + 28 * s }, Cyan(0.18f), s);
        // footer of the deck
        const float dfy = bottom - 24 * s;
        dl->AddLine({ ix, dfy }, { ix + iw, dfy }, Cyan(0.15f), s);
        char act[32];
        snprintf(act, sizeof act, g_activeSlot < 0 ? "ACTIVE SLOT: NONE" : "ACTIVE SLOT: 0%d", g_activeSlot + 1);
        Text(dl, g_fMonoSm, { ix, dfy + 6 * s }, kMuted, act);
        const char* rs = "RESET DEFAULTS";
        const ImVec2 rp(ix + iw - TextW(g_fMonoSm, rs), dfy + 6 * s);
        ImGui::SetCursorScreenPos(rp);
        if (ImGui::InvisibleButton("##reset", { TextW(g_fMonoSm, rs), g_fMonoSm->FontSize + 2 * s }))
        {
            for (int i = 0; i < 6; i++)
            {
                strncpy_s(g_labels[i], kSlots[i].defLabel, _TRUNCATE);
                SaveLabel(i);
            }
            g_editAll = false;
            g_editOne = -1;
            Play(g_sConfirm);
            AddLog("Command deck labels restored to factory defaults.", Rgba(188, 233, 247));
        }
        const ImU32 rc = ImGui::IsItemHovered() ? kAmber : kCyan;
        Text(dl, g_fMonoSm, rp, rc, rs);
        dl->AddLine({ rp.x, rp.y + g_fMonoSm->FontSize + 1 }, { rp.x + TextW(g_fMonoSm, rs), rp.y + g_fMonoSm->FontSize + 1 }, rc, s);

        // the six slots, centred in the space between
        const float areaT = top + 36 * s, areaB = dfy - 8 * s, gap = 7 * s;
        const float bh = std::min(52 * s, (areaB - areaT - 5 * gap) / 6);
        float y = areaT + std::max(0.0f, (areaB - areaT - (6 * bh + 5 * gap)) * 0.5f);
        int hovered = -1;
        for (int i = 0; i < 6; i++, y += bh + gap)
        {
            ImGui::PushID(i);
            const ImVec2 a(ix, y), b(ix + iw, y + bh);
            ImGui::SetCursorScreenPos(a);
            const bool editing = g_editAll || g_editOne == i;
            bool click = false;
            if (!editing)
            {
                click = ImGui::InvisibleButton("##slot", { iw, bh }, ImGuiButtonFlags_EnableNav);
                if (i == 0)
                    ImGui::SetItemDefaultFocus(); // a controller starts on PLAY
            }
            else
                ImGui::Dummy({ iw, bh });
            const bool hov = !editing && ImGui::IsItemHovered();
            if (hov)
                hovered = i;
            if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                g_editOne = i;
                click = false;
            }
            const ImU32 accent = i == 0 ? kGreen : i == 5 ? kCrimson : kCyan;
            const float off = hov ? 3 * s : 0;
            const ImVec2 aa(a.x + off, a.y), bb(b.x + off, b.y);
            const bool act = g_activeSlot == i;
            ImU32 fillL = act ? Green(0.2f) : hov ? (i == 0 ? Green(0.18f) : i == 5 ? Rgba(255, 59, 48, 0.16f) : Cyan(0.22f)) : Cyan(0.09f);
            ImU32 fillR = hov || act ? Rgba(10, 28, 46, 0.96f) : Rgba(7, 19, 33, 0.92f);
            dl->AddRectFilledMultiColor({ aa.x + 1, aa.y + 1 }, { bb.x - 1, bb.y - 1 }, fillL, fillR, fillR, fillL);
            Chamfer(dl, aa, bb, 10 * s, 0, 10 * s, 0, 0, hov ? accent : act ? kGreen : Cyan(0.34f));
            dl->AddRectFilled({ aa.x, aa.y + 10 * s * 0.0f }, { aa.x + 3 * s, bb.y }, accent);
            Text(dl, g_fMonoSm, { aa.x + 14 * s, aa.y + bh * 0.5f - g_fMonoSm->FontSize - 1 * s }, i == 5 ? Rgba(255, 123, 114) : accent,
                 (std::string("[") + kSlots[i].tag + "]").c_str(), 0.6f);
            if (editing)
            {
                ImGui::SetCursorScreenPos({ aa.x + 14 * s, aa.y + bh * 0.5f + 1 * s });
                ImGui::SetNextItemWidth(iw - 46 * s);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kAmber));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(Rgba(2, 8, 15, 0.95f)));
                ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(kAmber));
                ImGui::PushFont(g_fDisplaySm);
                if (g_editOne == i && !ImGui::IsAnyItemActive())
                    ImGui::SetKeyboardFocusHere();
                const bool enter = ImGui::InputText("##lbl", g_labels[i], 27, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
                const bool done = enter || (g_editOne == i && ImGui::IsItemDeactivated());
                ImGui::PopFont();
                ImGui::PopStyleColor(3);
                if (done)
                {
                    SaveLabel(i);
                    AddLog(std::string("Renamed [") + kSlots[i].tag + "] -> \"" + g_labels[i] + "\"", kAmber);
                    if (g_editOne == i)
                        g_editOne = -1;
                    if (enter && g_editAll)
                        g_editAll = false;
                }
                if (g_editOne == i && ImGui::IsKeyPressed(ImGuiKey_Escape))
                {
                    LoadLabels();
                    g_editOne = -1;
                }
            }
            else
            {
                const std::string full = SlotLabel(i);
                std::string lbl = full;
                // fit: shorten with an ellipsis
                while (lbl.size() > 1 && TextW(g_fDisplaySm, lbl.c_str(), 1.1f) > iw - 50 * s)
                    lbl.pop_back();
                if (lbl.size() < full.size())
                    lbl += "...";
                Text(dl, g_fDisplaySm, { aa.x + 14 * s, aa.y + bh * 0.5f + 1 * s }, kWhite, lbl.c_str(), 1.1f);
            }
            Triangle(dl, { bb.x - 16 * s + (hov ? 2 * s : 0), aa.y + bh * 0.5f }, 9 * s, hov ? kCyan : kMuted);
            if (click)
                Dispatch(i);
            ImGui::PopID();
        }
        if (hovered >= 0 && hovered != g_hoverSlot)
            Play(g_sHover);
        g_hoverSlot = hovered;
    }

    // ---- right: globe stage + telemetry ----
    const float rx = deckB.x + 14 * s, rw = W.x - 18 * s - rx;
    const float telH = g_panel != PanelMap ? std::clamp((bottom - top) * 0.2f, 96 * s, 130 * s) : std::clamp((bottom - top) * 0.28f, 110 * s, 180 * s);
    const ImVec2 gA(rx, top), gB(rx + rw, bottom - telH - 12 * s);
    Chamfer(dl, gA, gB, 14 * s, 0, 14 * s, 0, Rgba(4, 10, 18, 0.94f), Cyan(0.28f));
    dl->PushClipRect({ gA.x + 1, gA.y + 1 }, { gB.x - 1, gB.y - 1 }, true);
    const bool panel = g_panel != PanelMap;
    DrawGlobe(dl, gA, gB, panel ? 0.25f : 1.0f);
    // drag to rotate
    ImGui::SetCursorScreenPos(gA);
    ImGui::SetNextItemAllowOverlap(); // the ADD TO STEAM button sits on top of it
    ImGui::InvisibleButton("##globe", { gB.x - gA.x, gB.y - gA.y });
    g_dragging = !panel && ImGui::IsItemActive();
    if (g_dragging)
    {
        g_targetRotY = 1e9f;
        g_rotY += io.MouseDelta.x * 0.0075f;
        g_rotX = std::clamp(g_rotX + io.MouseDelta.y * 0.006f, -0.85f, 0.85f);
    }
    if (!panel)
    {
        const float lx = gA.x + 14 * s, ly = gA.y + 10 * s, lh = g_fMonoSm->FontSize + 3 * s;
        Text(dl, g_fMonoSm, { lx, ly }, kCyan, "SAT-LINK // ORBITAL RECON 04");
        const float degLon = std::fmod(std::fmod(-g_rotY * 180 / PI, 360.0f) + 540.0f, 360.0f) - 180.0f, degLat = g_rotX * 180 / PI;
        char co[96];
        snprintf(co, sizeof co, "LAT %.4f\xC2\xB0 %c // LON %.4f\xC2\xB0 %c", std::fabs(degLat), degLat >= 0 ? 'N' : 'S', std::fabs(degLon),
                 degLon >= 0 ? 'E' : 'W');
        Text(dl, g_fMonoSm, { lx, ly + lh }, kCyan, co);
        const char* e1 = "ENGINE: ";
        const char* e2 = "STATIC RECOMP // XENON \xE2\x86\x92 X64";
        const float ex = gB.x - 14 * s - TextW(g_fMonoSm, e1) - TextW(g_fMonoSm, e2);
        Text(dl, g_fMonoSm, { ex, ly }, kMuted, e1);
        Text(dl, g_fMonoSm, { ex + TextW(g_fMonoSm, e1), ly }, kGreen, e2);
        const char* d = "DRAG GLOBE TO ROTATE";
        Text(dl, g_fMonoSm, { gB.x - 14 * s - TextW(g_fMonoSm, d), ly + lh }, kMuted, d);
        // hotspot strip
        const ImVec2 ta(gA.x + 14 * s, gB.y - 10 * s - 24 * s), tb(gB.x - 14 * s, gB.y - 10 * s);
        // ADD TO STEAM, bottom right of the globe stage, when the header pill has no room (default width)
        if (!g_steamInHeader)
        {
            const char* label = g_steamAdding ? "ADDING TO STEAM..." : "ADD TO STEAM";
            const float bw = TextW(g_fMonoSm, label) + 18 * s;
            if (HudButton("##steam", label, { tb.x - bw, ta.y - 30 * s }, kGreen, g_steamAdding))
            {
                Play(g_sConfirm);
                StartAddToSteam();
            }
        }
        dl->AddRectFilled(ta, tb, Rgba(3, 10, 19, 0.85f));
        dl->AddRect(ta, tb, Cyan(0.25f), 0, 0, s);
        const Hotspot& h = kHotspots[g_activeHotspot];
        Text(dl, g_fMonoSm, { ta.x + 10 * s, ta.y + (24 * s - g_fMonoSm->FontSize) * 0.5f }, kGreen, (std::string("NODE: ") + h.name).c_str());
        std::string st = std::string("STATUS: ") + (g_activeHotspot == 4 && g_dir.empty() ? "AWAITING GAME FILES" : h.status);
        if (TextW(g_fMonoSm, (std::string("NODE: ") + h.name).c_str()) + TextW(g_fMonoSm, st.c_str()) + 30 * s < tb.x - ta.x)
            Text(dl, g_fMonoSm, { tb.x - 10 * s - TextW(g_fMonoSm, st.c_str()), ta.y + (24 * s - g_fMonoSm->FontSize) * 0.5f }, kCyan, st.c_str());
    }
    dl->PopClipRect();
    if (panel)
    {
        ImGui::SetCursorScreenPos({ gA.x + 18 * s, gA.y + 14 * s });
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##panel", { gB.x - gA.x - 36 * s, gB.y - gA.y - 28 * s }, ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_None);
        // back link
        const char* back = "BACK TO MAP";
        const float bw = TextW(g_fMonoSm, back) + 12 * s;
        const ImVec2 bp(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - bw, ImGui::GetCursorScreenPos().y);
        const ImVec2 save = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(bp);
        // B / Circle also goes back (unless it is closing an open combo list)
        if (ImGui::InvisibleButton("##back", { bw, g_fMonoSm->FontSize + 2 * s }, ImGuiButtonFlags_EnableNav) ||
            (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)))
        {
            g_panel = PanelMap;
            Play(g_sConfirm);
        }
        const ImU32 bc = ImGui::IsItemHovered() ? kAmber : kCyan;
        const float my = bp.y + g_fMonoSm->FontSize * 0.5f;
        ImGui::GetWindowDrawList()->AddTriangleFilled({ bp.x, my }, { bp.x + 7 * s, my - 4.5f * s }, { bp.x + 7 * s, my + 4.5f * s }, bc);
        ImGui::GetWindowDrawList()->AddText(g_fMonoSm, g_fMonoSm->FontSize, { bp.x + 12 * s, bp.y }, bc, back);
        ImGui::SetCursorScreenPos(save);
        switch (g_panel)
        {
        case PanelInstall: DrawInstallPanel(); break;
        case PanelVideo: DrawVideoPanel(); break;
        case PanelControls: DrawControlsPanel(); break;
        case PanelUpdate: DrawUpdatePanel(); break;
        case PanelLog: DrawLogPanel(); break;
        case PanelReadme: DrawReadmePanel(); break;
        default: break;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    // telemetry drawer
    const ImVec2 tA(rx, bottom - telH), tB(rx + rw, bottom);
    Chamfer(dl, tA, tB, 0, 12 * s, 0, 0, Rgba(7, 17, 29, 0.86f), Cyan(0.28f));
    {
        const float ix = tA.x + 13 * s, iw = rw - 26 * s, ty = tA.y + 10 * s;
        const float blink = g_busy ? 0.35f + 0.65f * (0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 4.0f)) : 1.0f;
        ImVec4 led = ImGui::ColorConvertU32ToFloat4(g_statusCol);
        led.w = blink;
        dl->AddCircleFilled({ ix + 3.5f * s, ty + g_fMonoSm->FontSize * 0.5f }, 3.5f * s, ImGui::ColorConvertFloat4ToU32(led));
        Text(dl, g_fMonoSm, { ix + 14 * s, ty }, kCyan, g_statusText.c_str(), 0.5f);
        char pct[16];
        snprintf(pct, sizeof pct, "%d%%", int(g_progress + 0.5f));
        Text(dl, g_fMonoSm, { ix + iw - TextW(g_fMonoSm, pct), ty }, kGreen, pct);
        const float py = ty + g_fMonoSm->FontSize + 6 * s;
        dl->AddRectFilled({ ix, py }, { ix + iw, py + 7 * s }, Cyan(0.08f));
        dl->AddRect({ ix, py }, { ix + iw, py + 7 * s }, Cyan(0.25f), 0, 0, s);
        const float fw = iw * std::clamp(g_progress, 0.0f, 100.0f) / 100.0f;
        if (fw > 1)
            dl->AddRectFilledMultiColor({ ix + 1, py + 1 }, { ix + fw - 1, py + 7 * s - 1 }, kCyan, kGreen, kGreen, kCyan);
        // log
        ImGui::SetCursorScreenPos({ ix, py + 14 * s });
        ImGui::PushFont(g_fMono);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##log", { iw, tB.y - (py + 14 * s) - 8 * s });
        for (auto& l : g_log)
        {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "[%s]", l.time.c_str());
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(l.col));
            ImGui::TextWrapped("%s", l.text.c_str());
            ImGui::PopStyleColor();
        }
        if (g_logScroll)
        {
            ImGui::SetScrollHereY(1.0f);
            g_logScroll = false;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    // scanlines over everything
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    for (float y = 0; y < W.y; y += 3 * s)
        fg->AddLine({ 0, y }, { W.x, y }, Cyan(0.022f), 1.0f);

    g_overInteractive = ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive();
    ImGui::End();
}

// ---- style / fonts ----
void BuildFonts()
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    const std::string fonts = core::Utf8(win) + "\\Fonts\\";
    static const ImWchar ranges[] = { 0x0020, 0x00FF, 0x2010, 0x2030, 0x2190, 0x2199, 0x25B0, 0x25FF, 0 };
    auto load = [&](const char* file, const char* fallback, float px)
    {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        ImFont* f = nullptr;
        if (GetFileAttributesA((fonts + file).c_str()) != INVALID_FILE_ATTRIBUTES)
            f = io.Fonts->AddFontFromFileTTF((fonts + file).c_str(), px, &cfg, ranges);
        if (!f && GetFileAttributesA((fonts + fallback).c_str()) != INVALID_FILE_ATTRIBUTES)
            f = io.Fonts->AddFontFromFileTTF((fonts + fallback).c_str(), px, &cfg, ranges);
        if (!f)
        {
            cfg.SizePixels = px;
            f = io.Fonts->AddFontDefault(&cfg);
        }
        return f;
    };
    g_fUi = load("bahnschrift.ttf", "segoeui.ttf", 15.0f * g_s);
    g_fDisplay = load("bahnschrift.ttf", "segoeuib.ttf", 19.0f * g_s);
    g_fDisplaySm = load("bahnschrift.ttf", "segoeuib.ttf", 14.5f * g_s);
    g_fMono = load("consola.ttf", "cour.ttf", 12.5f * g_s);
    g_fMonoSm = load("consola.ttf", "cour.ttf", 11.5f * g_s);
    io.FontDefault = g_fUi;
    io.Fonts->Build();
}

void ApplyStyle()
{
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);
    st.WindowRounding = st.FrameRounding = st.ChildRounding = st.PopupRounding = st.GrabRounding = st.ScrollbarRounding = 0;
    st.FrameBorderSize = 1;
    st.ChildBorderSize = 1;
    st.FramePadding = { 8, 4 };
    st.ItemSpacing = { 8, 6 };
    st.ScrollbarSize = 6;
    ImVec4* c = st.Colors;
    auto v = [](ImU32 u) { return ImGui::ColorConvertU32ToFloat4(u); };
    c[ImGuiCol_Text] = v(kText);
    c[ImGuiCol_TextDisabled] = v(kMuted);
    c[ImGuiCol_FrameBg] = v(Rgba(2, 8, 15, 0.9f));
    c[ImGuiCol_FrameBgHovered] = v(Cyan(0.12f));
    c[ImGuiCol_FrameBgActive] = v(Cyan(0.2f));
    c[ImGuiCol_Border] = v(Cyan(0.28f));
    c[ImGuiCol_PopupBg] = v(Rgba(5, 13, 23, 0.98f));
    c[ImGuiCol_Header] = v(Cyan(0.16f));
    c[ImGuiCol_HeaderHovered] = v(Cyan(0.26f));
    c[ImGuiCol_HeaderActive] = v(Cyan(0.36f));
    c[ImGuiCol_CheckMark] = v(kGreen);
    c[ImGuiCol_Button] = v(Cyan(0.10f));
    c[ImGuiCol_ButtonHovered] = v(Cyan(0.24f));
    c[ImGuiCol_ButtonActive] = v(Cyan(0.36f));
    c[ImGuiCol_ScrollbarBg] = v(Rgba(0, 0, 0, 0));
    c[ImGuiCol_ScrollbarGrab] = v(Cyan(0.28f));
    c[ImGuiCol_ScrollbarGrabHovered] = v(Cyan(0.45f));
    c[ImGuiCol_TextSelectedBg] = v(Cyan(0.3f));
    c[ImGuiCol_ChildBg] = v(Rgba(2, 8, 15, 0.6f));
    st.ScaleAllSizes(g_s);
}

// ---- D3D11 ----
void CreateRtv()
{
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb)
    {
        g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
        bb->Release();
    }
}
// The embedded app icon at 128 px as a texture (straight-alpha RGBA). Null when it cannot load.
ID3D11ShaderResourceView* LoadIconTexture()
{
    const int n = 128;
    HICON icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, n, n, LR_DEFAULTCOLOR);
    if (!icon)
        return nullptr;
    ICONINFO info{};
    GetIconInfo(icon, &info);
    std::vector<uint32_t> px(size_t(n) * n);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB };
    HDC dc = GetDC(nullptr);
    const bool ok = info.hbmColor && GetDIBits(dc, info.hbmColor, 0, n, px.data(), &bi, DIB_RGB_COLORS) == n;
    ReleaseDC(nullptr, dc);
    if (info.hbmColor)
        DeleteObject(info.hbmColor);
    if (info.hbmMask)
        DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    if (!ok)
        return nullptr;
    for (uint32_t& p : px) // BGRA -> RGBA
        p = (p & 0xFF00FF00u) | ((p >> 16) & 0xFF) | ((p & 0xFF) << 16);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = n;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{ px.data(), UINT(n * 4), 0 };
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&d, &init, &tex)))
        g_dev->CreateShaderResourceView(tex, nullptr, &srv), tex->Release();
    return srv;
}

bool CreateDevice()
{
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, want, 2, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, want, 2, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx)))
        return false;
    IDXGIDevice* xd;
    IDXGIAdapter* ad;
    IDXGIFactory2* fac;
    g_dev->QueryInterface(IID_PPV_ARGS(&xd));
    xd->GetAdapter(&ad);
    ad->GetParent(IID_PPV_ARGS(&fac));
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const HRESULT hr = fac->CreateSwapChainForHwnd(g_dev, g_hwnd, &sd, nullptr, nullptr, &g_swap);
    fac->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
    fac->Release();
    ad->Release();
    xd->Release();
    if (FAILED(hr))
        return false;
    CreateRtv();
    return true;
}

// ---- window ----
LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (ImGui_ImplWin32_WndProcHandler(h, m, wp, lp))
        return 1;
    switch (m)
    {
    case WM_NCCALCSIZE:
        if (wp)
        {
            // No system frame. Maximized, keep the window inside the work area (no clipped edges).
            if (IsZoomed(h))
            {
                auto* p = (NCCALCSIZE_PARAMS*)lp;
                MONITORINFO mi{ sizeof mi };
                GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
                p->rgrc[0] = mi.rcWork;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
    {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        RECT rc;
        GetClientRect(h, &rc);
        const int b = int(6 * g_s);
        if (!IsZoomed(h))
        {
            const bool l = pt.x < b, r = pt.x >= rc.right - b, t = pt.y < b, bo = pt.y >= rc.bottom - b;
            if (t && l) return HTTOPLEFT;
            if (t && r) return HTTOPRIGHT;
            if (bo && l) return HTBOTTOMLEFT;
            if (bo && r) return HTBOTTOMRIGHT;
            if (l) return HTLEFT;
            if (r) return HTRIGHT;
            if (t) return HTTOP;
            if (bo) return HTBOTTOM;
        }
        if (pt.y < g_captionBottom && !g_overInteractive)
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO:
    {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = { LONG(760 * g_s), LONG(500 * g_s) };
        return 0;
    }
    case WM_SIZE:
        if (g_swap && wp != SIZE_MINIMIZED)
        {
            if (g_rtv)
                g_rtv->Release(), g_rtv = nullptr;
            g_swap->ResizeBuffers(0, LOWORD(lp), HIWORD(lp), DXGI_FORMAT_UNKNOWN, 0);
            CreateRtv();
        }
        return 0;
    case WM_DPICHANGED:
    {
        g_s = HIWORD(wp) / 96.0f;
        g_rebuildFonts = true;
        const RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE:
        g_quit = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

// Test mode (no screen capture): BL_LAUNCHER_SHOT=<file.bmp> renders hidden, writes the back buffer
// after a few frames and exits. BL_LAUNCHER_PANEL=install|video|controls|update opens a panel,
// BL_LAUNCHER_SIZE=<w>x<h> sets the client size.
bool SaveBackbuffer(const char* path)
{
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (!bb)
        return false;
    D3D11_TEXTURE2D_DESC d;
    bb->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    g_dev->CreateTexture2D(&d, nullptr, &st);
    bool ok = false;
    if (st)
    {
        g_ctx->CopyResource(st, bb);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
        {
            if (FILE* f = fopen(path, "wb"))
            {
                BITMAPFILEHEADER fh{};
                BITMAPINFOHEADER ih{ sizeof ih };
                ih.biWidth = LONG(d.Width);
                ih.biHeight = -LONG(d.Height);
                ih.biPlanes = 1;
                ih.biBitCount = 32;
                fh.bfType = 0x4D42;
                fh.bfOffBits = sizeof fh + sizeof ih;
                fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
                fwrite(&fh, sizeof fh, 1, f);
                fwrite(&ih, sizeof ih, 1, f);
                std::vector<uint8_t> row(d.Width * 4);
                for (UINT y = 0; y < d.Height; y++)
                {
                    const uint8_t* src = (const uint8_t*)m.pData + y * m.RowPitch;
                    for (UINT x = 0; x < d.Width; x++) // RGBA -> BGRA
                        row[x * 4] = src[x * 4 + 2], row[x * 4 + 1] = src[x * 4 + 1], row[x * 4 + 2] = src[x * 4], row[x * 4 + 3] = 255;
                    fwrite(row.data(), 1, row.size(), f);
                }
                ok = fclose(f) == 0;
            }
            g_ctx->Unmap(st, 0);
        }
        st->Release();
    }
    bb->Release();
    return ok;
}

int Main(const std::wstring& updateDir, bool updatePlay)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    core::Emit = EmitQueue;
    g_dir = core::FindInstall();
    strncpy_s(g_instDir, core::Utf8(g_dir.empty() ? core::DefaultInstallDir() : g_dir).c_str(), _TRUNCATE);
    LoadLabels();
    InitSounds();

    WNDCLASSEXW wc{ sizeof wc };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BlacklistRecompLauncher";
    RegisterClassExW(&wc);
    POINT cur;
    GetCursorPos(&cur);
    const HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    UINT dpiX = 96, dpiY = 96;
    if (HMODULE shcore = LoadLibraryW(L"shcore.dll"))
    {
        using Fn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto f = (Fn)GetProcAddress(shcore, "GetDpiForMonitor"))
            f(mon, 0, &dpiX, &dpiY);
    }
    g_s = dpiX / 96.0f;
    MONITORINFO mi{ sizeof mi };
    GetMonitorInfoW(mon, &mi);
    const int w = std::min(int(1040 * g_s), int(mi.rcWork.right - mi.rcWork.left)), hgt = std::min(int(660 * g_s), int(mi.rcWork.bottom - mi.rcWork.top));
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Blacklist Recomp // 4E-SMI",
                             WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CAPTION,
                             mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2, mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - hgt) / 2, w,
                             hgt, nullptr, nullptr, wc.hInstance, nullptr);
    const MARGINS shadow{ 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea(g_hwnd, &shadow);
    SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    if (!CreateDevice())
    {
        MessageBoxW(g_hwnd, L"Direct3D 11 is not available on this PC.", L"Blacklist Recomp", MB_ICONERROR);
        return 1;
    }
    g_iconSrv = LoadIconTexture();
    const char* shot = getenv("BL_LAUNCHER_SHOT");
    if (const char* sz = getenv("BL_LAUNCHER_SIZE"))
    {
        int sw = 0, sh = 0;
        if (sscanf(sz, "%dx%d", &sw, &sh) == 2)
            SetWindowPos(g_hwnd, nullptr, 0, 0, sw, sh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (!shot)
    {
        ShowWindow(g_hwnd, SW_SHOWNORMAL);
        UpdateWindow(g_hwnd);
    }
    if (const char* p = getenv("BL_LAUNCHER_PANEL"))
        g_panel = !strcmp(p, "install") ? PanelInstall : !strcmp(p, "video") ? PanelVideo : !strcmp(p, "controls") ? PanelControls
                : !strcmp(p, "update") ? PanelUpdate : !strcmp(p, "log") ? PanelLog : !strcmp(p, "readme") ? PanelReadme : PanelMap;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    PadsInit();
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    BuildFonts();
    ApplyStyle();

    AddLog("8GRAMLABS // 4E-SMI shell initialized. Build v" + core::VersionUtf8() + ".", kGreen);
    AddLog("Target: Splinter Cell: Blacklist, Xbox 360 (title 555308B6).", Rgba(188, 233, 247));
    if (g_dir.empty())
    {
        AddLog("No install found. Open INSTALL GAME FILES and pick your two discs and Title Update 3.", kAmber);
        SetStatus("SMI TELEMETRY // AWAITING GAME FILES", kAmber);
    }
    else
        AddLog("Install: " + core::Utf8(g_dir) + " (v" + core::Utf8(core::InstalledVersion(g_dir)) + ").", Rgba(188, 233, 247));
    AddLog("Double-click a slot or press EDIT LABELS to rename the command deck.", Rgba(188, 233, 247));

    if (!updateDir.empty())
    {
        g_updateRunning = true;
        const std::wstring d = updateDir;
        RunWorker("update", [d, updatePlay] {
            if (core::Update(d) && updatePlay && core::Play(d))
                PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        });
    }
    // update check (not while this run is itself an update)
    if (updateDir.empty())
        std::thread([] {
            g_release = core::CheckRelease();
            g_releaseState = 1;
            EmitQueue("{\"ev\":\"release\"}");
        }).detach();
    else
        g_releaseState = 1;

    MSG msg;
    while (!g_quit)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT)
                g_quit = true;
        }
        if (g_quit)
            break;
        if (IsIconic(g_hwnd) && !shot)
        {
            Sleep(50);
            DrainEvents();
            continue;
        }
        if (g_rebuildFonts)
        {
            g_rebuildFonts = false;
            ImGui_ImplDX11_InvalidateDeviceObjects();
            BuildFonts();
            ApplyStyle();
        }
        DrainEvents();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        PadsFeed(ImGui::GetIO());
        ImGui::NewFrame();
        Frame();
        ImGui::Render();
        const float clear[4] = { 2 / 255.0f, 5 / 255.0f, 9 / 255.0f, 1 };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        static int frames;
        if (shot && ++frames == 90)
        {
            SaveBackbuffer(shot);
            g_quit = true;
        }
        g_swap->Present(shot ? 0 : 1, 0);
    }
    if (g_busy && g_busyOp == "install")
    {
        core::g_cancel = true; // an install in progress removes what it wrote
        for (int i = 0; i < 200 && g_busy; i++)
            Sleep(50);
    }
    if (g_iconSrv)
        g_iconSrv->Release();
    ImGui_ImplDX11_Shutdown();
    PadsShutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    DestroyWindow(g_hwnd);
    return 0;
}

} // namespace

int Run() { return Main({}, false); }
int RunUpdate(const std::wstring& dir, bool play) { return Main(dir, play); }

} // namespace ui
