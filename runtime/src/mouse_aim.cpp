// Mouse aim: linear camera turn curves while the keyboard/mouse is in use ([Input] MouseLinear, default on) or a
// controller is ([Input] StickLinear, default off).
//
// Mouse look is stick emulation (input.cpp): the mouse becomes the right stick. The pad poll sub_82522E38 hands each
// stick axis to sub_8288B650(r3, r4 client, r5 key, f1 value, f2 dt) (key 226 = right X, 233 = right Y), which
// executes the key's binding ("Axis aTurn DeadZone=0.0" / "Axis aLookUp DeadZone=0.0"). The camera then shapes the
// axis with named tuning curves (31 float samples each, in a heap table found by name):
//   Camera_{Yaw,Pitch}Speed_{Default,FPS}: deflection -> turn speed. Strongly convex: half deflection = ~5 % speed
//     (YawSpeed_Default 0.5 -> 0.054, 0.9 -> 0.32), so slow and medium mouse moves barely turned and fast ones
//     jumped: the PC release's "mouse acceleration / deceleration".
//   Camera_{Yaw,Pitch}Accel_{Default,FPS}: a 0 -> 1 ramp over time held.
// Measured (map_S_FUE, SCDA_AXIS_TEST + SCDA_TRACE_YAW): linear curves make the turn proportional to deflection
// (0.5 -> ~0.64 deg/frame, 1.0 -> ~1.6). Still left in the engine, not in these curves: the speed tops out at
// ~1.6 deg/frame (axis values above 1, sample scale and the entry's +0x44 / +0x48 floats change nothing) and builds
// up at ~0.07 deg/frame per frame (accel samples do not change that; FFloatSmoother "YawSmoother" is the suspect).
//
// Table entries are 0x60 apart: name[64] at +0, two floats 1.0 at +0x44 / +0x48, sample pointer at +0x4C, sample
// count at +0x50 (31; YawSpeed_FPS 30), the eight entries in the order above (YawSpeed_Default first). It is rebuilt per map: a
// background thread looks it up (read-only scan, no stall) whenever the last one no longer validates; the game
// thread (this hook) swaps the samples between the saved originals (pads) and linear ones (keyboard/mouse).
//
// Test aids: SCDA_AXIS_TEST=<x>,<first frame>,<last frame> feeds a fixed right-X axis value; SCDA_TRACE_YAW=1 logs
// the camera yaw per poll (view matrix at client - 0x124; valid in gameplay only); SCDA_TRACE_AIM=1 logs right X.
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <gpu/frame_queue.h>
#include <input.h>
#include <prompts.h>
#include <runtime.h>
#include <settings.h>

extern "C" PPC_FUNC(__imp__sub_8288B650);
void WatchArm(uint32_t guestAddr, int maxHits); // profiler.cpp

