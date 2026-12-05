// GPUs and monitors for the [Display] GPU / Monitor settings (game: renderer + window; launcher: its combos).
// Header-only so the launcher (built apart, tools/launcher/build.bat) shares it. Needs dxgi.lib and user32.lib.
#pragma once
#include <windows.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

// Settings values are read lowercased: names compare without case.
inline bool SameDeviceName(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return tolower((unsigned char)x) == tolower((unsigned char)y); });
}

struct GpuInfo
{
    std::string name;      // DXGI adapter description: the [Display] GPU value
    uint64_t videoMB = 0;  // dedicated video memory
};

// Hardware adapters, fastest first (DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE order); the software rasterizer is left out.
inline std::vector<GpuInfo> ListGpus()
{
    std::vector<GpuInfo> out;
    IDXGIFactory6* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory))))
        return out;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1),
             reinterpret_cast<void**>(&adapter))); i++)
    {
        DXGI_ADAPTER_DESC1 d{};
        adapter->GetDesc1(&d);
        adapter->Release();
        if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;
        char name[256];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name), nullptr, nullptr);
        out.push_back({ name, uint64_t(d.DedicatedVideoMemory >> 20) });
    }
    factory->Release();
    return out;
}

// The adapter named by the [Display] GPU value (empty = the fastest); null if none matches (caller falls back).
// The caller releases it.
inline IDXGIAdapter1* FindGpu(const std::string& name)
{
    IDXGIFactory6* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory))))
        return nullptr;
    IDXGIAdapter1* adapter = nullptr, *found = nullptr;
    for (UINT i = 0; !found && SUCCEEDED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1),
             reinterpret_cast<void**>(&adapter))); i++)
    {
        DXGI_ADAPTER_DESC1 d{};
        adapter->GetDesc1(&d);
        char desc[256];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, desc, sizeof(desc), nullptr, nullptr);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (name.empty() || SameDeviceName(name, desc)))
            found = adapter;
        else
            adapter->Release();
    }
    factory->Release();
    return found;
}

struct MonitorEntry
{
    std::string device;  // "\\.\DISPLAY2": the [Display] Monitor value
    RECT rect{};         // desktop coordinates
    RECT work{};         // without the taskbar
    bool primary = false;
    uint32_t width = 0, height = 0, hz = 0; // current mode (real pixels, whatever the caller's DPI awareness)
};

// Monitors in Windows' order; the primary is marked.
inline std::vector<MonitorEntry> ListMonitors()
{
    std::vector<MonitorEntry> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL
    {
        MONITORINFOEXA mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoA(m, &mi))
        {
            MonitorEntry e;
            e.device = mi.szDevice;
            e.rect = mi.rcMonitor;
            e.work = mi.rcWork;
            e.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            DEVMODEA dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
                e.width = dm.dmPelsWidth, e.height = dm.dmPelsHeight, e.hz = dm.dmDisplayFrequency;
            reinterpret_cast<std::vector<MonitorEntry>*>(p)->push_back(e);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&out));
    return out;
}

// "Monitor 2: 3440x1440 143 Hz (primary)" (number = the DISPLAYn digits).
inline std::string MonitorLabel(const MonitorEntry& m)
{
    std::string n = m.device;
    const size_t digits = n.find_last_not_of("0123456789");
    n = digits == std::string::npos ? n : n.substr(digits + 1);
    return "Monitor " + n + ": " + std::to_string(m.width) + "x" + std::to_string(m.height) + " " + std::to_string(m.hz) + " Hz" +
        (m.primary ? " (primary)" : "");
}

// The monitor named by the [Display] Monitor value; the primary when empty or not connected.
inline MonitorEntry PickMonitor(const std::string& device)
{
    const std::vector<MonitorEntry> all = ListMonitors();
    for (const MonitorEntry& m : all)
        if (!device.empty() && SameDeviceName(m.device, device))
            return m;
    for (const MonitorEntry& m : all)
        if (m.primary)
            return m;
    return all.empty() ? MonitorEntry{} : all.front();
}
