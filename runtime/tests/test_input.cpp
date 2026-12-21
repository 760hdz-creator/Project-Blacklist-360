#include "check.h"
#include "guest_memory.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <input.h>
#include <pad.h>
#include <players.h>
#ifdef SCDA_HAVE_SDL3
#include <SDL3/SDL_gamepad.h>
#endif
#include <runtime.h>

extern std::string g_profileDir;
// Defined in xam.cpp; Blacklist's XEX does not import it, so the generated headers do not declare it.
PPC_EXTERN_FUNC(__imp__XamUserWriteProfileSettings);

static void FreshProfileDir()
{
    auto dir = std::filesystem::temp_directory_path() / "scda profile (test)";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    g_profileDir = dir.string();
}

// Guest X_INPUT_STATE: packet @0, buttons @4, triggers @6/@7, thumbs @8-@15, all big-endian.
TEST(input_state_layout_is_big_endian)
{
    TestGuestBase();
    XINPUT_GAMEPAD g{};
    g.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_DOWN;
    g.bLeftTrigger = 0x40;
    g.bRightTrigger = 0xFF;
    g.sThumbLX = -32768;
    g.sThumbRY = 1234;
    StoreInputState(0x40700000, 7, g);
    CHECK_EQ(GuestLoad32(0x40700000), 7u);
    CHECK_EQ(GuestLoad16(0x40700004), uint16_t(0x1002));
    CHECK_EQ(g_base[0x40700006], 0x40);
    CHECK_EQ(g_base[0x40700007], 0xFF);
    CHECK_EQ(GuestLoad16(0x40700008), uint16_t(0x8000));
    CHECK_EQ(GuestLoad16(0x4070000E), uint16_t(1234));
}

TEST(keyboard_maps_to_gamepad)
{
    static int held[4];
    held[0] = VK_RETURN; held[1] = VK_UP; held[2] = 'D'; held[3] = 0;
    auto down = [](int vk) { for (int k : held) if (k && k == vk) return true; return false; };
    KeyBindings keys{};
    keys[Control::A] = { VK_RETURN };
    keys[Control::DpadUp] = { VK_UP };
    keys[Control::MoveRight] = { 'D' };
    XINPUT_GAMEPAD g = KeyboardGamepad(down, keys);
    CHECK_EQ(g.wButtons, uint16_t(XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_UP));
    CHECK_EQ(g.sThumbLX, int16_t(32767));
    CHECK_EQ(g.sThumbLY, int16_t(0));
}

// Every poll inside one frame sees the same motion; it is gone a frame after the mouse stops.
TEST(mouse_window_holds_one_frame)
{
    MouseWindow w;
    int dx, dy;
    w.Add(1.000, 10, 0);
    w.Sum(1.000, dx, dy);
    CHECK_EQ(dx, 10);
    w.Sum(1.010, dx, dy); // a second poll in the same frame, no new motion
    CHECK_EQ(dx, 10);
    w.Add(1.020, 5, -2);
    w.Sum(1.020, dx, dy);
    CHECK_EQ(dx, 15);
    CHECK_EQ(dy, -2);
    w.Sum(1.040, dx, dy); // the first sample is older than a frame
    CHECK_EQ(dx, 5);
    w.Sum(1.100, dx, dy);
    CHECK_EQ(dx, 0);
    CHECK_EQ(dy, 0);
}

// Raw mouse motion -> right stick: 50 px = full deflection at sensitivity 1, screen-down = stick down.
TEST(mouse_motion_maps_to_right_stick)
{
    int16_t rx, ry;
    MouseToStick(25, 0, 1.0f, false, rx, ry);
    CHECK_EQ(rx, int16_t(16383));
    CHECK_EQ(ry, int16_t(0));
    MouseToStick(-500, 10, 1.0f, false, rx, ry);
    CHECK_EQ(rx, int16_t(-32767));
    CHECK(ry < 0);
    MouseToStick(0, 10, 1.0f, true, rx, ry);
    CHECK(ry > 0);
    MouseToStick(10, 0, 2.0f, false, rx, ry);
    CHECK_EQ(rx, int16_t(13106));
    MouseAccumulate(3, -4, 1);
    MouseAccumulate(2, 0, 0);
    int dx, dy, wheel;
    MouseTake(dx, dy, wheel);
    CHECK(dx == 5 && dy == -4 && wheel == 1);
    MouseTake(dx, dy, wheel);
    CHECK(dx == 0 && dy == 0 && wheel == 0);
}

