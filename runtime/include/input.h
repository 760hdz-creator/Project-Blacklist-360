// Controller input for XamInput*: guest pads 0 and 1 are the two player seats (players.h), each a host pad (pad.h)
// and/or a keyboard and mouse while the game window has focus, plus SCDA_AUTOPRESS / SCDA_AUTOPRESS2 scripted
// presses (unattended menu testing).
#pragma once
#include <windows.h>
#include <xinput.h>
#include <cstdint>
#include <string>
#include <vector>
#include <keybinds.h>

// Writes a guest X_INPUT_STATE (packet number + XINPUT_GAMEPAD, big-endian) at addr.
void StoreInputState(uint32_t addr, uint32_t packet, const XINPUT_GAMEPAD& g);

// Keyboard/mouse -> gamepad through the [Keyboard] bindings (keybinds.h): bound keys press their pad
// control, Move*/Look* keys deflect the sticks fully (Walk held: the left stick at ~40 %). wheelUp/wheelDown =
// a wheel notch is being held this poll.
// walkOn: the Walk toggle's state (null: Walk works while held).
XINPUT_GAMEPAD KeyboardGamepad(bool (*down)(int vk), const KeyBindings& keys, bool wheelUp = false, bool wheelDown = false,
                               const bool* walkOn = nullptr);

// Mouse look. The window thread adds raw motion and wheel notches; each XamInputGetState poll
// takes them (MouseTake zeroes the totals); MouseWindow keeps the last 1/30 s and that sum becomes the right stick: full
// deflection at 50 / sensitivity counts, +dy (down) pulls the stick down unless inverted.
void MouseAccumulate(int dx, int dy, int wheel);
void MouseTake(int& dx, int& dy, int& wheel);
void MouseToStick(int dx, int dy, float sensitivity, bool invertY, int16_t& rx, int16_t& ry);
// Raw mouse aim: the same mapping without the stick's +-1 clamp (value 1 = full stick). Not used by the game path:
// values above 1 change nothing (the camera caps its turn speed, mouse_aim.cpp). MouseAimAxis: the last poll's
// values; false when the mouse is idle.
void MouseToAxis(int dx, int dy, float sensitivity, bool invertY, float& x, float& y);
bool MouseAimAxis(float& x, float& y);
// Direct mouse aim ([Input] MouseDirect, mouse_aim.cpp): player 1's mouse motion turns the camera mode's own
// rotation (no stick emulation, no turn speed cap). Each poll adds its counts (DirectAimAdd); the camera update takes
// them once per camera tick (DirectAimTake) and marks the frame it used them (DirectAimMark). While marked within the
// last few frames (DirectAimActive), the mouse still drives the right stick for the rest of the game, but the camera
// modes' own turn from it is cancelled (DirectAimStickFromMouse).
void DirectAimAdd(int dx, int dy);
void DirectAimTake(int& dx, int& dy);
void DirectAimMark(uint64_t frame);
bool DirectAimActive();
// Player 1's right stick of the last poll was the mouse's (direct aim on): the camera modes ignore it for their turn.
bool DirectAimStickFromMouse();
// Rotator units (65536 per turn) per mouse count at sensitivity 1 and 800 DPI: 0.032 deg, the stick path's slow
// speed (50 counts per 1/30 s = full stick = ~1.6 deg per 30 fps frame). 360 deg = 11250 counts (~36 cm at 800 DPI).
constexpr float kDirectAimUnitsPerCount = 0.032f * 65536.0f / 360.0f;
// Rotator change for a mouse delta: yaw right for +dx, pitch up for -dy (mouse up) unless inverted.
void DirectAimDelta(int dx, int dy, float sensitivity, bool invertY, int& yaw, int& pitch, float& carryYaw, float& carryPitch);
// SCDA_TRACE_LATENCY: QueryPerformanceCounter time of the first input poll since the last VdSwap (0 = none),
// cleared by the call. VdSwap stores it in the swap packet; the renderer logs poll -> Present per frame.
int64_t InputTakeFirstPollQpc();
// The title polls 2-4 times per frame, so a per-poll delta flickers between full and zero. MouseWindow keeps
// the motion of the last kWindow seconds (one 30 fps frame); its sum is what MouseToStick maps, so every poll in
// a frame sees the same deflection and it fades out a frame after the mouse stops.
class MouseWindow
{
public:
    static constexpr double kWindow = 1.0 / 30.0;
    void Add(double t, int dx, int dy);
    void Sum(double t, int& dx, int& dy);
private:
    struct Sample { double t; int dx, dy; };
    Sample samples_[256]{};
    unsigned head_ = 0, count_ = 0;
};