namespace
{
constexpr int kEntries = 8, kMaxSamples = 64;
constexpr uint32_t kStride = 0x60, kSamplesPtr = 0x4C, kCount = 0x50;
const char* const kFirst = "Camera_YawSpeed_Default";
const char* const kNames[kEntries] = { "Camera_YawSpeed_Default", "Camera_PitchSpeed_Default", "Camera_YawSpeed_FPS",
                                       "Camera_PitchSpeed_FPS", "Camera_YawAccel_Default", "Camera_PitchAccel_Default",
                                       "Camera_YawAccel_FPS", "Camera_PitchAccel_FPS" };
// Stick input build-up (0 -> 1 over the time the stick is held; ADS = aiming down sights): further down the same
// table (entries 10 / 11 in mission 1, after Merc_MoveSpeed_*), looked up by name. These, not the Accel curves above,
// make a full stick push turn 2.8 / 5.5 / 8.7 / 12.2 deg over its first frames (boot605/606, S_FUE).
constexpr int kExtras = 2, kManaged = kEntries + kExtras, kExtraSearch = 32;
const char* const kExtraNames[kExtras] = { "Camera_InputAccel", "Camera_InputAccel_ADS" };

float LoadF(uint8_t* base, uint32_t a)
{
    const uint32_t v = PPC_LOAD_U32(a);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

void StoreF(uint8_t* base, uint32_t a, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    PPC_STORE_U32(a, v);
}

bool Readable(uint8_t* base, uint32_t a, uint32_t size)
{
    // Committed regions can be split anywhere: check every page the range touches.
    for (uint64_t p = a & ~0xFFFull; p < uint64_t(a) + size; p += 0x1000)
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (p >= 0x100000000ull || !VirtualQuery(base + p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return false;
    }
    return a != 0;
}

// The table at `first` is intact: every entry carries its name, 2..64 samples (31 or 30) and a readable sample pointer.
bool Valid(uint8_t* base, uint32_t first)
{
    if (!first || !Readable(base, first, kEntries * kStride))
        return false;
    for (int i = 0; i < kEntries; i++)
    {
        const uint32_t e = first + i * kStride;
        const uint32_t count = PPC_LOAD_U32(e + kCount);
        if (strcmp((const char*)base + e, kNames[i]) != 0 || count < 2 || count > kMaxSamples ||
            !Readable(base, PPC_LOAD_U32(e + kSamplesPtr), count * 4))
            return false;
    }
    return true;
}

uint32_t Find(uint8_t* base)
{
    const size_t n = strlen(kFirst) + 1;
    for (uint64_t a = 0x40000000; a < 0x80000000ull;)
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(base + a, &mbi, sizeof(mbi)))
            break;
        const uint64_t start = uint64_t((uint8_t*)mbi.BaseAddress - base);
        const uint64_t end = std::min<uint64_t>(start + mbi.RegionSize, 0x80000000ull);
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            for (uint64_t p = start; p + 64 <= end; p += 4)
                if (base[p] == 'C' && memcmp(base + p, kFirst, n) == 0)
                {
                    if (Valid(base, uint32_t(p)))
                        return uint32_t(p);
                    static const bool trace = getenv("SCDA_TRACE_AIM") != nullptr;
                    if (trace)
                        RuntimeLog("[aim] name at %08X: count %u next '%.24s' ptr %08X\n", uint32_t(p), PPC_LOAD_U32(uint32_t(p) + kCount),
                                   (const char*)base + p + kStride, PPC_LOAD_U32(uint32_t(p) + kSamplesPtr));
                }
        a = end;
    }
    return 0;
}

struct Curves
{
    std::atomic<uint32_t> found{ 0 }; // background search result
    std::atomic<bool> searching{ false };
    // What the game thread manages: entry address, saved sample pointer and count (count 0 = extra not in this table).
    uint32_t table = 0, entry[kManaged]{}, samples[kManaged]{}, count[kManaged]{};
    float original[kManaged][kMaxSamples]{};
    bool linear = false;
};
Curves g_curves;

void Restore(uint8_t* base)
{
    Curves& c = g_curves;
    for (int i = 0; i < kManaged; i++)
        for (uint32_t k = 0; k < c.count[i]; k++)
            StoreF(base, c.samples[i] + 4 * k, c.original[i][k]);
    c.linear = false;
}

void MakeLinear(uint8_t* base)
{
    Curves& c = g_curves;
    for (int i = 0; i < kManaged; i++)
    {
        const bool accel = i >= 4; // Accel curves and the InputAccel extras: full speed at once
        for (uint32_t k = 0; k < c.count[i]; k++)
            StoreF(base, c.samples[i] + 4 * k, accel ? 1.0f : float(k) / float(c.count[i] - 1));
    }
    c.linear = true;
}

// Game thread, once per right-X poll.
void CurvesTick(uint8_t* base)
{
    Curves& c = g_curves;
    static uint64_t lastCheck;
    const uint64_t frame = Frames().FramesEnded();
    if (frame - lastCheck < 15)
        return;
    lastCheck = frame;
    bool intact = c.table && Valid(base, c.table);
    for (int i = 0; intact && i < kManaged; i++)
        intact = !c.count[i] || (strcmp((const char*)base + c.entry[i], i < kEntries ? kNames[i] : kExtraNames[i - kEntries]) == 0 &&
                 PPC_LOAD_U32(c.entry[i] + kSamplesPtr) == c.samples[i] &&
                 PPC_LOAD_U32(c.entry[i] + kCount) == c.count[i]); // else re-pointed: a new table
    // A map can rebuild the table in place: linear samples gone means the game wrote its own again.
    if (intact && c.linear && LoadF(base, c.samples[0] + 4 * 1) != 1.0f / float(c.count[0] - 1))
        c.linear = false;
    if (intact && !c.linear)
        for (int i = 0; i < kManaged; i++)
            for (uint32_t k = 0; k < c.count[i]; k++)
                c.original[i][k] = LoadF(base, c.samples[i] + 4 * k);
    if (!intact)
    {
        c.table = 0;
        static uint64_t lastSearch;
        const uint32_t found = c.found.load();
        if (found && Valid(base, found))
        {
            c.table = found;
            for (int i = 0; i < kManaged; i++)
            {
                c.entry[i] = c.count[i] = 0;
                if (i < kEntries)
                    c.entry[i] = found + i * kStride;
                else // extras: the next entries of the table, by name
                    for (int j = kEntries; j < kExtraSearch && !c.entry[i]; j++)
                    {
                        const uint32_t e = found + j * kStride;
                        if (!Readable(base, e, kStride))
                            break;
                        if (strcmp((const char*)base + e, kExtraNames[i - kEntries]) == 0)
                            c.entry[i] = e;
                    }
                if (!c.entry[i])
                    continue;
                const uint32_t count = PPC_LOAD_U32(c.entry[i] + kCount), samples = PPC_LOAD_U32(c.entry[i] + kSamplesPtr);
                if (count < 2 || count > kMaxSamples || !Readable(base, samples, count * 4))
                    continue;
                c.samples[i] = samples;
                c.count[i] = count;
                for (uint32_t k = 0; k < c.count[i]; k++)
                    c.original[i][k] = LoadF(base, c.samples[i] + 4 * k);
            }
            c.linear = false;
            RuntimeLog("[aim] camera curves at %08X (input accel %s, ADS %s)\n", found, c.count[kEntries] ? "found" : "missing",
                       c.count[kEntries + 1] ? "found" : "missing");
        }
        else if ((!lastSearch || frame - lastSearch > 150) && !c.searching.exchange(true)) // menus: no table, retry every ~5 s
            lastSearch = frame, std::thread([base]
            {
                const uint64_t t0 = GetTickCount64();
                g_curves.found = Find(base);
                static const bool trace = getenv("SCDA_TRACE_AIM") != nullptr;
                if (trace)
                    RuntimeLog("[aim] curve search: %08X (%llu ms)\n", g_curves.found.load(), GetTickCount64() - t0);
                g_curves.searching = false;
            }).detach();
        if (!c.table)
            return;
    }
    const InputSettings in = CurrentInputSettings();
    const bool keyboard = LastInputKeyboard();
    const bool want = keyboard ? in.mouseLinear : in.stickLinear;
    if (want && !c.linear)
        MakeLinear(base), RuntimeLog("[aim] camera curves linear (%s)\n", keyboard ? "keyboard/mouse" : "controller");
    else if (!want && c.linear)
        Restore(base), RuntimeLog("[aim] camera curves console (%s)\n", keyboard ? "keyboard/mouse" : "controller");
}
} // namespace

