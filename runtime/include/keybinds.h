// Keyboard/mouse bindings: which keys press which pad control (settings.ini [Keyboard], one line per
// control, keys comma-separated, e.g. "A=E, Enter"). The keyboard drives the same virtual pad as a
// controller; the keyboard button prompts (prompts.cpp) show the first key bound to each control.
// Controller remapping: settings.ini [Controller], one line per physical button, e.g. "A=B" (the pad's A
// presses B), "Y=None" (off); SwapSticks=1 swaps the two sticks.
#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <vector>
#include <windows.h>
#include <xinput.h>

enum class Control
{
    A, B, X, Y, LB, RB, LT, RT, LS, RS, Back, Start, DpadUp, DpadDown, DpadLeft, DpadRight,
    MoveUp, MoveDown, MoveLeft, MoveRight, LookUp, LookDown, LookLeft, LookRight,
    Walk, // held: the left stick at walking speed (keyboard movement is full deflection otherwise)
    Count
};

// Key codes are Win32 virtual keys (mouse buttons VK_LBUTTON...VK_XBUTTON2); the wheel has two pseudo keys.
constexpr int kWheelUp = 0x1001, kWheelDown = 0x1002;

struct KeyBindings
{
    std::array<std::vector<int>, size_t(Control::Count)> keys;
    const std::vector<int>& operator[](Control c) const { return keys[size_t(c)]; }
    std::vector<int>& operator[](Control c) { return keys[size_t(c)]; }
};

KeyBindings DefaultKeyBindings();
// Defaults, then every [Keyboard] line that parses replaces that control's keys ("None" = unbound).
KeyBindings LoadKeyBindings(const std::filesystem::path& ini);
KeyBindings CurrentKeyBindings(); // the user's settings.ini, reloaded after InputSettingsChanged() (settings.h)
void SaveKeyBinding(Control c, const std::vector<int>& keys); // [Keyboard] line + InputSettingsChanged()

const char* ControlName(Control c); // the [Keyboard] key: "A", "LT", "DpadUp", "MoveUp", ...
int ParseKeyName(const std::string& name); // "E", "Space", "LMB", "WheelDown", "F5", ... -> code, 0 unknown
std::string KeyName(int code);             // code -> the name ParseKeyName reads
std::string KeyLabel(int code);            // short label for a key cap: "E", "SPACE", "ENTER", "1"
bool IsMouseKey(int code);                 // a mouse button or the wheel

// The 16 pad buttons (A .. DpadRight, triggers included) a controller can remap.
constexpr size_t kPadButtons = size_t(Control::DpadRight) + 1;
struct PadRemap
{
    std::array<Control, kPadButtons> to; // physical button i presses to[i]; Control::Count = unbound
    bool swapSticks = false;
    PadRemap();
    bool Identity() const;
};
PadRemap LoadPadRemap(const std::filesystem::path& ini);
PadRemap CurrentPadRemap(); // reloaded after InputSettingsChanged()
void SavePadRemap(Control from, Control to); // [Controller] line + InputSettingsChanged()
void SaveSwapSticks(bool swap);
// Applies the remap to a physical pad's state (triggers count as pressed past the XInput threshold; a
// button remapped to a trigger pulls it fully).
void ApplyPadRemap(const PadRemap& remap, XINPUT_GAMEPAD& g);
