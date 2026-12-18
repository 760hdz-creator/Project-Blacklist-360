// Host controllers (pad.h): XInput pads 0-3, then the SDL3 gamepads XInput does not show.
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>
#include <input.h>
#include <pad.h>
#include <runtime.h>
#include <settings.h>
#ifdef SCDA_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace {
std::mutex g_mutex;
constexpr uint32_t kRumbleMs = 0xFFFF; // SDL's longest rumble (SDL_MAX_RUMBLE_DURATION_MS, internal)
// XInputGetState on an empty slot is slow (it looks for a new device): empty slots are asked once a second.
constexpr ULONGLONG kProbeMs = 1000;
ULONGLONG g_nextProbe[XUSER_MAX_COUNT];
#ifdef SCDA_HAVE_SDL3
bool g_sdl; // SDL gamepad subsystem up
struct SdlPad
{
    SDL_JoystickID id;
    SDL_Gamepad* pad;
    bool xinputBacked;
    uint16_t low, high; // last vibration the title set
};
std::vector<SdlPad> g_pads; // open SDL gamepads, in the order they were found

// SDL is started on the first poll. Its own thread handles device notifications; the game window
// is not an SDL window, so the pads keep reporting while it is in the background (as XInput does).
void SdlInit()
{
    static bool tried;
    if (tried)
        return;
    tried = true;
    // Scripted test runs (SCDA_AUTOPRESS) press buttons themselves: no SDL, so a test run never opens
    // the host's HID devices (a faulty virtual-joystick driver, vjoy.sys 2.1.9, bugchecked the PC twice).
    if (getenv("SCDA_AUTOPRESS") || getenv("SCDA_AUTOPRESS2"))
    {
        RuntimeLog("[input] SCDA_AUTOPRESS set: XInput only, SDL not started\n");
        return;
    }
    if (!LoadInputSettings(SettingsPath()).sdlGamepads)
    {
        RuntimeLog("[input] [Input] PlayStationNative=0: XInput only\n");
        return;
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD))
    {
        RuntimeLog("[input] SDL_Init failed (%s): XInput only\n", SDL_GetError());
        return;
    }
    g_sdl = true;
    const int v = SDL_GetVersion();
    RuntimeLog("[input] SDL %d.%d.%d gamepads\n", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
}

// Polls SDL (devices and state): closes the pads that left, opens the new ones. Caller holds g_mutex.
void SdlPoll()
{
    SdlInit();
    if (!g_sdl)
        return;
    SDL_UpdateGamepads();
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST); // nothing reads SDL's queue
    for (size_t i = 0; i < g_pads.size();)
    {
        if (SDL_GamepadConnected(g_pads[i].pad))
        {
            i++;
            continue;
        }
        RuntimeLog("[input] SDL gamepad %u disconnected\n", unsigned(g_pads[i].id));
        SDL_CloseGamepad(g_pads[i].pad);
        g_pads.erase(g_pads.begin() + i);
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; i++)
    {
        if (std::any_of(g_pads.begin(), g_pads.end(), [&](const SdlPad& p) { return p.id == ids[i]; }))
            continue;
        SDL_Gamepad* pad = SDL_OpenGamepad(ids[i]);
        if (!pad)
            continue;
        const char* name = SDL_GetGamepadName(pad);
        const char* path = SDL_GetGamepadPath(pad);
        const SDL_GamepadType type = SDL_GetGamepadType(pad);
        const bool backed = type == SDL_GAMEPAD_TYPE_XBOX360 || type == SDL_GAMEPAD_TYPE_XBOXONE ||
            (path && (strstr(path, "IG_") || strstr(path, "ig_") || strncmp(path, "XInput", 6) == 0));
        RuntimeLog("[input] SDL gamepad %u: %s type %d%s\n", unsigned(ids[i]), name ? name : "?", int(type),
            backed ? " (XInput device)" : "");
        g_pads.push_back({ ids[i], pad, backed, 0, 0 });
    }
    SDL_free(ids);
}
#endif
} // namespace

#ifdef SCDA_HAVE_SDL3
XINPUT_GAMEPAD PadFromSdl(const bool* buttons, const int16_t* axes)
{
    static const struct { int sdl; uint16_t button; } kButtons[] = {
        { SDL_GAMEPAD_BUTTON_SOUTH, XINPUT_GAMEPAD_A }, { SDL_GAMEPAD_BUTTON_EAST, XINPUT_GAMEPAD_B },
        { SDL_GAMEPAD_BUTTON_WEST, XINPUT_GAMEPAD_X }, { SDL_GAMEPAD_BUTTON_NORTH, XINPUT_GAMEPAD_Y },
        { SDL_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK }, { SDL_GAMEPAD_BUTTON_TOUCHPAD, XINPUT_GAMEPAD_BACK },
        { SDL_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK, XINPUT_GAMEPAD_LEFT_THUMB }, { SDL_GAMEPAD_BUTTON_RIGHT_STICK, XINPUT_GAMEPAD_RIGHT_THUMB },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { SDL_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT },
    };
    XINPUT_GAMEPAD g{};
    for (auto& b : kButtons)
        if (buttons[b.sdl])
            g.wButtons |= b.button;
    auto flip = [](int16_t v) { return int16_t(std::min(-int(v), 32767)); };
    auto trigger = [](int16_t v) { return uint8_t((std::clamp(int(v), 0, 32767) * 255 + 16383) / 32767); };
    g.sThumbLX = axes[SDL_GAMEPAD_AXIS_LEFTX];
    g.sThumbLY = flip(axes[SDL_GAMEPAD_AXIS_LEFTY]);
    g.sThumbRX = axes[SDL_GAMEPAD_AXIS_RIGHTX];
    g.sThumbRY = flip(axes[SDL_GAMEPAD_AXIS_RIGHTY]);
    g.bLeftTrigger = trigger(axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER]);
    g.bRightTrigger = trigger(axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER]);
    return g;
}
#endif