TEST(direct_aim_is_linear_and_keeps_fractions)
{
    // One count = kDirectAimUnitsPerCount (~5.83 units) at sensitivity 1: 4x the counts turn 4x as far (no cap).
    float cy = 0, cp = 0;
    int yaw, pitch;
    DirectAimDelta(100, 0, 1.0f, false, yaw, pitch, cy, cp);
    CHECK(yaw == int(100 * kDirectAimUnitsPerCount) && pitch == 0);
    cy = cp = 0;
    int yaw4;
    DirectAimDelta(400, 0, 1.0f, false, yaw4, pitch, cy, cp);
    CHECK(std::abs(yaw4 - 4 * yaw) <= 4);
    // Mouse up (-dy) pitches up; inverted, down.
    cy = cp = 0;
    DirectAimDelta(0, -10, 1.0f, false, yaw, pitch, cy, cp);
    CHECK(pitch > 0);
    cy = cp = 0;
    DirectAimDelta(0, -10, 1.0f, true, yaw, pitch, cy, cp);
    CHECK(pitch < 0);
    // Slow motion: 0.1 sensitivity, one count per tick still adds up through the carry.
    cy = cp = 0;
    int total = 0;
    for (int i = 0; i < 100; i++)
        DirectAimDelta(1, 0, 0.1f, false, yaw, pitch, cy, cp), total += yaw;
    CHECK(std::abs(total - int(100 * 0.1f * kDirectAimUnitsPerCount)) <= 1);
}

// A connected pad's resting drift must not lock out the keyboard and mouse.
TEST(stick_drift_inside_deadzone_is_idle)
{
    CHECK(StickIdle(0, 0, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE));
    CHECK(StickIdle(1522, -1448, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE));
    CHECK(StickIdle(-32768, 0, 0) == false);
    CHECK(StickIdle(7132, -5398, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) == false);
    CHECK(StickIdle(-32768, -32768, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) == false);
}

// SCDA_AUTOPRESS="<frame>:<button>,...": each button held for kAutoPressFrames frames.
TEST(autopress_script_parses_and_presses)
{
    auto script = ParseAutoPress("500:A, 650:down,700:START,bad,800:nope");
    CHECK_EQ(script.size(), size_t(3));
    CHECK_EQ(script[1].frame, 650u);
    CHECK_EQ(script[1].buttons, uint16_t(XINPUT_GAMEPAD_DPAD_DOWN));
    CHECK_EQ(AutoPressButtons(script, 499), uint16_t(0));
    CHECK_EQ(AutoPressButtons(script, 500 + kAutoPressFrames - 1), uint16_t(XINPUT_GAMEPAD_A));
    CHECK_EQ(AutoPressButtons(script, 500 + kAutoPressFrames), uint16_t(0));
    CHECK_EQ(AutoPressButtons(script, 700), uint16_t(XINPUT_GAMEPAD_START));
}

// "<frame>:<name>[=<value>][:<frames>]": sticks LX LY RX RY in [-1, 1], triggers LT RT in [0, 1],
// any entry held for <frames> frames.
TEST(autopress_script_holds_sticks_and_triggers)
{
    auto script = ParseAutoPress("100:LY=1:60,100:rx=-0.5:30,120:RT=1:10,200:A:20,300:LX,300:LX=2");
    CHECK_EQ(script.size(), size_t(4));
    XINPUT_GAMEPAD g{};
    AutoPressApply(script, 99, g);
    CHECK_EQ(g.sThumbLY, int16_t(0));
    AutoPressApply(script, 125, g);
    CHECK_EQ(g.sThumbLY, int16_t(32767));
    CHECK_EQ(g.sThumbRX, int16_t(-16384));
    CHECK_EQ(g.bRightTrigger, uint8_t(255));
    g = {};
    AutoPressApply(script, 159, g);
    CHECK_EQ(g.sThumbLY, int16_t(32767));
    CHECK_EQ(g.sThumbRX, int16_t(0));
    CHECK_EQ(g.bRightTrigger, uint8_t(0));
    g = {};
    AutoPressApply(script, 160, g);
    CHECK_EQ(g.sThumbLY, int16_t(0));
    CHECK_EQ(AutoPressButtons(script, 219), uint16_t(XINPUT_GAMEPAD_A));
    CHECK_EQ(AutoPressButtons(script, 220), uint16_t(0));
}