// Direct mouse aim ([Input] MouseDirect). The camera update sub_82BB25D8(r3 camera) runs once per game frame:
//   camera+108 pitch, +112 yaw, +116 roll (ints, 65536 per turn): the view rotation. The update first asks the
//   camera's mode tree for the new rotation (vf116, writing these), then eases the view toward it.
//   camera+44: the root of the mode tree. Modes, by vtable (vf116 in brackets):
//     8215C8D8 blend [sub_82B70270]: children at +692 (active) and +696 (blended to), both asked every frame;
//     8215EB70 third person [sub_82B6E548]: its own rotation at +804 pitch / +808 yaw / +812 roll, the source of
//       truth (the stick turns it; the view follows; a write here stays);
//     8215F090 aim (LT held) [sub_82B5A9D8]: adds dt x stick x turn rate to the rotation it is given, i.e. the view
//       rotation itself is its state.
//   (Found 2026-12-21 by poking candidates and hardware write watches in live runs: SCDA_POKE_FILE below.)
// Before the update this adds the mouse counts taken since the last one: to every third-person mode's rotation and
// to the view rotation (aim modes; for third person the view is recomputed anyway). The two stay consistent in a
// blend, so the blended result moves by the same amount. One count = kDirectAimUnitsPerCount x sensitivity: no stick
// curve, no turn rate, no top speed. The mouse also stays the right stick for the rest of the game (Sam turns with the
// camera, the orbit follows); the two modes' own turn from it is cancelled (CallWithoutMouseStick below). A tree
// holding a mode of unknown layout keeps the plain stick path. SCDA_TRACE_DIRECT=1 logs rotations every 10 frames.
namespace
{
constexpr uint32_t kCamBlend = 44, kViewPitch = 108, kViewYaw = 112, kBlendA = 692, kBlendB = 696, kModePitch = 804,
                   kModeYaw = 808;
constexpr uint32_t kVtBlend = 0x8215C8D8, kVtThirdPerson = 0x8215EB70, kVtAim = 0x8215F090;
// Pitch limits (rotator units, + = up): the stick's own, full stick up / down in S_FUE (boot906, boot908).
constexpr int kPitchMin = -15473, kPitchMax = 12743;

// Collects the tree's third-person modes; false when it holds anything else (or is not readable).
bool ModeTree(uint8_t* base, uint32_t node, int depth, uint32_t (&third)[8], int& thirds, bool& aim, uint32_t& unknown)
{
    if (depth > 4 || (node & 3) || !Readable(base, node, kModeYaw + 8))
        return false;
    const uint32_t vt = PPC_LOAD_U32(node);
    if (vt == kVtBlend)
        return ModeTree(base, PPC_LOAD_U32(node + kBlendA), depth + 1, third, thirds, aim, unknown) &&
               ModeTree(base, PPC_LOAD_U32(node + kBlendB), depth + 1, third, thirds, aim, unknown);
    if (vt == kVtThirdPerson)
    {
        for (int i = 0; i < thirds; i++)
            if (third[i] == node)
                return true;
        if (thirds == 8)
            return false;
        third[thirds++] = node;
        return true;
    }
    if (vt == kVtAim)
        return aim = true;
    unknown = vt;
    return false;
}

void AddPitch(uint8_t* base, uint32_t a, int d)
{
    const int pitch = int32_t(PPC_LOAD_U32(a));
    PPC_STORE_U32(a, uint32_t(std::clamp(pitch + d, std::min(pitch, kPitchMin), std::max(pitch, kPitchMax))));
}

void DirectAimTick(uint8_t* base, uint32_t cam)
{
    static const bool trace = getenv("SCDA_TRACE_DIRECT") != nullptr;
    const InputSettings in = CurrentInputSettings();
    if (!in.mouseLook || !in.mouseDirect || in.splitKeyboards || SeatConnected(1) || (cam & 3) || !Readable(base, cam, 0x80))
        return;
    uint32_t third[8];
    int thirds = 0;
    bool aim = false;
    uint32_t unknown = 0;
    const bool ok = ModeTree(base, PPC_LOAD_U32(cam + kCamBlend), 0, third, thirds, aim, unknown);
    const uint64_t f = Frames().FramesEnded();
    static int lastState = -1; // 0 stick, 1 third person, 2 aim, 3 both: log changes
    const int state = ok ? (thirds ? 1 : 0) + (aim ? 2 : 0) : 0;
    if (state != lastState)
    {
        lastState = state;
        static const char* const kNames[] = { "stick", "third person", "aim", "third person + aim" };
        RuntimeLog("[aim] camera %08X: %s%s\n", cam, kNames[state], ok ? "" : unknown ? " (unknown camera mode)" : " (no mode tree)");
        if (!ok && unknown)
            RuntimeLog("[aim] unknown camera mode vtable %08X\n", unknown);
    }
    if (!state)
        return;
    int dx, dy;
    DirectAimTake(dx, dy);
    if (!DirectAimActive())
        dx = dy = 0; // first tick after menus / a stick-path mode: drop stale counts
    DirectAimMark(f);
    static float carryYaw, carryPitch;
    int dyaw, dpitch;
    DirectAimDelta(dx, dy, in.EffectiveSensitivity(), in.mouseInvertY, dyaw, dpitch, carryYaw, carryPitch);
    if (dyaw || dpitch)
    {
        PPC_STORE_U32(cam + kViewYaw, uint32_t(int32_t(PPC_LOAD_U32(cam + kViewYaw)) + dyaw));
        AddPitch(base, cam + kViewPitch, dpitch);
        for (int i = 0; i < thirds; i++)
        {
            // The mode clamps its rotation (an offset from Sam's facing at +700) to limits in degrees: yaw +180 / +184
            // (-180..180 in the open), pitch +196 / +204 (-85..70). Yaw wraps into -180..180 so a fast flick never
            // reaches the clamp (it would drop the excess, then the view eases back); both stay within the limits.
            constexpr float kUnitsPerDegree = 65536.0f / 360.0f;
            const float yawMin = LoadF(base, third[i] + 180), yawMax = LoadF(base, third[i] + 184);
            const float pitchMin = LoadF(base, third[i] + 196), pitchMax = LoadF(base, third[i] + 204);
            const bool limitsOk = yawMin >= -180.0f && yawMax <= 180.0f && yawMin < yawMax && pitchMin >= -90.0f && pitchMax <= 90.0f &&
                                  pitchMin < pitchMax;
            for (uint32_t copy = 0; copy < 3 * 12; copy += 12) // the mode's three copies (current, target, last)
            {
                int yaw = int32_t(PPC_LOAD_U32(third[i] + kModeYaw + copy)) + dyaw;
                yaw = int(int16_t(uint16_t(yaw))); // -32768..32767
                int pitch = int32_t(PPC_LOAD_U32(third[i] + kModePitch + copy)) + dpitch;
                if (limitsOk)
                {
                    yaw = std::clamp(yaw, int(yawMin * kUnitsPerDegree), int(yawMax * kUnitsPerDegree));
                    pitch = std::clamp(pitch, int(pitchMin * kUnitsPerDegree), int(pitchMax * kUnitsPerDegree));
                }
                else
                    pitch = std::clamp(pitch, kPitchMin, kPitchMax);
                PPC_STORE_U32(third[i] + kModeYaw + copy, uint32_t(yaw));
                PPC_STORE_U32(third[i] + kModePitch + copy, uint32_t(pitch));
            }
        }
    }
    static uint64_t lastTrace;
    static int64_t totalX, totalYaw; // counts taken and yaw units added since start (units per count check)
    totalX += dx, totalYaw += dyaw;
    if (trace && f - lastTrace >= 10)
        lastTrace = f, RuntimeLog("[direct] %llu state %d third %08X pitch %d yaw %d view %d %d counts %d %d total %lld units %lld"
                                  " limits yaw %g %g pitch %g %g base %d %d\n",
                                  (unsigned long long)f, state, thirds ? third[0] : 0,
                                  thirds ? int32_t(PPC_LOAD_U32(third[0] + kModePitch)) : 0,
                                  thirds ? int32_t(PPC_LOAD_U32(third[0] + kModeYaw)) : 0, int32_t(PPC_LOAD_U32(cam + kViewPitch)),
                                  int32_t(PPC_LOAD_U32(cam + kViewYaw)), dx, dy, (long long)totalX, (long long)totalYaw,
                                  thirds ? LoadF(base, third[0] + 180) : 0.0f, thirds ? LoadF(base, third[0] + 184) : 0.0f,
                                  thirds ? LoadF(base, third[0] + 196) : 0.0f, thirds ? LoadF(base, third[0] + 204) : 0.0f,
                                  thirds ? int32_t(PPC_LOAD_U32(third[0] + 700)) : 0, thirds ? int32_t(PPC_LOAD_U32(third[0] + 704)) : 0);
}
} // namespace