void PadSkipXInputDuplicates(const bool* xinputBacked, int count, int xinputConnected, bool* skip)
{
    for (int i = 0; i < count; i++)
    {
        skip[i] = xinputBacked[i] && xinputConnected > 0;
        xinputConnected -= skip[i];
    }
}

bool PadActive(const XINPUT_GAMEPAD& g)
{
    return g.wButtons || g.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD || g.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ||
        !StickIdle(g.sThumbLX, g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) ||
        !StickIdle(g.sThumbRX, g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
}

int PadList(PadState out[kMaxPads])
{
    std::lock_guard lock(g_mutex);
    int n = 0, xinput = 0;
    const ULONGLONG now = GetTickCount64();
    for (DWORD i = 0; i < XUSER_MAX_COUNT; i++)
    {
        if (now < g_nextProbe[i])
            continue;
        XINPUT_STATE x{};
        if (XInputGetState(i, &x) != ERROR_SUCCESS)
        {
            g_nextProbe[i] = now + kProbeMs;
            continue;
        }
        out[n++] = { i, x.Gamepad, PadKind::Xbox, false };
        xinput++;
    }
#ifdef SCDA_HAVE_SDL3
    SdlPoll();
    bool backed[64], skip[64];
    const int count = int(std::min<size_t>(g_pads.size(), 64));
    for (int i = 0; i < count; i++)
        backed[i] = g_pads[i].xinputBacked;
    PadSkipXInputDuplicates(backed, count, xinput, skip);
    for (int p = 0; p < count && n < kMaxPads; p++)
    {
        if (skip[p])
            continue;
        SDL_Gamepad* pad = g_pads[p].pad;
        bool buttons[SDL_GAMEPAD_BUTTON_COUNT];
        int16_t axes[SDL_GAMEPAD_AXIS_COUNT];
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
            buttons[i] = SDL_GetGamepadButton(pad, SDL_GamepadButton(i));
        for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
            axes[i] = SDL_GetGamepadAxis(pad, SDL_GamepadAxis(i));
        const SDL_GamepadType type = SDL_GetGamepadType(pad);
        out[n++] = { kSdlPadBase + g_pads[p].id, PadFromSdl(buttons, axes),
            type == SDL_GAMEPAD_TYPE_PS4 ? PadKind::PS4 : type == SDL_GAMEPAD_TYPE_PS5 ? PadKind::PS5 : PadKind::Xbox, true };
    }
#endif
    return n;
}

std::string PadName(uint64_t id)
{
    if (id < kSdlPadBase)
        return "Xbox controller " + std::to_string(id + 1);
#ifdef SCDA_HAVE_SDL3
    std::lock_guard lock(g_mutex);
    for (auto& p : g_pads)
        if (kSdlPadBase + p.id == id)
            if (const char* name = SDL_GetGamepadName(p.pad))
                return name;
#endif
    return "Controller";
}

bool PadGetState(XINPUT_GAMEPAD& g, PadKind* kind)
{
    PadState pads[kMaxPads];
    const bool any = PadList(pads) > 0;
    g = any ? pads[0].g : XINPUT_GAMEPAD{};
    if (kind)
        *kind = any ? pads[0].kind : PadKind::None;
    return any;
}

void PadSetVibration(uint64_t id, uint16_t low, uint16_t high)
{
    if (id < kSdlPadBase)
    {
        XINPUT_VIBRATION v{ low, high };
        XInputSetState(DWORD(id), &v);
        return;
    }
#ifdef SCDA_HAVE_SDL3
    std::lock_guard lock(g_mutex);
    for (auto& p : g_pads)
    {
        if (kSdlPadBase + p.id != id)
            continue;
        p.low = low, p.high = high;
        // Not 0 ("until changed"): that also stops SDL resending it, and a DualShock 4 drops rumble
        // after ~5 s. Repeated calls with the same speeds only extend it.
        // Logged once each way, so a player's blacklist.log shows whether the pad took the rumble.
        static bool loggedOk, loggedFail;
        const bool ok = SDL_RumbleGamepad(p.pad, low, high, kRumbleMs);
        if ((low || high) && !(ok ? loggedOk : loggedFail))
        {
            (ok ? loggedOk : loggedFail) = true;
            RuntimeLog(ok ? "[input] SDL rumble %u/%u ok\n" : "[input] SDL rumble %u/%u failed: %s\n", low, high, ok ? "" : SDL_GetError());
        }
    }
#endif
}