// Route waits: "wait:log:<text>" / "wait:draws:<n>" fire in order; "+<frames>:<name>" counts from its wait.
TEST(autopress_route_waits_anchor_presses)
{
    std::vector<RouteWait> waits;
    auto script = ParseAutoPress("850:A, wait:log:S_KOB_Global_00_strm.umd,+100:B,+200:LY=1:30,wait:draws:1500,+5:START,"
                                 "+1:nope", &waits);
    CHECK_EQ(waits.size(), size_t(2));
    CHECK(!waits[0].draws);
    CHECK(waits[0].text == "S_KOB_Global_00_strm.umd");
    CHECK(waits[1].draws);
    CHECK_EQ(waits[1].minDraws, 1500u);
    CHECK_EQ(script.size(), size_t(4));
    CHECK_EQ(script[1].anchor, 0);
    CHECK_EQ(script[3].anchor, 1);
    RouteReset(waits);
    CHECK(RouteActive());
    CHECK_EQ(AutoPressButtons(script, 850), uint16_t(XINPUT_GAMEPAD_A));
    CHECK_EQ(AutoPressButtons(script, 100), uint16_t(0));
    RouteFeedDraws(2000, 900);                   // wait 1 is not armed before wait 0
    CHECK_EQ(RouteFiredFrame(1), int64_t(-1));
    RouteFeedLog("[fs] open d:\\Default\\UMDs\\S_AFB_Global_00_strm.umd -> 0x1\n", 1000);
    CHECK_EQ(RouteFiredFrame(0), int64_t(-1));
    RouteFeedLog("[fs] open d:\\Default\\UMDs\\S_KOB_Global_00_strm.umd -> 0x2\n", 5000);
    CHECK_EQ(RouteFiredFrame(0), int64_t(5000));
    CHECK_EQ(AutoPressButtons(script, 5099), uint16_t(0));
    CHECK_EQ(AutoPressButtons(script, 5100), uint16_t(XINPUT_GAMEPAD_B));
    XINPUT_GAMEPAD g{};
    AutoPressApply(script, 5210, g);
    CHECK_EQ(g.sThumbLY, int16_t(32767));
    RouteFeedDraws(1499, 6000);
    CHECK_EQ(RouteFiredFrame(1), int64_t(-1));
    RouteFeedDraws(1500, 6100);
    CHECK_EQ(RouteFiredFrame(1), int64_t(6100));
    CHECK(!RouteActive());
    CHECK_EQ(AutoPressButtons(script, 6105), uint16_t(XINPUT_GAMEPAD_START));
    RouteReset({});
}

// "+<frames>" with no wait before it is skipped; plain parsing ignores waits.
TEST(autopress_route_relative_without_wait_skipped)
{
    std::vector<RouteWait> waits;
    CHECK_EQ(ParseAutoPress("+10:A,20:B", &waits).size(), size_t(1));
    CHECK_EQ(ParseAutoPress("wait:log:x,+10:A,20:B").size(), size_t(1));
}

// One local profile, signed in, in slot 0.
TEST(local_profile_signed_in_slot_0)
{
    TestGuestBase();
    PPCContext ctx{};
    ctx.r3.u64 = 0;
    __imp__XamUserGetSigninState(ctx, g_base);
    CHECK_EQ(ctx.r3.u32, 1u);
    ctx.r3.u64 = 1;
    __imp__XamUserGetSigninState(ctx, g_base);
    CHECK_EQ(ctx.r3.u32, 0u);
    PPCContext x{};
    x.r3.u64 = 0; x.r4.u64 = 1; x.r5.u64 = 0x40700100;
    __imp__XamUserGetXUID(x, g_base);
    CHECK_EQ(x.r3.u32, 0u);
    CHECK(GuestLoad64(0x40700100) != 0);
    x.r3.u64 = 2;
    __imp__XamUserGetXUID(x, g_base);
    CHECK_EQ(x.r3.u32, 0x525u); // ERROR_NO_SUCH_USER
}