// Raw Input events of the game window (window thread). device: the keyboard's or mouse's handle (0: injected
// input). vk: the virtual key, left/right for Shift, Ctrl and Alt. Split keyboards ([Input] SplitKeyboards):
// each device feeds the player it is seated with; else the mouse motion is player 1's (MouseAccumulate).
void InputRawKey(uint64_t device, int vk, bool down);
// buttonFlags: RAWMOUSE usButtonFlags (RI_MOUSE_BUTTON_n_DOWN / _UP); wheel in notches.
void InputRawMouse(uint64_t device, int dx, int dy, int wheel, uint16_t buttonFlags);
void InputRawClear(); // the window lost focus: every key and mouse button is up
// Guest pad `seat` has a device (player 1 always; player 2 once a device joined).
bool SeatConnected(int seat);
// Profiles: user 0 is the local profile; user 1 ("Player 2") signs in when the title shows the sign-in UI while
// player 2 has a device. SignedInMask: bit per signed-in user (XN_SYS_SIGNINCHANGED's parameter).
bool UserSignedIn(uint32_t user);
uint32_t SignedInMask();
bool SignInPlayer2(); // true when it signed in now
// F1 > Controls > Split screen: what plays the seat ("Keyboard 1 + mouse 2", "PS4 Controller", or how to join),
// forget every device's seat, trade players 1 and 2.
std::string SeatDescription(int seat);
void SeatsReset();
void SeatsSwap();
// b repeats a (same buttons, same sticks and triggers in use) while a is in use: one controller seen twice.
bool PadMirrors(const XINPUT_GAMEPAD& a, const XINPUT_GAMEPAD& b);

// The F1 menu is open: the title sees an idle pad (no pad, keyboard or mouse input reaches it).
void SetInputBlocked(bool blocked);
bool InputBlocked();
// Menu shortcut hygiene: L3+R3 held together never reaches the title (it toggles the menu), and
// after the menu closes (waitRelease) the title sees an idle pad until every button and Esc are released
// (the Start, Back, L3+R3 or Esc that closed it must not reach the game).
void FilterMenuShortcut(XINPUT_GAMEPAD& g, bool escapeDown, bool& waitRelease);

// A pad stick at rest inside the XInput deadzone (pads never rest at exactly 0): keyboard and mouse
// may drive that stick instead.
bool StickIdle(int16_t x, int16_t y, int deadzone);

struct AutoPress
{
    uint32_t frame;   // guest frame number (as SCDA_DUMP_FRAME counts)
    uint16_t buttons; // XINPUT_GAMEPAD_* bits
    uint32_t frames;  // frames held
    int axis;         // -1 none; 0-3 LX LY RX RY; 4-5 LT RT
    float value;      // axis value: sticks [-1, 1], triggers [0, 1]
    int anchor = -1;  // -1: frame is absolute; else frame counts from when route wait <anchor> fired
};
// Route waits (event-driven routes): "wait:log:<text>" fires on the first runtime log line containing <text>
// (case-sensitive, e.g. "wait:log:S_KOB_Global_00_strm.umd", "wait:log:[content] close SC6");
// "wait:draws:<n>" fires on the first presented frame with at least <n> draws. Waits fire in order: each is
// armed once the one before it has fired. Entries "+<frames>:<name>..." after a wait count from the frame
// that wait fired (same syntax as "<frame>:..."); they never fire if their wait does not.
struct RouteWait
{
    bool draws;       // true: draw-count threshold; false: log substring
    std::string text; // log substring
    uint32_t minDraws;
};
std::vector<AutoPress> ParseAutoPress(const char* text, std::vector<RouteWait>* waits);
// Route state (one route per process): set the waits, feed events, read when a wait fired (-1: not yet).
void RouteReset(const std::vector<RouteWait>& waits);
bool RouteActive();
void RouteFeedLog(const char* line, uint64_t frame);
void RouteFeedDraws(uint32_t drawn, uint64_t frame);
int64_t RouteFiredFrame(int anchor);
// Parses SCDA_AUTOPRESS now (call at startup, after the log is open).
void AutoPressInit();
// "<frame>:<name>[=<value>][:<frames>],..." with buttons A B X Y START BACK UP DOWN LEFT RIGHT LB RB,
// sticks LX LY RX RY (value required, [-1, 1]) and triggers LT RT ([0, 1]). Each entry is held for
// <frames> frames (default kAutoPressFrames). Bad entries are skipped.
constexpr uint32_t kAutoPressFrames = 4;
std::vector<AutoPress> ParseAutoPress(const char* text);
// Applies the script at a frame: buttons are ORed in, held axes replace the pad's.
void AutoPressApply(const std::vector<AutoPress>& script, uint32_t frame, XINPUT_GAMEPAD& g);
// Buttons the script holds at a frame.
uint16_t AutoPressButtons(const std::vector<AutoPress>& script, uint32_t frame);
