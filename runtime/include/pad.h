// Host controllers: XInput pads 0-3 (Xbox pads, Steam Input / DS4Windows virtual pads), then the SDL3
// gamepads XInput does not show (DualShock 4, DualSense, Switch Pro, ...) mapped to the Xbox 360 layout.
// Built without SDL3 (external/SDL missing): XInput only. Which pad plays which guest player: players.h.
#pragma once
#include <windows.h>
#include <xinput.h>
#include <cstdint>
#include <string>

// Which pad answered: its button prompts (prompts.h).
enum class PadKind { None, Xbox, PS4, PS5 };

constexpr int kMaxPads = 8;
struct PadState
{
    uint64_t id = 0;   // XInput: its index (0-3); SDL: kSdlPadBase + the SDL instance id
    XINPUT_GAMEPAD g{};
    PadKind kind = PadKind::None;
    bool sdl = false;
};
constexpr uint64_t kSdlPadBase = 0x100;
// Every connected pad, XInput first. Returns the count. Thread-safe.
int PadList(PadState out[kMaxPads]);
// A name for the F1 menu: "Xbox controller 1", or SDL's name ("PS4 Controller").
std::string PadName(uint64_t id);
// A button, trigger or stick of the pad is in use (sticks: outside the XInput deadzone).
bool PadActive(const XINPUT_GAMEPAD& g);
// Current state of the first connected pad; false (and an idle g) when none is connected. Thread-safe.
bool PadGetState(XINPUT_GAMEPAD& g, PadKind* kind = nullptr);
// Motor speeds (0..65535) of one pad, held until changed, as XInputSetState. Thread-safe.
void PadSetVibration(uint64_t id, uint16_t low, uint16_t high);

// SDL gamepad state -> XINPUT_GAMEPAD. buttons[SDL_GAMEPAD_BUTTON_COUNT] and
// axes[SDL_GAMEPAD_AXIS_COUNT] are indexed by SDL_GamepadButton / SDL_GamepadAxis. Positional
// face buttons (south A, east B, west X, north Y); Share/Create and the touchpad click are Back,
// Options Start; stick Y flips to up-positive; triggers 0..32767 -> 0..255.
XINPUT_GAMEPAD PadFromSdl(const bool* buttons, const int16_t* axes);
// SDL pads that XInput already shows are skipped: of the SDL pads that look XInput-backed (Xbox type, or a
// device path with "IG_"), as many as XInput has connected. xinputBacked[i] per SDL pad, in SDL's order;
// skip[i] is set for the ones to leave out.
void PadSkipXInputDuplicates(const bool* xinputBacked, int count, int xinputConnected, bool* skip);