// XamUserReadProfileSettings(TitleId, UserIndex, XuidCount, Xuids, SettingCount, SettingIds,
// u32* BufferSize, Buffer, Overlapped @ r1+0x54): size query, then header + 40-byte settings.
TEST(read_profile_settings_two_calls)
{
    TestGuestBase();
    FreshProfileDir();
    const uint32_t ids = 0x40700400, size = 0x40700420, buf = 0x40701000, stack = 0x40702000;
    GuestStore32(ids, 0x10040003);     // XPROFILE_OPTION_CONTROLLER_VIBRATION (int32)
    GuestStore32(ids + 4, 0x63E83FFF); // XPROFILE_TITLE_SPECIFIC1 (binary, nothing saved)
    GuestStore32(stack + 0x54, 0);     // no overlapped
    auto call = [&](uint32_t buffer) {
        PPCContext c{};
        c.r3.u64 = 0; c.r4.u64 = 0; c.r5.u64 = 0; c.r6.u64 = 0; c.r7.u64 = 2; c.r8.u64 = ids;
        c.r9.u64 = size; c.r10.u64 = buffer; c.r1.u64 = stack;
        __imp__XamUserReadProfileSettings(c, g_base);
        return c.r3.u32;
    };
    GuestStore32(size, 0);
    CHECK_EQ(call(0), 0x7Au); // ERROR_INSUFFICIENT_BUFFER
    CHECK_EQ(GuestLoad32(size), 8u + 2 * 40 + 1000); // + room for the 1000-byte binary setting
    CHECK_EQ(call(buf), 0u);
    CHECK_EQ(GuestLoad32(buf), 2u);            // setting count
    CHECK_EQ(GuestLoad32(buf + 4), buf + 8);   // settings
    const uint32_t s0 = buf + 8, s1 = s0 + 40;
    // Vibration unset: dashboard default on (source 1, value 3). Source 0 reads as 0 = rumble off (#4).
    CHECK_EQ(GuestLoad32(s0 + 0), 1u);
    CHECK_EQ(GuestLoad32(s0 + 0x08), 0u);      // user index
    CHECK_EQ(GuestLoad32(s0 + 0x10), 0x10040003u);
    CHECK_EQ(g_base[s0 + 0x18], 1);            // data type int32
    CHECK_EQ(GuestLoad32(s0 + 0x20), 3u);
    CHECK_EQ(GuestLoad32(s1 + 0), 0u);         // source: none (the game's defaults)
    CHECK_EQ(GuestLoad32(s1 + 0x10), 0x63E83FFFu);
    CHECK_EQ(g_base[s1 + 0x18], 6);            // binary
    CHECK_EQ(GuestLoad32(s1 + 0x20), 0u);      // size 0
    // No data pointer: the title (sub_8279B678) then uses a zeroed 1000-byte blob. A pointer with
    // size 0 left it a 0-byte blob and saving failed ("storage device is unavailable").
    CHECK_EQ(GuestLoad32(s1 + 0x24), 0u);
}

