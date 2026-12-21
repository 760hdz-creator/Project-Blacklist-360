// XamInput* and the local profile. Semantics follow Xenia (BSD): one offline profile, signed in
// locally, in user slot 0. Guest pads 0 and 1 are the two player seats (players.h): each is a host pad (pad.h)
// and/or a keyboard and mouse (while the game window has focus), or a script (SCDA_AUTOPRESS, SCDA_AUTOPRESS2).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <gpu/frame_queue.h>
#include <input.h>
#include <keybinds.h>
#include <pad.h>
#include <players.h>
#include <prompts.h>
#include <runtime.h>
#include <settings.h>

constexpr uint32_t kErrorSuccess = 0, kErrorDeviceNotConnected = 0x48F, kErrorNoSuchUser = 0x525;
constexpr uint64_t kLocalXuid = 0xE000000053434441ull; // offline XUID ('SCDA')

void StoreInputState(uint32_t addr, uint32_t packet, const XINPUT_GAMEPAD& g)
{
    GuestStore32(addr, packet);
    GuestStore16(addr + 4, g.wButtons);
    g_base[addr + 6] = g.bLeftTrigger;
    g_base[addr + 7] = g.bRightTrigger;
    GuestStore16(addr + 8, uint16_t(g.sThumbLX));
    GuestStore16(addr + 10, uint16_t(g.sThumbLY));
    GuestStore16(addr + 12, uint16_t(g.sThumbRX));
    GuestStore16(addr + 14, uint16_t(g.sThumbRY));
}

