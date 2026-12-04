// Headless stand-in for ui.cpp (build.bat --no-ui): tests of the core without WebView2.
#include <windows.h>
#include "core.h"
#include "ui.h"
namespace ui {
int Run() { MessageBoxW(nullptr, L"Built without the launcher window.", L"Blacklist Recomp", MB_OK); return 1; }
int RunUpdate(const std::wstring& dir, bool play)
{
    const bool ok = core::Update(dir);
    return ok && play ? (core::Play(dir) ? 0 : 3) : ok ? 0 : 1;
}
}