extern "C" PPC_FUNC(__imp__sub_82BB25D8);
PPC_FUNC(sub_82BB25D8)
{
    DirectAimTick(base, ctx.r3.u32);
    __imp__sub_82BB25D8(ctx, base);
}

// The camera modes' turn: vf116(r3 mode, r4 -> stick yaw axis, r5 -> stick pitch axis, r6 -> rotation) adds
// axis x dt x turn rate. With direct aim the mouse is also the right stick (the rest of the game reads it: Sam turns
// with the camera, the orbit follows), so these see a still stick while the stick is the mouse's: the turn is
// DirectAimTick's alone. A pad's stick is left alone.
namespace
{
template <void (*Original)(PPCContext&, uint8_t*)>
void CallWithoutMouseStick(PPCContext& ctx, uint8_t* base)
{
    const uint32_t yawAxis = ctx.r4.u32, pitchAxis = ctx.r5.u32;
    const bool still = DirectAimActive() && DirectAimStickFromMouse() && yawAxis && pitchAxis;
    uint32_t savedYaw = 0, savedPitch = 0;
    if (still)
    {
        savedYaw = PPC_LOAD_U32(yawAxis), savedPitch = PPC_LOAD_U32(pitchAxis);
        PPC_STORE_U32(yawAxis, 0), PPC_STORE_U32(pitchAxis, 0); // 0.0f
    }
    Original(ctx, base);
    if (still)
        PPC_STORE_U32(yawAxis, savedYaw), PPC_STORE_U32(pitchAxis, savedPitch);
}
} // namespace

