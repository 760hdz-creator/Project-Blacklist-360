// XamInput* and the local profile. Semantics follow Xenia (BSD): one offline profile, signed in
// locally, in user slot 0; its controller is pad 0 (pad.h: XInput, else SDL3) merged with the keyboard (while the game
// window has focus) and SCDA_AUTOPRESS.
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

static std::atomic<bool> g_inputBlocked, g_waitRelease;
void SetInputBlocked(bool blocked)
{
    if (!blocked && g_inputBlocked)
        g_waitRelease = true; // the closing L3+R3 / Esc is still held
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
static const std::vector<AutoPress>& AutoPressScript()
{
    static const std::vector<AutoPress> script = []
    {
        const char* env = getenv("SCDA_AUTOPRESS");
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
            std::vector<RouteWait> waits;
            auto out = ParseAutoPress(text.c_str(), &waits);
            RouteReset(waits);
            return out;
        }
        std::vector<RouteWait> waits;
        auto out = ParseAutoPress(env, &waits);
        RouteReset(waits);
        return out;
    }();
    return script;
}

void AutoPressInit()
{
    const size_t presses = AutoPressScript().size();
    std::lock_guard lock(g_routeMutex);
    if (presses || !g_routeWaits.empty())
        RuntimeLog("[route] %zu presses, %zu waits\n", presses, g_routeWaits.size());
}