XINPUT_GAMEPAD KeyboardGamepad(bool (*down)(int vk), const KeyBindings& keys, bool wheelUp, bool wheelDown, const bool* walkOn)
{
    auto held = [&](Control c)
    {
        for (const int k : keys[c])
            if (k == kWheelUp ? wheelUp : k == kWheelDown ? wheelDown : down(k))
                return true;
        return false;
    };
    static const struct { Control control; uint16_t button; } kButtons[] = {
        { Control::A, XINPUT_GAMEPAD_A }, { Control::B, XINPUT_GAMEPAD_B }, { Control::X, XINPUT_GAMEPAD_X }, { Control::Y, XINPUT_GAMEPAD_Y },
        { Control::LB, XINPUT_GAMEPAD_LEFT_SHOULDER }, { Control::RB, XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { Control::LS, XINPUT_GAMEPAD_LEFT_THUMB }, { Control::RS, XINPUT_GAMEPAD_RIGHT_THUMB },
        { Control::Back, XINPUT_GAMEPAD_BACK }, { Control::Start, XINPUT_GAMEPAD_START },
        { Control::DpadUp, XINPUT_GAMEPAD_DPAD_UP }, { Control::DpadDown, XINPUT_GAMEPAD_DPAD_DOWN },
        { Control::DpadLeft, XINPUT_GAMEPAD_DPAD_LEFT }, { Control::DpadRight, XINPUT_GAMEPAD_DPAD_RIGHT },
    };
    XINPUT_GAMEPAD g{};
    for (auto& b : kButtons)
        if (held(b.control))
            g.wButtons |= b.button;
    // Walk: the left stick at ~40 % (movement speed follows the stick).
    const int full = (walkOn ? *walkOn : held(Control::Walk)) ? 13000 : 32767;
    auto axis = [&](Control neg, Control pos, int scale) { return int16_t((held(pos) ? scale : 0) - (held(neg) ? scale : 0)); };
    g.sThumbLX = axis(Control::MoveLeft, Control::MoveRight, full);
    g.sThumbLY = axis(Control::MoveDown, Control::MoveUp, full);
    g.sThumbRX = axis(Control::LookLeft, Control::LookRight, 32767);
    g.sThumbRY = axis(Control::LookDown, Control::LookUp, 32767);
    g.bLeftTrigger = held(Control::LT) ? 255 : 0;
    g.bRightTrigger = held(Control::RT) ? 255 : 0;
    return g;
}

static std::atomic<int> g_mouseDx, g_mouseDy, g_mouseWheel;

void MouseAccumulate(int dx, int dy, int wheel)
{
    g_mouseDx += dx;
    g_mouseDy += dy;
    g_mouseWheel += wheel;
}

void MouseTake(int& dx, int& dy, int& wheel)
{
    dx = g_mouseDx.exchange(0);
    dy = g_mouseDy.exchange(0);
    wheel = g_mouseWheel.exchange(0);
}

void MouseToStick(int dx, int dy, float sensitivity, bool invertY, int16_t& rx, int16_t& ry)
{
    auto stick = [&](int d) { return int16_t(std::clamp(d * sensitivity / 50.0f, -1.0f, 1.0f) * 32767.0f); };
    rx = stick(dx);
    ry = stick(invertY ? dy : -dy);
}

void MouseToAxis(int dx, int dy, float sensitivity, bool invertY, float& x, float& y)
{
    x = dx * sensitivity / 50.0f;
    y = (invertY ? dy : -dy) * sensitivity / 50.0f;
}

static std::atomic<int> g_directDx, g_directDy;
static std::atomic<bool> g_stickFromMouse; // player 1's right stick of the last poll came from the mouse (direct aim)

bool DirectAimStickFromMouse()
{
    return g_stickFromMouse.load();
}
static std::atomic<uint64_t> g_directFrame{ 0 }; // frame + 1 of the last camera tick that used direct aim, 0 = never

void DirectAimAdd(int dx, int dy)
{
    g_directDx += dx;
    g_directDy += dy;
}

void DirectAimTake(int& dx, int& dy)
{
    dx = g_directDx.exchange(0);
    dy = g_directDy.exchange(0);
}

void DirectAimMark(uint64_t frame)
{
    g_directFrame = frame + 1;
}

bool DirectAimActive()
{
    const uint64_t marked = g_directFrame.load();
    return marked && Frames().FramesEnded() + 1 - marked <= 3;
}

void DirectAimDelta(int dx, int dy, float sensitivity, bool invertY, int& yaw, int& pitch, float& carryYaw, float& carryPitch)
{
    carryYaw += dx * sensitivity * kDirectAimUnitsPerCount;
    carryPitch += (invertY ? dy : -dy) * sensitivity * kDirectAimUnitsPerCount;
    yaw = int(carryYaw), pitch = int(carryPitch); // whole units; the rest carries to the next tick (slow motion adds up)
    carryYaw -= float(yaw), carryPitch -= float(pitch);
}

static std::atomic<uint64_t> g_mouseAim{ 0 }; // two floats (x, y) of the last poll, 0 = idle

bool MouseAimAxis(float& x, float& y)
{
    static const bool on = getenv("SCDA_MOUSE_RAW") != nullptr; // experimental until the turn cap is found
    const uint64_t v = g_mouseAim.load();
    if (!on || !v)
        return false;
    const uint32_t lo = uint32_t(v), hi = uint32_t(v >> 32);
    memcpy(&x, &lo, 4);
    memcpy(&y, &hi, 4);
    return x != 0.0f || y != 0.0f;
}

void MouseWindow::Add(double t, int dx, int dy)
{
    if (!dx && !dy)
        return;
    samples_[(head_ + count_) % 256] = { t, dx, dy };
    if (count_ < 256)
        count_++;
    else
        head_ = (head_ + 1) % 256;
}

void MouseWindow::Sum(double t, int& dx, int& dy)
{
    while (count_ && samples_[head_].t <= t - kWindow)
        head_ = (head_ + 1) % 256, count_--;
    dx = dy = 0;
    for (unsigned i = 0; i < count_; i++)
        dx += samples_[(head_ + i) % 256].dx, dy += samples_[(head_ + i) % 256].dy;
}

bool StickIdle(int16_t x, int16_t y, int deadzone)
{
    return int64_t(x) * x + int64_t(y) * y <= int64_t(deadzone) * deadzone;
}

// Route waits: armed in order; g_routeFired[i] = frame wait i fired, -1 before.
static std::mutex g_routeMutex;
static std::vector<RouteWait> g_routeWaits;
static std::vector<int64_t> g_routeFired;
static std::atomic<size_t> g_routeNext{ 0 };
static std::atomic<bool> g_routeActive{ false };

void RouteReset(const std::vector<RouteWait>& waits)
{
    std::lock_guard lock(g_routeMutex);
    g_routeWaits = waits;
    g_routeFired.assign(waits.size(), -1);
    g_routeNext = 0;
    g_routeActive = !waits.empty();
}

bool RouteActive() { return g_routeActive; }

void RouteFeedLog(const char* line, uint64_t frame)
{
    if (!g_routeActive || strncmp(line, "[route]", 7) == 0)
        return;
    std::unique_lock lock(g_routeMutex);
    size_t i = g_routeNext;
    if (i >= g_routeWaits.size() || g_routeWaits[i].draws || !strstr(line, g_routeWaits[i].text.c_str()))
        return;
    std::string why = "log: " + g_routeWaits[i].text;
    g_routeFired[i] = int64_t(frame);
    g_routeNext = i + 1;
    if (i + 1 == g_routeWaits.size())
        g_routeActive = false;
    lock.unlock(); // RuntimeLog feeds the route again
    RuntimeLog("[route] wait %zu fired at frame %llu (%s)\n", i, (unsigned long long)frame, why.c_str());
}

void RouteFeedDraws(uint32_t drawn, uint64_t frame)
{
    if (!g_routeActive)
        return;
    std::unique_lock lock(g_routeMutex);
    size_t i = g_routeNext;
    if (i >= g_routeWaits.size() || !g_routeWaits[i].draws || drawn < g_routeWaits[i].minDraws)
        return;
    g_routeFired[i] = int64_t(frame);
    g_routeNext = i + 1;
    if (i + 1 == g_routeWaits.size())
        g_routeActive = false;
    lock.unlock();
    RuntimeLog("[route] wait %zu fired at frame %llu (draws %u)\n", i, (unsigned long long)frame, drawn);
}

int64_t RouteFiredFrame(int anchor)
{
    std::lock_guard lock(g_routeMutex);
    return anchor >= 0 && size_t(anchor) < g_routeFired.size() ? g_routeFired[anchor] : -1;
}

std::vector<AutoPress> ParseAutoPress(const char* text)
{
    return ParseAutoPress(text, nullptr);
}

std::vector<AutoPress> ParseAutoPress(const char* text, std::vector<RouteWait>* waits)
{
    static const struct { const char* name; uint16_t button; } kNames[] = {
        { "A", XINPUT_GAMEPAD_A }, { "B", XINPUT_GAMEPAD_B }, { "X", XINPUT_GAMEPAD_X }, { "Y", XINPUT_GAMEPAD_Y },
        { "START", XINPUT_GAMEPAD_START }, { "BACK", XINPUT_GAMEPAD_BACK }, { "UP", XINPUT_GAMEPAD_DPAD_UP },
        { "DOWN", XINPUT_GAMEPAD_DPAD_DOWN }, { "LEFT", XINPUT_GAMEPAD_DPAD_LEFT }, { "RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT },
        { "LB", XINPUT_GAMEPAD_LEFT_SHOULDER }, { "RB", XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { "LS", XINPUT_GAMEPAD_LEFT_THUMB }, { "RS", XINPUT_GAMEPAD_RIGHT_THUMB },
    };
    std::vector<AutoPress> out;
    std::string s = text ? text : "";
    for (size_t pos = 0; pos <= s.size();)
    {
        size_t end = s.find(',', pos);
        if (end == std::string::npos)
            end = s.size();
        std::string item = s.substr(pos, end - pos);
        pos = end + 1;
        item.erase(0, item.find_first_not_of(' '));
        if (item.compare(0, 5, "wait:") == 0)
        {
            if (!waits)
                continue;
            if (item.compare(5, 4, "log:") == 0 && item.size() > 9)
                waits->push_back({ false, item.substr(9), 0 });
            else if (item.compare(5, 6, "draws:") == 0 && atoi(item.c_str() + 11) > 0)
                waits->push_back({ true, "", uint32_t(atoi(item.c_str() + 11)) });
            continue;
        }
        int anchor = -1;
        if (item[0] == '+')
        {
            if (!waits || waits->empty())
                continue;
            anchor = int(waits->size()) - 1;
            item.erase(0, 1);
        }
        size_t colon = item.find(':');
        if (colon == std::string::npos)
            continue;
        std::string name = item.substr(colon + 1);
        name.erase(0, name.find_first_not_of(' '));
        for (auto& c : name)
            c = char(toupper((unsigned char)c));
        int frame = atoi(item.c_str());
        int frames = int(kAutoPressFrames);
        if (size_t c2 = name.find(':'); c2 != std::string::npos)
        {
            frames = atoi(name.c_str() + c2 + 1);
            name.resize(c2);
        }
        if (frame < 0 || frames <= 0)
            continue;
        for (auto& n : kNames)
            if (name == n.name)
                out.push_back({ uint32_t(frame), n.button, uint32_t(frames), -1, 0, anchor });
        static const char* const kAxes[] = { "LX", "LY", "RX", "RY", "LT", "RT" };
        size_t eq = name.find('=');
        if (eq == std::string::npos)
            continue;
        float value = float(atof(name.c_str() + eq + 1));
        name.resize(eq);
        for (int a = 0; a < 6; a++)
            if (name == kAxes[a] && value >= (a < 4 ? -1.0f : 0.0f) && value <= 1.0f)
                out.push_back({ uint32_t(frame), 0, uint32_t(frames), a, value, anchor });
    }
    return out;
}

void AutoPressApply(const std::vector<AutoPress>& script, uint32_t frame, XINPUT_GAMEPAD& g)
{
    for (auto& p : script)
    {
        uint64_t start = p.frame;
        if (p.anchor >= 0)
        {
            int64_t fired = RouteFiredFrame(p.anchor);
            if (fired < 0)
                continue;
            start += uint64_t(fired);
        }
        if (frame < start || frame >= start + p.frames)
            continue;
        g.wButtons |= p.buttons;
        int16_t stick = int16_t(std::lround(p.value * 32767.0f));
        if (p.value < 0)
            stick = int16_t(std::lround(p.value * 32768.0f));
        switch (p.axis)
        {
        case 0: g.sThumbLX = stick; break;
        case 1: g.sThumbLY = stick; break;
        case 2: g.sThumbRX = stick; break;
        case 3: g.sThumbRY = stick; break;
        case 4: g.bLeftTrigger = uint8_t(std::lround(p.value * 255.0f)); break;
        case 5: g.bRightTrigger = uint8_t(std::lround(p.value * 255.0f)); break;
        }
    }
}

uint16_t AutoPressButtons(const std::vector<AutoPress>& script, uint32_t frame)
{
    XINPUT_GAMEPAD g{};
    AutoPressApply(script, frame, g);
    return g.wButtons;
}

static std::atomic<bool> g_inputBlocked, g_waitRelease[kPlayers];
void SetInputBlocked(bool blocked)
{
    if (!blocked && g_inputBlocked)
        for (auto& wait : g_waitRelease)
            wait = true; // the closing L3+R3 / Esc is still held
    if (blocked)
        InputRawClear(); // the menu takes the raw input: key releases would be missed
    g_inputBlocked = blocked;
}
bool InputBlocked() { return g_inputBlocked; }

void FilterMenuShortcut(XINPUT_GAMEPAD& g, bool escapeDown, bool& waitRelease)
{
    constexpr WORD thumbs = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    if (waitRelease && (g.wButtons || escapeDown))
    {
        g = XINPUT_GAMEPAD{};
        return;
    }
    waitRelease = false;
    if ((g.wButtons & thumbs) == thumbs)
        g.wButtons &= ~thumbs;
}

static bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

static bool GameWindowFocused()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

// SCDA_AUTOPRESS=<script> or @<file> holding the script (long soak scripts). Parsed once, at AutoPressInit
// (startup, so route waits see the boot's log lines) or the first input poll.
static std::vector<AutoPress> LoadAutoPress(const char* env, std::vector<RouteWait>* waits)
{
    if (env && env[0] == '@')
    {
        std::string text;
        if (FILE* f = fopen(env + 1, "rb"))
        {
            char buf[4096];
            for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;)
                text.append(buf, n);
            fclose(f);
        }
        for (auto& c : text)
            if (c == '\n' || c == '\r')
                c = ',';
        return ParseAutoPress(text.c_str(), waits);
    }
    return ParseAutoPress(env, waits);
}

static const std::vector<AutoPress>& AutoPressScript()
{
    static const std::vector<AutoPress> script = []
    {
        std::vector<RouteWait> waits;
        auto out = LoadAutoPress(getenv("SCDA_AUTOPRESS"), &waits);
        RouteReset(waits);
        return out;
    }();
    return script;
}

// SCDA_AUTOPRESS2: the same syntax for player 2's pad (connected while set). Its "wait:" entries are read
// like the first script's (list the same waits in the same order): "+<frames>" counts from that wait.
static const std::vector<AutoPress>& AutoPressScript2()
{
    static const std::vector<AutoPress> script = []
    {
        std::vector<RouteWait> waits;
        return LoadAutoPress(getenv("SCDA_AUTOPRESS2"), &waits);
    }();
    return script;
}

static bool Scripted()
{
    static const bool scripted = getenv("SCDA_AUTOPRESS") != nullptr || getenv("SCDA_AUTOPRESS2") != nullptr;
    return scripted || !AutoPressScript().empty() || !AutoPressScript2().empty();
}

void AutoPressInit()
{
    const size_t presses = AutoPressScript().size(), presses2 = AutoPressScript2().size();
    std::lock_guard lock(g_routeMutex);
    if (presses || presses2 || !g_routeWaits.empty())
        RuntimeLog("[route] %zu presses, %zu waits, player 2 %zu presses\n", presses, g_routeWaits.size(), presses2);
}

static double NowSeconds()
{
    static LARGE_INTEGER freq{};
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    return double(now.QuadPart) / double(freq.QuadPart);
}

// ---- Devices and seats (players.h) ----

struct RawKeyboard
{
    uint64_t id;
    int number; // "Keyboard 1": the order they were first seen
    uint8_t down[256];
};
struct RawMouse
{
    uint64_t id;
    int number;
    uint8_t buttons; // bit 0-4: left, right, middle, X1, X2
    int unseated;    // motion counts while it has no seat
};
struct SeatMouse { int dx, dy, wheel; };
static std::mutex g_deviceMutex; // the device lists, the seats and their mouse totals
static std::vector<RawKeyboard> g_keyboards;
static std::vector<RawMouse> g_mice;
static PlayerSeats g_seats;
static SeatMouse g_seatMouse[kPlayers];
// A mouse without a seat takes one on a click, a wheel notch or this much motion (not a bumped desk).
constexpr int kMouseJoinCounts = 300;

static bool SplitKeyboards() { return CurrentInputSettings().splitKeyboards; }
// Devices take seats only while the game reads them: not in the F1 menu, not in scripted runs.
static bool SeatsOpen() { return !InputBlocked() && !Scripted(); }
// Player 2's seat opens once the title has read the local profile (START pressed at the title screen): the
// title reads every pad there and plays as the profile of the pad that pressed START.
bool ProfileSignedIn();
static int OpenSeats() { return ProfileSignedIn() ? kPlayers : 1; }

static void LogSeat(int seat, const char* what, const std::string& name)
{
    RuntimeLog("[input] player %d: %s %s\n", seat + 1, what, name.c_str());
}

static bool BoundKey(int code)
{
    const KeyBindings keys = CurrentKeyBindings();
    for (const auto& list : keys.keys)
        for (const int k : list)
            if (k == code)
                return true;
    return false;
}

void InputRawKey(uint64_t device, int vk, bool down)
{
    if (vk <= 0 || vk > 0xFF)
        return;
    const bool split = SplitKeyboards();
    // The generic Shift/Ctrl/Alt codes follow the left/right ones, as GetAsyncKeyState reports them.
    static const struct { int generic, left, right; } kSides[] = {
        { VK_SHIFT, VK_LSHIFT, VK_RSHIFT }, { VK_CONTROL, VK_LCONTROL, VK_RCONTROL }, { VK_MENU, VK_LMENU, VK_RMENU } };
    const bool join = down && split && SeatsOpen() && BoundKey(vk);
    std::lock_guard lock(g_deviceMutex);
    auto kb = std::find_if(g_keyboards.begin(), g_keyboards.end(), [&](const RawKeyboard& k) { return k.id == device; });
    if (kb == g_keyboards.end())
    {
        if (g_keyboards.size() >= 16)
            return;
        g_keyboards.push_back({ device, int(g_keyboards.size()) + 1, {} });
        kb = g_keyboards.end() - 1;
    }
    kb->down[vk] = down;
    for (auto& side : kSides)
        if (vk == side.left || vk == side.right)
            kb->down[side.generic] = kb->down[side.left] || kb->down[side.right];
    if (!join)
        return;
    const bool had = g_seats.Find(DeviceKind::Keyboard, device) >= 0;
    const int seat = g_seats.Use(DeviceKind::Keyboard, device, NowSeconds(), true, OpenSeats());
    if (seat >= 0 && !had)
        LogSeat(seat, "keyboard", std::to_string(kb->number));
}

void InputRawMouse(uint64_t device, int dx, int dy, int wheel, uint16_t buttonFlags)
{
    const bool split = SplitKeyboards();
    if (!split)
        MouseAccumulate(dx, dy, 0); // the wheel comes with WM_MOUSEWHEEL
    const bool open = split && SeatsOpen();
    std::lock_guard lock(g_deviceMutex);
    auto m = std::find_if(g_mice.begin(), g_mice.end(), [&](const RawMouse& k) { return k.id == device; });
    if (m == g_mice.end())
    {
        if (g_mice.size() >= 16)
            return;
        g_mice.push_back({ device, int(g_mice.size()) + 1, 0, 0 });
        m = g_mice.end() - 1;
    }
    // RI_MOUSE_BUTTON_n_DOWN / _UP: bits 2n-2 and 2n-1.
    for (int b = 0; b < 5; b++)
    {
        if (buttonFlags & (1 << (2 * b)))
            m->buttons |= uint8_t(1 << b);
        if (buttonFlags & (2 << (2 * b)))
            m->buttons &= uint8_t(~(1 << b));
    }
    if (!split)
        return;
    int seat = g_seats.Find(DeviceKind::Mouse, device);
    if (seat < 0 && open)
    {
        m->unseated += abs(dx) + abs(dy);
        if ((buttonFlags & 0x155) || wheel || m->unseated >= kMouseJoinCounts)
        {
            seat = g_seats.Use(DeviceKind::Mouse, device, NowSeconds(), true, OpenSeats());
            if (seat >= 0)
                m->unseated = 0, LogSeat(seat, "mouse", std::to_string(m->number));
        }
    }
    if (seat >= 0)
        g_seatMouse[seat].dx += dx, g_seatMouse[seat].dy += dy, g_seatMouse[seat].wheel += wheel;
}

void InputRawClear()
{
    std::lock_guard lock(g_deviceMutex);
    for (auto& k : g_keyboards)
        memset(k.down, 0, sizeof(k.down));
    for (auto& m : g_mice)
        m.buttons = 0;
}

bool PadMirrors(const XINPUT_GAMEPAD& a, const XINPUT_GAMEPAD& b)
{
    auto sticks = [](const XINPUT_GAMEPAD& g)
    {
        return (StickIdle(g.sThumbLX, g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) ? 0 : 1) |
               (StickIdle(g.sThumbRX, g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) ? 0 : 2) |
               (g.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 4 : 0) | (g.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 8 : 0);
    };
    return PadActive(a) && a.wButtons == b.wButtons && sticks(a) == sticks(b);
}

// Reads the pads, frees the seats of the ones that left and seats the ones in use. Returns the pad count.
static int UpdatePadSeats(PadState pads[kMaxPads], bool split)
{
    const int count = Scripted() ? 0 : PadList(pads);
    const double now = NowSeconds();
    // An SDL pad that only repeats an XInput pad is the same controller twice (DS4Windows without its "hide"
    // option): it takes a seat once it has been in use for kMirrorSeconds without an XInput pad doing the same.
    constexpr double kMirrorSeconds = 0.06;
    static struct { uint64_t id; double since; } pending[kMaxPads];
    bool xinput = false;
    for (int i = 0; i < count; i++)
        xinput |= !pads[i].sdl;
    std::lock_guard lock(g_deviceMutex);
    for (int s = 0; s < kPlayers; s++)
        if (g_seats[s].hasPad && std::none_of(pads, pads + count, [&](const PadState& p) { return p.id == g_seats[s].pad; }))
        {
            LogSeat(s, "controller left:", std::to_string(g_seats[s].pad));
            g_seats.Remove(DeviceKind::Pad, g_seats[s].pad);
        }
    if (InputBlocked())
        return count;
    for (int i = 0; i < count; i++)
    {
        const PadState& p = pads[i];
        if (g_seats.Find(DeviceKind::Pad, p.id) >= 0)
            continue;
        auto& wait = pending[i];
        bool mirrored = false;
        for (int x = 0; p.sdl && x < count; x++)
            mirrored |= !pads[x].sdl && PadMirrors(p.g, pads[x].g);
        if (!PadActive(p.g) || mirrored)
        {
            wait = {};
            continue;
        }
        if (p.sdl && xinput)
        {
            if (wait.id != p.id || wait.since == 0)
                wait = { p.id, now };
            if (now - wait.since < kMirrorSeconds)
                continue;
        }
        const int seat = g_seats.Use(DeviceKind::Pad, p.id, now, split, OpenSeats());
        if (seat >= 0)
            LogSeat(seat, "controller", PadName(p.id));
    }
    return count;
}

bool SeatConnected(int seat)
{
    if (seat == 0)
        return true;
    if (seat < 0 || seat >= kPlayers)
        return false;
    if (seat == 1 && getenv("SCDA_AUTOPRESS2"))
        return true;
    std::lock_guard lock(g_deviceMutex);
    return !g_seats[seat].Empty();
}

std::string SeatDescription(int seat)
{
    const bool split = SplitKeyboards();
    PlayerSeats::Seat s;
    int keyboard = 0, mouse = 0;
    {
        std::lock_guard lock(g_deviceMutex);
        s = g_seats[seat];
        for (auto& k : g_keyboards)
            if (s.hasKeyboard && k.id == s.keyboard)
                keyboard = k.number;
        for (auto& m : g_mice)
            if (s.hasMouse && m.id == s.mouse)
                mouse = m.number;
    }
    std::string text;
    if (!split && seat == 0)
        text = "Keyboard and mouse";
    else if (s.hasKeyboard)
        text = "Keyboard " + std::to_string(keyboard) + (s.hasMouse ? " + mouse " + std::to_string(mouse) : " (move its mouse to add it)");
    if (s.hasPad)
        text += (text.empty() ? "" : " + ") + PadName(s.pad);
    if (text.empty())
        text = split ? "press a key or a controller button" : "press a button on a second controller";
    return text;
}

void SeatsReset()
{
    std::lock_guard lock(g_deviceMutex);
    g_seats.Reset();
    for (auto& m : g_seatMouse)
        m = {};
    RuntimeLog("[input] players reset\n");
}

void SeatsSwap()
{
    std::lock_guard lock(g_deviceMutex);
    g_seats.Swap();
    std::swap(g_seatMouse[0], g_seatMouse[1]);
    RuntimeLog("[input] players swapped\n");
}

// The keyboard and mouse of the seat being polled (split keyboards).
struct SeatKeys
{
    uint8_t down[256];
    uint8_t buttons;
};
static thread_local const SeatKeys* t_seatKeys;
static bool SeatKeyDown(int vk)
{
    switch (vk)
    {
    case VK_LBUTTON: return (t_seatKeys->buttons & 1) != 0;
    case VK_RBUTTON: return (t_seatKeys->buttons & 2) != 0;
    case VK_MBUTTON: return (t_seatKeys->buttons & 4) != 0;
    case VK_XBUTTON1: return (t_seatKeys->buttons & 8) != 0;
    case VK_XBUTTON2: return (t_seatKeys->buttons & 16) != 0;
    }
    return vk > 0 && vk <= 0xFF && t_seatKeys->down[vk];
}

// The poll state of one seat (the title polls each pad 2-4 times per frame, from more than one thread).
struct SeatPoll
{
    int wheelUpHold = 0, wheelDownHold = 0; // a wheel notch holds its pseudo key for a few polls, so the title sees a press
    bool walkOn = false, walkWasDown = false; // Walk is a toggle like the PC version's Caps Lock
    MouseWindow window; // the mouse motion of the last frame
    XINPUT_GAMEPAD last{};
    uint32_t packet = 1; // changes whenever the state does
};
static std::mutex g_pollMutex;
static SeatPoll g_poll[kPlayers];

static std::atomic<int64_t> g_firstPollQpc{ 0 };

int64_t InputTakeFirstPollQpc()
{
    return g_firstPollQpc.exchange(0);
}

// XamInputGetState(UserIndex, Flags, X_INPUT_STATE*)
SCDA_IMPORT(XamInputGetState)
{
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        int64_t none = 0;
        g_firstPollQpc.compare_exchange_strong(none, now.QuadPart);
    }
    uint32_t user = ctx.r3.u32, out = ctx.r5.u32;
    const int seat = user == 0xFF ? 0 : user < uint32_t(kPlayers) ? int(user) : -1;
    if (seat < 0 || !out)
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    std::lock_guard pollLock(g_pollMutex);
    SeatPoll& poll = g_poll[seat];
    const bool scripted = Scripted();
    const std::vector<AutoPress>& script = seat == 0 ? AutoPressScript() : AutoPressScript2();
    const InputSettings mouse = CurrentInputSettings(); // F1 Controls changes apply live
    const bool split = mouse.splitKeyboards;
    // A scripted run ignores the physical pads as well, so A/B runs stay identical.
    PadState pads[kMaxPads];
    const int padCount = UpdatePadSeats(pads, split);
    PlayerSeats::Seat mine;
    SeatKeys keys{};
    int dx = 0, dy = 0, wheel = 0;
    {
        int sharedDx = 0, sharedDy = 0, sharedWheel = 0;
        // Drained by every player-1 poll so unfocused motion never piles up. Only player 1 uses the shared motion: a
        // player-2 poll draining it would lose player 1's counts (direct aim turns by every count).
        if (seat == 0)
            MouseTake(sharedDx, sharedDy, sharedWheel);
        std::lock_guard lock(g_deviceMutex);
        mine = g_seats[seat];
        if (!split && seat == 0)
            dx = sharedDx, dy = sharedDy, wheel = sharedWheel;
        else if (split)
        {
            dx = g_seatMouse[seat].dx, dy = g_seatMouse[seat].dy, wheel = g_seatMouse[seat].wheel;
            g_seatMouse[seat] = {};
            for (auto& k : g_keyboards)
                if (mine.hasKeyboard && k.id == mine.keyboard)
                    memcpy(keys.down, k.down, sizeof(keys.down));
            for (auto& m : g_mice)
                if (mine.hasMouse && m.id == mine.mouse)
                    keys.buttons = m.buttons;
        }
    }
    if (seat != 0 && mine.Empty() && script.empty() && !(seat == 1 && getenv("SCDA_AUTOPRESS2")))
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    XINPUT_GAMEPAD g{};
    // Player 1's prompts before a pad is used: the first pad's icons.
    PadKind kind = seat == 0 && padCount ? pads[0].kind : PadKind::None;
    bool connected = false;
    for (int i = 0; i < padCount; i++)
        if (mine.hasPad && pads[i].id == mine.pad)
            g = pads[i].g, kind = pads[i].kind, connected = true;
    if (connected)
        ApplyPadRemap(CurrentPadRemap(), g); // [Controller] remapping (keybinds.h)
    const bool padActive = connected && PadActive(g);
    bool keyboardActive = false;
    uint64_t aim = 0; // raw mouse aim of this poll (MouseAimAxis)
    // A scripted run ignores the keyboard and mouse, so typing elsewhere cannot leak into it.
    const bool keyboard = !scripted && GameWindowFocused() && (split ? mine.hasKeyboard : seat == 0);
    if (seat == 0)
        g_stickFromMouse = false; // set again below when this poll's right stick is the mouse's
    t_seatKeys = &keys;
    bool (*const down)(int) = split ? SeatKeyDown : KeyDown;
    if (keyboard)
    {
        if (wheel > 0)
            poll.wheelUpHold = 3;
        else if (wheel < 0)
            poll.wheelDownHold = 3;
        bool walkDown = false;
        for (const int key : CurrentKeyBindings()[Control::Walk])
            walkDown |= key != kWheelUp && key != kWheelDown && down(key);
        if (walkDown && !poll.walkWasDown)
            poll.walkOn = !poll.walkOn;
        poll.walkWasDown = walkDown;
        XINPUT_GAMEPAD k = KeyboardGamepad(down, CurrentKeyBindings(), poll.wheelUpHold > 0, poll.wheelDownHold > 0, &poll.walkOn);
        poll.wheelUpHold -= poll.wheelUpHold > 0;
        poll.wheelDownHold -= poll.wheelDownHold > 0;
        keyboardActive = k.wButtons || k.bLeftTrigger || k.bRightTrigger || k.sThumbLX || k.sThumbLY || k.sThumbRX || k.sThumbRY ||
            (mouse.mouseLook && (dx || dy || wheel));
        g.wButtons |= k.wButtons;
        g.bLeftTrigger |= k.bLeftTrigger;
        g.bRightTrigger |= k.bRightTrigger;
        if (!connected || StickIdle(g.sThumbLX, g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE))
            g.sThumbLX = k.sThumbLX, g.sThumbLY = k.sThumbLY;
        if (!connected || StickIdle(g.sThumbRX, g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE))
        {
            int16_t rx = 0, ry = 0;
            // Direct aim: player 1's shared mouse (not split keyboards, not split screen) turns the camera itself.
            // Counts are kept only while the camera takes them (menus and cutscenes: stick path, nothing piles up).
            const bool direct = mouse.mouseLook && mouse.mouseDirect && seat == 0 && !split && !SeatConnected(1) &&
                DirectAimActive();
            if (direct && !InputBlocked())
                DirectAimAdd(dx, dy);
            // The mouse still drives the right stick with direct aim: the game reads the stick in many places besides
            // the camera's turn (Sam turns with the camera, the third-person orbit follows); only the camera modes'
            // own turn from it is cancelled (DirectAimStickFromMouse, mouse_aim.cpp).
            if (mouse.mouseLook)
            {
                int wx, wy;
                const double t = NowSeconds();
                poll.window.Add(t, dx, dy);
                poll.window.Sum(t, wx, wy);
                MouseToStick(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, rx, ry);
                float ax, ay;
                MouseToAxis(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, ax, ay);
                uint32_t lo, hi;
                memcpy(&lo, &ax, 4);
                memcpy(&hi, &ay, 4);
                aim = (wx || wy) ? (uint64_t(hi) << 32 | lo) : 0;
            }
            if (seat == 0)
                g_stickFromMouse = direct && (rx || ry);
            g.sThumbRX = rx ? rx : k.sThumbRX;
            g.sThumbRY = ry ? ry : k.sThumbRY;
        }
    }
    if (seat == 0)
        PromptNoteInput(kind, padActive, keyboardActive); // the prompts are player 1's
    if (InputBlocked())
        g = XINPUT_GAMEPAD{};
    else
    {
        bool wait = g_waitRelease[seat];
        FilterMenuShortcut(g, keyboard && down(VK_ESCAPE), wait);
        g_waitRelease[seat] = wait;
    }
    // SCDA_AUTOPRESS_WALL=1: the script clock counts 30 fps frames of wall time since the first poll,
    // not presented frames (A/B runs at different frame rates reach the same scene; the game is delta-time).
    static const bool wallClock = getenv("SCDA_AUTOPRESS_WALL") != nullptr;
    static const ULONGLONG firstPoll = GetTickCount64();
    AutoPressApply(script, wallClock ? uint32_t((GetTickCount64() - firstPoll) * 3 / 100) : uint32_t(Frames().FramesEnded()), g);
    // SCDA_FAKE_MOUSE=<counts/s x>,<counts/s y>,<first frame>,<last frame>: a mouse moving at a constant speed
    // (test aid for scripted runs, which ignore the real mouse). Goes through the normal mouse-look path.
    static const char* fake = getenv("SCDA_FAKE_MOUSE");
    if (fake && seat == 0)
    {
        static float vx, vy, carryX, carryY;
        static unsigned first, last;
        static const bool parsed = sscanf(fake, "%f,%f,%u,%u", &vx, &vy, &first, &last) == 4;
        static double prev = NowSeconds();
        const double now = NowSeconds();
        const float dt = float(now - prev);
        prev = now;
        const uint64_t frame = Frames().FramesEnded();
        if (parsed && frame >= first && frame <= last)
        {
            carryX += vx * dt, carryY += vy * dt;
            dx = int(carryX), dy = int(carryY);
            carryX -= float(dx), carryY -= float(dy);
            int16_t rx = 0, ry = 0;
            int wx, wy;
            if (mouse.mouseDirect && DirectAimActive())
                DirectAimAdd(dx, dy); // the camera takes them; the stick below still moves (see the keyboard path)
            poll.window.Add(now, dx, dy);
            poll.window.Sum(now, wx, wy);
            MouseToStick(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, rx, ry);
            g.sThumbRX = rx, g.sThumbRY = ry;
            g_stickFromMouse = mouse.mouseDirect && DirectAimActive() && (rx || ry);
            float ax, ay;
            MouseToAxis(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, ax, ay);
            uint32_t lo, hi;
            memcpy(&lo, &ax, 4);
            memcpy(&hi, &ay, 4);
            aim = (wx || wy) ? (uint64_t(hi) << 32 | lo) : 0;
            if (dx || dy)
                PromptNoteInput(kind, false, true); // counts as mouse use (prompts, linear mouse aim)
        }
    }
    if (seat == 0)
        g_mouseAim.store(InputBlocked() ? 0 : aim);
    // SCDA_TRACE_INPUT=1: every poll (frame, host thread, mouse delta, foreground, sticks/buttons).
    static const bool trace = getenv("SCDA_TRACE_INPUT") != nullptr;
    if (trace)
        RuntimeLog("[input] frame %llu tid %lu user %u dx %d dy %d wheel %d fg %d btn %04x rx %d ry %d lx %d ly %d\n",
            (unsigned long long)Frames().FramesEnded(), GetCurrentThreadId(), user, dx, dy, wheel, int(GameWindowFocused()),
            g.wButtons, g.sThumbRX, g.sThumbRY, g.sThumbLX, g.sThumbLY);
    // The packet number changes whenever the state does.
    if (memcmp(&g, &poll.last, sizeof(g)))
    {
        poll.last = g;
        poll.packet++;
    }
    StoreInputState(out, poll.packet, g);
    ctx.r3.u64 = kErrorSuccess;
}

// XamInputGetCapabilities(UserIndex, Flags, X_INPUT_CAPABILITIES*): a standard gamepad.
SCDA_IMPORT(XamInputGetCapabilities)
{
    uint32_t user = ctx.r3.u32, out = ctx.r5.u32;
    if (!SeatConnected(user == 0xFF ? 0 : user < uint32_t(kPlayers) ? int(user) : -1) || !out)
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    // Type @0, SubType @1, Flags @2, Gamepad @4 (12 bytes), Vibration @16: every control present.
    memset(g_base + out, 0xFF, 20);
    g_base[out + 0] = 1; // XINPUT_DEVTYPE_GAMEPAD
    g_base[out + 1] = 1; // XINPUT_DEVSUBTYPE_GAMEPAD
    GuestStore16(out + 2, 0);
    ctx.r3.u64 = kErrorSuccess;
}

// XamInputSetState(UserIndex, Flags, X_INPUT_VIBRATION*)
SCDA_IMPORT(XamInputSetState)
{
    uint32_t user = ctx.r3.u32, in = ctx.r5.u32;
    const int seat = user == 0xFF ? 0 : user < uint32_t(kPlayers) ? int(user) : -1;
    if (!SeatConnected(seat) || !in)
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    const uint16_t low = GuestLoad16(in), high = GuestLoad16(in + 2);
    static bool logged;
    if ((low || high) && !logged)
    {
        logged = true;
        RuntimeLog("[input] first vibration %u/%u (player %d)\n", low, high, seat + 1);
    }
    PlayerSeats::Seat s;
    {
        std::lock_guard lock(g_deviceMutex);
        s = g_seats[seat];
    }
    if (s.hasPad)
        PadSetVibration(s.pad, low, high);
    ctx.r3.u64 = kErrorSuccess;
}

// Player 2's profile: a second local profile ("Player 2") that signs in when the title asks for a sign-in
// (XamShowSigninUI: the split-screen lobby, after player 2 pressed the join button) while player 2 has a
// device. It stays signed in. SCDA_P2_SIGNED_IN=1: signed in from the start (tests).
static std::atomic<bool> g_player2SignedIn{ getenv("SCDA_P2_SIGNED_IN") != nullptr };
constexpr char kPlayer2Name[] = "Player 2";

bool UserSignedIn(uint32_t user) { return user == 0 || (user == 1 && g_player2SignedIn); }
uint32_t SignedInMask() { return g_player2SignedIn ? 3 : 1; }
bool SignInPlayer2()
{
    if (g_player2SignedIn || !SeatConnected(1))
        return false;
    g_player2SignedIn = true;
    RuntimeLog("[input] player 2 signed in (local profile \"%s\")\n", kPlayer2Name);
    return true;
}
static std::string UserName(uint32_t user) { return user == 0 ? ProfileNameSetting() : kPlayer2Name; }

// XamUserGetSigninState(UserIndex): 1 = signed in locally.
SCDA_IMPORT(XamUserGetSigninState)
{
    ctx.r3.u64 = UserSignedIn(ctx.r3.u32) ? 1 : 0;
}

// XamUserGetXUID(UserIndex, TypeMask, u64* Xuid)
SCDA_IMPORT(XamUserGetXUID)
{
    if (!UserSignedIn(ctx.r3.u32))
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (ctx.r5.u32)
        GuestStore64(ctx.r5.u32, kLocalXuid + ctx.r3.u32);
    ctx.r3.u64 = kErrorSuccess;
}

// XamUserGetName(UserIndex, char* Buffer, BufferSize): the [Profile] Name setting; player 2 is "Player 2".
SCDA_IMPORT(XamUserGetName)
{
    const uint32_t user = ctx.r3.u32, buffer = ctx.r4.u32, size = ctx.r5.u32;
    if (!UserSignedIn(user))
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (buffer && size)
    {
        const std::string name = UserName(user);
        const uint32_t n = std::min<uint32_t>(size - 1, uint32_t(name.size()));
        memcpy(GuestPtr(buffer), name.data(), n);
        static_cast<char*>(GuestPtr(buffer))[n] = 0;
    }
    ctx.r3.u64 = kErrorSuccess;
}

// XamUserGetSigninInfo(UserIndex, Flags, XUSER_SIGNIN_INFO*): XUID u64, flags, state (1 = signed in
// locally), guest number, sponsor index, name char[16]; 0x28 bytes.
SCDA_IMPORT(XamUserGetSigninInfo)
{
    const uint32_t user = ctx.r3.u32, info = ctx.r5.u32;
    if (!UserSignedIn(user))
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (info)
    {
        memset(GuestPtr(info), 0, 0x28);
        GuestStore64(info, kLocalXuid + user);
        GuestStore32(info + 12, 1);
        const std::string name = UserName(user);
        memcpy(static_cast<char*>(GuestPtr(info)) + 24, name.data(), std::min<size_t>(15, name.size()));
    }
    ctx.r3.u64 = kErrorSuccess;
}