extern "C" PPC_FUNC(__imp__sub_82B6E548);
PPC_FUNC(sub_82B6E548) // third-person mode vf116
{
    CallWithoutMouseStick<__imp__sub_82B6E548>(ctx, base);
}

extern "C" PPC_FUNC(__imp__sub_82B5A9D8);
PPC_FUNC(sub_82B5A9D8) // aim mode vf116
{
    CallWithoutMouseStick<__imp__sub_82B5A9D8>(ctx, base);
}

PPC_FUNC(sub_8288B650)
{
    const uint32_t key = ctx.r5.u32;
    if (key == 226)
    {
        CurvesTick(base);
        static float ax;
        static unsigned afirst, alast;
        static const char* at = getenv("SCDA_AXIS_TEST");
        static const bool aparsed = at && sscanf(at, "%f,%u,%u", &ax, &afirst, &alast) == 3;
        const uint64_t f = Frames().FramesEnded();
        if ((aparsed || alast) && f >= afirst && f <= alast)
            ctx.f1.f64 = ax;
        // SCDA_POKE=<frame>:<hex addr>:<delta>[,...]: adds delta to the guest int at addr once, in the first right-X
        // poll at or after frame (yaw field search: which rotator copy turns the camera).
        static const char* poke = getenv("SCDA_POKE");
        if (poke)
        {
            static unsigned done = 0;
            unsigned i = 0;
            for (const char* p = poke; *p; i++)
            {
                unsigned pf = 0, pa = 0;
                int pd = 0;
                if (sscanf(p, "%u:%x:%d", &pf, &pa, &pd) == 3 && i < 32 && !(done & (1u << i)) && f >= pf)
                {
                    done |= 1u << i;
                    const int32_t old = int32_t(PPC_LOAD_U32(pa));
                    PPC_STORE_U32(pa, uint32_t(old + pd));
                    RuntimeLog("[poke] %llu %08X %d -> %d (client %08X)\n", (unsigned long long)f, pa, old, old + pd, ctx.r4.u32);
                }
                p += strcspn(p, ",");
                if (*p)
                    p++;
            }
        }
        // SCDA_POKE_FILE=<path>: live probing in one run (heap addresses change per run). Read again whenever the
        // file changes: "p <hex addr> <delta>" adds delta to an int once, "f <hex addr> <delta>" to a float, "d <hex addr> <n>"
        // logs n words, "w <hex addr>" / "g <hex addr>" logs that int / float every 10 frames.
        static const char* pokeFile = getenv("SCDA_POKE_FILE");
        if (pokeFile)
        {
            static FILETIME lastWrite{};
            static uint32_t watch[16];
            static bool watchFloat[16];
            static int watches;
            static uint64_t lastLook;
            if (f - lastLook >= 10)
            {
                lastLook = f;
                WIN32_FILE_ATTRIBUTE_DATA fa;
                if (GetFileAttributesExA(pokeFile, GetFileExInfoStandard, &fa) && CompareFileTime(&fa.ftLastWriteTime, &lastWrite) != 0)
                {
                    lastWrite = fa.ftLastWriteTime;
                    watches = 0;
                    if (FILE* fp = fopen(pokeFile, "r"))
                    {
                        char op;
                        unsigned a;
                        double d = 0;
                        char line[128];
                        while (fgets(line, sizeof(line), fp))
                            if ((d = 0, sscanf(line, " %c %x %lf", &op, &a, &d)) >= 2 && a >= 0x40000000 && a < 0xA0000000)
                            {
                                if ((op == 'w' || op == 'g') && watches < 16)
                                    watchFloat[watches] = op == 'g', watch[watches++] = a;
                                else if (op == 'p')
                                {
                                    const int32_t old = int32_t(PPC_LOAD_U32(a));
                                    PPC_STORE_U32(a, uint32_t(old + int32_t(d)));
                                    RuntimeLog("[poke] %llu %08X %d -> %d\n", (unsigned long long)f, a, old, old + int32_t(d));
                                }
                                else if (op == 'f')
                                {
                                    const float old = LoadF(base, a);
                                    StoreF(base, a, old + float(d));
                                    RuntimeLog("[poke] %llu %08X %f -> %f\n", (unsigned long long)f, a, old, old + float(d));
                                }
                                else if (op == 'a') // right X axis value d for the next 30 frames (live SCDA_AXIS_TEST); addr ignored
                                {
                                    ax = float(d), afirst = unsigned(f), alast = unsigned(f + 30);
                                    RuntimeLog("[poke] %llu axis %.2f to frame %u\n", (unsigned long long)f, ax, alast);
                                }
                                else if (op == 'h') // hardware write watch, d = max hits (default 40)
                                {
                                    WatchArm(a, d > 0 ? int(d) : 40);
                                    RuntimeLog("[poke] %llu watch armed on %08X\n", (unsigned long long)f, a);
                                }
                                else if (op == 'd') // dump d words as int / float
                                    for (unsigned k = 0; k < unsigned(d) && k < 512; k++)
                                        RuntimeLog("[dump] %08X %d %g\n", a + 4 * k, int32_t(PPC_LOAD_U32(a + 4 * k)), LoadF(base, a + 4 * k));
                            }
                        fclose(fp);
                    }
                }
                for (int i = 0; i < watches; i++)
                    if (watchFloat[i])
                        RuntimeLog("[watch] %llu %08X %f\n", (unsigned long long)f, watch[i], LoadF(base, watch[i]));
                    else
                        RuntimeLog("[watch] %llu %08X %d\n", (unsigned long long)f, watch[i], int32_t(PPC_LOAD_U32(watch[i])));
            }
        }
        static const bool traceYaw = getenv("SCDA_TRACE_YAW") != nullptr;
        if (traceYaw)
        {
            static bool once;
            if (!once)
                once = true, RuntimeLog("[yaw] client %08X\n", ctx.r4.u32);
            const uint32_t m = ctx.r4.u32 - 0x124;
            RuntimeLog("[yaw] %llu %.3f in %.3f\n", (unsigned long long)f, atan2(LoadF(base, m + 4), LoadF(base, m)) * 57.29578,
                       ctx.f1.f64);
        }
        static const bool trace = getenv("SCDA_TRACE_AIM") != nullptr;
        if (trace && ctx.f1.f64 != 0.0)
            RuntimeLog("[aim] right x %.4f dt %.4f\n", ctx.f1.f64, ctx.f2.f64);
    }
    __imp__sub_8288B650(ctx, base);
}