// The mouse motion of the last frame (MouseWindow), shared by every poll thread.
static void MouseWindowed(int dx, int dy, int& wx, int& wy)
{
    static std::mutex m;
    static MouseWindow window;
    static LARGE_INTEGER freq{};
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    std::lock_guard lock(m);
    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    const double t = double(now.QuadPart) / double(freq.QuadPart);
    window.Add(t, dx, dy);
    window.Sum(t, wx, wy);
}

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
    if ((user != 0 && user != 0xFF) || !out)
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    const std::vector<AutoPress>& script = AutoPressScript();
    const InputSettings mouse = CurrentInputSettings(); // F1 Controls changes apply live
    XINPUT_GAMEPAD g{};
    PadKind kind = PadKind::None;
    // A scripted run ignores the physical pad as well, so A/B runs stay identical.
    bool connected = script.empty() && PadGetState(g, &kind);
    if (connected)
        ApplyPadRemap(CurrentPadRemap(), g); // [Controller] remapping (keybinds.h)
    const bool padActive = connected && (g.wButtons || g.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ||
        g.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD || !StickIdle(g.sThumbLX, g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) ||
        !StickIdle(g.sThumbRX, g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE));
    bool keyboardActive = false;
    uint64_t aim = 0; // raw mouse aim of this poll (MouseAimAxis)
    int dx, dy, wheel;
    MouseTake(dx, dy, wheel); // drained every poll so unfocused motion never piles up
    // A scripted run ignores the keyboard and mouse, so typing elsewhere cannot leak into it.
    if (script.empty() && GameWindowFocused())
    {
        // A wheel notch holds its pseudo key for a few polls, so the title sees a press.
        static int wheelUpHold = 0, wheelDownHold = 0;
        if (wheel > 0)
            wheelUpHold = 3;
        else if (wheel < 0)
            wheelDownHold = 3;
        // Walk is a toggle like the PC version's Caps Lock: each press switches walking on or off.
        static bool walkOn = false, walkWasDown = false;
        bool walkDown = false;
        for (const int key : CurrentKeyBindings()[Control::Walk])
            walkDown |= key != kWheelUp && key != kWheelDown && KeyDown(key);
        if (walkDown && !walkWasDown)
            walkOn = !walkOn;
        walkWasDown = walkDown;
        XINPUT_GAMEPAD k = KeyboardGamepad(KeyDown, CurrentKeyBindings(), wheelUpHold > 0, wheelDownHold > 0, &walkOn);
        wheelUpHold -= wheelUpHold > 0;
        wheelDownHold -= wheelDownHold > 0;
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
            if (mouse.mouseLook)
            {
                int wx, wy;
                MouseWindowed(dx, dy, wx, wy);
                MouseToStick(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, rx, ry);
                float ax, ay;
                MouseToAxis(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, ax, ay);
                uint32_t lo, hi;
                memcpy(&lo, &ax, 4);
                memcpy(&hi, &ay, 4);
                aim = (wx || wy) ? (uint64_t(hi) << 32 | lo) : 0;
            }
            g.sThumbRX = rx ? rx : k.sThumbRX;
            g.sThumbRY = ry ? ry : k.sThumbRY;
        }
    }
    PromptNoteInput(kind, padActive, keyboardActive);
    if (InputBlocked())
        g = XINPUT_GAMEPAD{};
    else
    {
        bool wait = g_waitRelease;
        FilterMenuShortcut(g, script.empty() && GameWindowFocused() && KeyDown(VK_ESCAPE), wait);
        g_waitRelease = wait;
    }
    // SCDA_AUTOPRESS_WALL=1: the script clock counts 30 fps frames of wall time since the first poll,
    // not presented frames (A/B runs at different frame rates reach the same scene; the game is delta-time).
    static const bool wallClock = getenv("SCDA_AUTOPRESS_WALL") != nullptr;
    static const ULONGLONG firstPoll = GetTickCount64();
    AutoPressApply(script, wallClock ? uint32_t((GetTickCount64() - firstPoll) * 3 / 100) : uint32_t(Frames().FramesEnded()), g);
    // SCDA_FAKE_MOUSE=<counts/s x>,<counts/s y>,<first frame>,<last frame>: a mouse moving at a constant speed
    // (test aid for scripted runs, which ignore the real mouse). Goes through the normal mouse-look path.
    static const char* fake = getenv("SCDA_FAKE_MOUSE");
    if (fake)
    {
        static float vx, vy, carryX, carryY;
        static unsigned first, last;
        static const bool parsed = sscanf(fake, "%f,%f,%u,%u", &vx, &vy, &first, &last) == 4;
        static LARGE_INTEGER freq, prev;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (!freq.QuadPart)
            QueryPerformanceFrequency(&freq), prev = now;
        const float dt = float(now.QuadPart - prev.QuadPart) / float(freq.QuadPart);
        prev = now;
        const uint64_t frame = Frames().FramesEnded();
        if (parsed && frame >= first && frame <= last)
        {
            carryX += vx * dt, carryY += vy * dt;
            dx = int(carryX), dy = int(carryY);
            carryX -= float(dx), carryY -= float(dy);
            int16_t rx = 0, ry = 0;
            int wx, wy;
            MouseWindowed(dx, dy, wx, wy);
            MouseToStick(wx, wy, mouse.EffectiveSensitivity(), mouse.mouseInvertY, rx, ry);
            g.sThumbRX = rx, g.sThumbRY = ry;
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
    g_mouseAim.store(InputBlocked() ? 0 : aim);
    // SCDA_TRACE_INPUT=1: every poll (frame, host thread, mouse delta, foreground, sticks/buttons).
    static const bool trace = getenv("SCDA_TRACE_INPUT") != nullptr;
    if (trace)
        RuntimeLog("[input] frame %llu tid %lu dx %d dy %d wheel %d fg %d btn %04x rx %d ry %d lx %d ly %d\n",
            (unsigned long long)Frames().FramesEnded(), GetCurrentThreadId(), dx, dy, wheel, int(GameWindowFocused()),
            g.wButtons, g.sThumbRX, g.sThumbRY, g.sThumbLX, g.sThumbLY);
    // The packet number changes whenever the state does.
    static std::mutex m;
    static XINPUT_GAMEPAD last{};
    static uint32_t packet = 1;
    {
        std::lock_guard lock(m);
        if (memcmp(&g, &last, sizeof(g)))
        {
            last = g;
            packet++;
        }
        StoreInputState(out, packet, g);
    }
    ctx.r3.u64 = kErrorSuccess;
}

// XamInputGetCapabilities(UserIndex, Flags, X_INPUT_CAPABILITIES*): a standard gamepad.
SCDA_IMPORT(XamInputGetCapabilities)
{
    uint32_t user = ctx.r3.u32, out = ctx.r5.u32;
    if ((user != 0 && user != 0xFF) || !out)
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
    if ((user != 0 && user != 0xFF) || !in)
    {
        ctx.r3.u64 = kErrorDeviceNotConnected;
        return;
    }
    const uint16_t low = GuestLoad16(in), high = GuestLoad16(in + 2);
    static bool logged;
    if ((low || high) && !logged)
    {
        logged = true;
        RuntimeLog("[input] first vibration %u/%u\n", low, high);
    }
    PadSetVibration(low, high);
    ctx.r3.u64 = kErrorSuccess;
}

// XamUserGetSigninState(UserIndex): 1 = signed in locally.
SCDA_IMPORT(XamUserGetSigninState)
{
    ctx.r3.u64 = ctx.r3.u32 == 0 ? 1 : 0;
}

// XamUserGetXUID(UserIndex, TypeMask, u64* Xuid)
SCDA_IMPORT(XamUserGetXUID)
{
    if (ctx.r3.u32 != 0)
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (ctx.r5.u32)
        GuestStore64(ctx.r5.u32, kLocalXuid);
    ctx.r3.u64 = kErrorSuccess;
}

// XamUserGetName(UserIndex, char* Buffer, BufferSize): the [Profile] Name setting.
SCDA_IMPORT(XamUserGetName)
{
    const uint32_t user = ctx.r3.u32, buffer = ctx.r4.u32, size = ctx.r5.u32;
    if (user != 0)
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (buffer && size)
    {
        const std::string name = ProfileNameSetting();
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
    if (user != 0)
    {
        ctx.r3.u64 = kErrorNoSuchUser;
        return;
    }
    if (info)
    {
        memset(GuestPtr(info), 0, 0x28);
        GuestStore64(info, kLocalXuid);
        GuestStore32(info + 12, 1);
        const std::string name = ProfileNameSetting();
        memcpy(static_cast<char*>(GuestPtr(info)) + 24, name.data(), std::min<size_t>(15, name.size()));
    }
    ctx.r3.u64 = kErrorSuccess;
}
