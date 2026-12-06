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
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <gpu/frame_queue.h>
#include <prompts.h>
#include <runtime.h>
#include <settings.h>

extern "C" PPC_FUNC(__imp__sub_8288B650);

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
        if (aparsed && f >= afirst && f <= alast)
            ctx.f1.f64 = ax;
        static const bool traceYaw = getenv("SCDA_TRACE_YAW") != nullptr;
        if (traceYaw)
        {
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