// XamUserWriteProfileSettings(TitleId, User, Count, Settings, Overlapped) stores each setting; a later
// read (also after a restart: the files stay) returns it with source 2 (title).
TEST(written_profile_settings_persist)
{
    TestGuestBase();
    FreshProfileDir();
    const uint32_t settings = 0x40700800, blob = 0x40703000;
    memset(GuestPtr(settings), 0, 80);
    GuestStore32(settings + 0x10, 0x63E83FFF); // TITLE_SPECIFIC1, 1000-byte binary
    g_base[settings + 0x18] = 0; // the title leaves the type byte 0; the id says binary
    GuestStore32(settings + 0x20, 1000);
    GuestStore32(settings + 0x24, blob);
    for (uint32_t i = 0; i < 1000; i++)
        g_base[blob + i] = uint8_t(i * 7);
    GuestStore32(settings + 40 + 0x10, 0x10040003); // int32
    g_base[settings + 40 + 0x18] = 1;
    GuestStore32(settings + 40 + 0x20, 0x12345678);
    PPCContext w{};
    w.r5.u64 = 2; w.r6.u64 = settings;
    __imp__XamUserWriteProfileSettings(w, g_base);
    CHECK_EQ(w.r3.u32, 0u);
    memset(GuestPtr(blob), 0, 1000);

    const uint32_t ids = 0x40700400, size = 0x40700420, buf = 0x40704000, stack = 0x40702000;
    GuestStore32(ids, 0x63E83FFF);
    GuestStore32(ids + 4, 0x10040003);
    GuestStore32(ids + 8, 0x63E83FFE); // never written
    GuestStore32(stack + 0x54, 0);
    GuestStore32(size, 0x2000);
    PPCContext c{};
    c.r7.u64 = 3; c.r8.u64 = ids; c.r9.u64 = size; c.r10.u64 = buf; c.r1.u64 = stack;
    __imp__XamUserReadProfileSettings(c, g_base);
    CHECK_EQ(c.r3.u32, 0u);
    const uint32_t s0 = buf + 8, s1 = s0 + 40, s2 = s1 + 40;
    CHECK_EQ(GuestLoad32(s0), 2u);
    CHECK_EQ(GuestLoad32(s0 + 0x20), 1000u);
    const uint32_t data = GuestLoad32(s0 + 0x24);
    CHECK(data >= buf + 8 + 120 && data + 1000 <= buf + GuestLoad32(size));
    CHECK_EQ(uint32_t(g_base[data + 999]), uint32_t(uint8_t(999 * 7)));
    CHECK_EQ(GuestLoad32(s1), 2u);
    CHECK_EQ(GuestLoad32(s1 + 0x20), 0x12345678u);
    CHECK_EQ(GuestLoad32(s2), 0u);
    CHECK_EQ(GuestLoad32(s2 + 0x24), 0u);
}

TEST(menu_shortcut_never_reaches_title)
{
    bool wait = false;
    XINPUT_GAMEPAD g{};
    g.wButtons = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB | XINPUT_GAMEPAD_A;
    FilterMenuShortcut(g, false, wait);
    CHECK_EQ(g.wButtons, WORD(XINPUT_GAMEPAD_A)); // the combo is stripped, the rest passes
    g = {};
    g.wButtons = XINPUT_GAMEPAD_LEFT_THUMB; // L3 alone is the game's
    FilterMenuShortcut(g, false, wait);
    CHECK_EQ(g.wButtons, WORD(XINPUT_GAMEPAD_LEFT_THUMB));
}

TEST(menu_close_waits_for_release)
{
    bool wait = true; // the menu just closed
    XINPUT_GAMEPAD g{};
    g.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB | XINPUT_GAMEPAD_B;
    g.sThumbLX = 1000;
    FilterMenuShortcut(g, false, wait);
    CHECK(wait && g.wButtons == 0 && g.sThumbLX == 0);
    g = {};
    g.wButtons = XINPUT_GAMEPAD_START; // Esc still held (keyboard START)
    FilterMenuShortcut(g, true, wait);
    CHECK(wait && g.wButtons == 0);
    g = {};
    g.wButtons = XINPUT_GAMEPAD_A; // any button still held: idle
    FilterMenuShortcut(g, false, wait);
    CHECK(wait && g.wButtons == 0);
    g = {};
    FilterMenuShortcut(g, false, wait); // all released
    CHECK(!wait);
    g.wButtons = XINPUT_GAMEPAD_A;
    FilterMenuShortcut(g, false, wait);
    CHECK(!wait && g.wButtons == XINPUT_GAMEPAD_A);
}

