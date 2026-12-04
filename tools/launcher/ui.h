// The launcher window (WebView2 page res/ui.html). Run: the main window. RunUpdate: the same window
// showing an update in progress (started by the in-game or launcher updater), then the game or the launcher.
#pragma once
#include <string>

namespace ui {
int Run();
int RunUpdate(const std::wstring& dir, bool play);
}