#ifdef SCDA_HAVE_SDL3
// SDL gamepad (DualSense layout) -> Xbox 360 pad: positional faces, Share/touchpad Back, Y flipped.
TEST(pad_from_sdl_maps_playstation_layout)
{
    bool b[SDL_GAMEPAD_BUTTON_COUNT] = {};
    int16_t a[SDL_GAMEPAD_AXIS_COUNT] = {};
    CHECK_EQ(PadFromSdl(b, a).wButtons, uint16_t(0));
    b[SDL_GAMEPAD_BUTTON_SOUTH] = b[SDL_GAMEPAD_BUTTON_NORTH] = b[SDL_GAMEPAD_BUTTON_START] = true; // Cross, Triangle, Options
    b[SDL_GAMEPAD_BUTTON_TOUCHPAD] = b[SDL_GAMEPAD_BUTTON_LEFT_STICK] = b[SDL_GAMEPAD_BUTTON_DPAD_LEFT] = true;
    a[SDL_GAMEPAD_AXIS_LEFTX] = -32768;
    a[SDL_GAMEPAD_AXIS_LEFTY] = -32768; // up
    a[SDL_GAMEPAD_AXIS_RIGHTY] = 32767;  // down
    a[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = 32767;
    a[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = 16384;
    XINPUT_GAMEPAD g = PadFromSdl(b, a);
    CHECK_EQ(g.wButtons, uint16_t(XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK |
        XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_DPAD_LEFT));
    CHECK_EQ(g.sThumbLX, int16_t(-32768));
    CHECK_EQ(g.sThumbLY, int16_t(32767));
    CHECK_EQ(g.sThumbRY, int16_t(-32767));
    CHECK_EQ(g.bLeftTrigger, uint8_t(255));
    CHECK_EQ(g.bRightTrigger, uint8_t(128));
    b[SDL_GAMEPAD_BUTTON_SOUTH] = b[SDL_GAMEPAD_BUTTON_NORTH] = b[SDL_GAMEPAD_BUTTON_START] = false;
    b[SDL_GAMEPAD_BUTTON_TOUCHPAD] = b[SDL_GAMEPAD_BUTTON_LEFT_STICK] = b[SDL_GAMEPAD_BUTTON_DPAD_LEFT] = false;
    b[SDL_GAMEPAD_BUTTON_EAST] = b[SDL_GAMEPAD_BUTTON_WEST] = b[SDL_GAMEPAD_BUTTON_BACK] = true; // Circle, Square, Create
    CHECK_EQ(PadFromSdl(b, a).wButtons, uint16_t(XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_BACK));
}
#endif

// [Controller] remapping: A presses B, LT presses A, Y off, sticks swapped.
TEST(pad_remap)
{
    PadRemap r;
    CHECK(r.Identity());
    r.to[size_t(Control::A)] = Control::B;
    r.to[size_t(Control::LT)] = Control::A;
    r.to[size_t(Control::Y)] = Control::Count;
    r.to[size_t(Control::X)] = Control::RT;
    r.swapSticks = true;
    XINPUT_GAMEPAD g{};
    g.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_START;
    g.bLeftTrigger = 200;
    g.sThumbLX = 100;
    g.sThumbRY = -200;
    ApplyPadRemap(r, g);
    CHECK_EQ(g.wButtons, uint16_t(XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_START));
    CHECK_EQ(g.bLeftTrigger, uint8_t(0));
    CHECK_EQ(g.bRightTrigger, uint8_t(255));
    CHECK_EQ(g.sThumbRX, int16_t(100));
    CHECK_EQ(g.sThumbLY, int16_t(-200));
}

// Shared keyboard: the keyboard is player 1's and never takes a seat; pads take one each in the order used.
TEST(seats_shared_keyboard_two_pads)
{
    PlayerSeats seats;
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 7, 1.0, false), -1);
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 9, 1.0, false), -1);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 0x105, 2.0, false), 0);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 0, 3.0, false), 1);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 1, 4.0, false), -1); // a third pad: no seat
    CHECK_EQ(seats.Use(DeviceKind::Pad, 0x105, 5.0, false), 0);
    // Player 1's pad is unplugged: the next pad used is player 1's.
    seats.Remove(DeviceKind::Pad, 0x105);
    CHECK_EQ(seats.Find(DeviceKind::Pad, 0), 1);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 1, 6.0, false), 0);
}

// Split keyboards: every keyboard is a player like a pad; a mouse joins the keyboard pressed last.
TEST(seats_split_two_keyboards_two_mice)
{
    PlayerSeats seats;
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 50, 0.5, true), -1); // no keyboard player yet
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 10, 1.0, true), 0);
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 20, 2.0, true), 1);
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 30, 2.5, true), -1);
    // Player 1 presses a key, then moves a mouse: it is player 1's. The other mouse is left for player 2.
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 10, 3.0, true), 0);
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 50, 3.1, true), 0);
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 60, 3.2, true), 1);
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 70, 3.3, true), -1);
    CHECK(seats[0].hasKeyboard && seats[0].keyboard == 10 && seats[0].hasMouse && seats[0].mouse == 50);
    seats.Swap();
    CHECK_EQ(seats.Find(DeviceKind::Keyboard, 10), 1);
    CHECK_EQ(seats.Find(DeviceKind::Mouse, 60), 0);
    seats.Reset();
    CHECK(seats[0].Empty() && seats[1].Empty());
}

// Split keyboards: keyboard against pad, whichever is used first is player 1; a taken seat takes no second device.
TEST(seats_split_keyboard_against_pad)
{
    PlayerSeats seats;
    CHECK_EQ(seats.Use(DeviceKind::Pad, 0, 1.0, true), 0);
    CHECK_EQ(seats.Use(DeviceKind::Keyboard, 10, 2.0, true), 1);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 1, 3.0, true), -1);
    CHECK_EQ(seats.Use(DeviceKind::Mouse, 50, 4.0, true), 1);
    seats.Remove(DeviceKind::Keyboard, 10); // its mouse leaves with it
    CHECK(seats[1].Empty() && !seats[1].hasMouse);
}

// An Xbox pad is in XInput and in SDL: the SDL copy is left out, one per connected XInput pad.
TEST(pad_skips_sdl_copies_of_xinput_pads)
{
    const bool backed[] = { false, true, true, false };
    bool skip[4];
    PadSkipXInputDuplicates(backed, 4, 1, skip);
    CHECK(!skip[0] && skip[1] && !skip[2] && !skip[3]);
    PadSkipXInputDuplicates(backed, 4, 0, skip);
    CHECK(!skip[0] && !skip[1] && !skip[2] && !skip[3]);
    PadSkipXInputDuplicates(backed, 4, 4, skip);
    CHECK(!skip[0] && skip[1] && skip[2] && !skip[3]);
}

// DS4Windows without "hide": the DualShock and its virtual Xbox pad press the same things.
TEST(pad_mirror_is_same_buttons_and_sticks)
{
    XINPUT_GAMEPAD a{}, b{};
    CHECK(!PadMirrors(a, b)); // idle pads are not a mirror
    a.wButtons = b.wButtons = XINPUT_GAMEPAD_A;
    CHECK(PadMirrors(a, b));
    b.wButtons = 0;
    CHECK(!PadMirrors(a, b));
    a.wButtons = 0;
    a.sThumbLX = 30000, b.sThumbLX = 29000; // the virtual pad's values differ a little
    CHECK(PadMirrors(a, b));
    b.sThumbLX = 0;
    CHECK(!PadMirrors(a, b));
    XINPUT_GAMEPAD idle{}, active{};
    active.bRightTrigger = 255;
    CHECK(PadActive(active) && !PadActive(idle));
}

// Player 2's pad is not connected until a device takes the seat.
TEST(player_2_not_connected_without_device)
{
    SeatsReset();
    CHECK(SeatConnected(0));
    CHECK(!SeatConnected(1));
    CHECK(!SeatConnected(2));
    CHECK(!SeatConnected(-1));
}

// Player 2's profile signs in only when the title asks (XamShowSigninUI) and player 2 has a device.
TEST(player_2_profile_needs_a_device)
{
    SeatsReset();
    if (UserSignedIn(1))
        return; // SCDA_P2_SIGNED_IN set in this environment
    CHECK(UserSignedIn(0) && !UserSignedIn(2));
    CHECK(!SignInPlayer2());
    CHECK_EQ(SignedInMask(), 1u);
}

// At the title screen only player 1's seat can be taken: a second pad pressing START must not become the profile.
TEST(seats_only_player_1_before_profile)
{
    PlayerSeats seats;
    CHECK_EQ(seats.Use(DeviceKind::Pad, 0, 1.0, false, 1), 0);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 1, 2.0, false, 1), -1);
    CHECK_EQ(seats.Use(DeviceKind::Pad, 1, 3.0, false), 1);
    PlayerSeats split;
    CHECK_EQ(split.Use(DeviceKind::Keyboard, 10, 1.0, true, 1), 0);
    CHECK_EQ(split.Use(DeviceKind::Keyboard, 20, 2.0, true, 1), -1);
    CHECK_EQ(split.Use(DeviceKind::Mouse, 50, 2.5, true, 1), 0);
}
