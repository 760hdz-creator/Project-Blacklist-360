// SCDA_TRACE_CAMERA=1: finding Blacklist's view field of view. Eleven functions multiply by pi/360
// (the float at 0x82067D98: FOV degrees -> half angle in radians), most then call sub_834BD4F8 or
// sub_834BDDB8 (math helpers, likely tan / sincos). This logs each helper call site once per second:
// the argument f1, its degrees equivalent (f1 * 360 / pi), the caller lr and the caller's r31.
#include <runtime.h>
#include <windows.h>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <camera.h>
#include <fov.h>

namespace
{
void Trace(const char* tag, PPCContext& ctx)
{
    static const bool on = getenv("SCDA_TRACE_CAMERA") != nullptr;
    if (!on)
        return;
    static std::mutex m;
    static std::unordered_map<uint64_t, ULONGLONG> next;
    const uint32_t lr = uint32_t(ctx.lr);
    const ULONGLONG now = GetTickCount64();
    std::lock_guard lock(m);
    ULONGLONG& n = next[uint64_t(lr) << 1 | (tag[0] == 'b')];
    if (now < n)
        return;
    n = now + 1000;
    RuntimeLog("[camera] %s lr %08X f1 %.6f (%.2f deg) r31 %08X r30 %08X\n", tag, lr, ctx.f1.f64, ctx.f1.f64 * 360.0 / 3.14159265358979,
        ctx.r31.u32, ctx.r30.u32);
}
} // namespace

extern "C" PPC_FUNC(__imp__sub_834BD4F8);
PPC_FUNC(sub_834BD4F8)
{
    Trace("a", ctx);
    __imp__sub_834BD4F8(ctx, base);
}

extern "C" PPC_FUNC(__imp__sub_834BDDB8);
PPC_FUNC(sub_834BDDB8)
{
    Trace("b", ctx);
    __imp__sub_834BDDB8(ctx, base);
}

// Perspective builder sub_83247E78(params r3, flags r4): params +0 horizontal FOV (radians; x 0.5 into
// tan), +4/+8 near/far, +12 / +16 width / height (P11 = cot * width / height). The player view is built
// twice per frame (two depth slices) from lr 8279E3AC / 8279E3E8: 75 degrees in play (1.309), 90 and 130
// in some camera modes. 832E61D0 builds another 90 degree view (left alone). SCDA_TRACE_CAMERA=1: per
// caller once per second.
//
// FOV setting (F1, [Display] FOV, SCDA_FOV=<deg> overrides): tan(F'/2) = tan(F/2) * s, s = tan(U/2) / tan(37.5);
// narrow views keep theirs: s fades to 1 between F = 75 and 55 degrees (zooms are untouched, zoom-ins
// ease). Ultrawide (Hor+, camera.h k = window aspect / 16:9): tan x k and width x k (P00 = cot / k,
// P11 unchanged: the same vertical view, more at the sides). Inputs restored after the call.
static float UserFovScale(float f)
{
    static const char* env = getenv("SCDA_FOV");
    const float user = env ? float(atof(env)) : FovOverride();
    constexpr float kGame = 75.0f, kZoom = 55.0f, kRad = 3.14159265f / 180.0f;
    const float deg = f / kRad;
    if (user < 30.0f || user > 150.0f || std::abs(user - kGame) < 0.01f || deg <= kZoom)
        return 1.0f;
    const float s = std::tan(user * 0.5f * kRad) / std::tan(kGame * 0.5f * kRad);
    const float w = std::min((deg - kZoom) / (kGame - kZoom), 1.0f);
    return 1.0f + (s - 1.0f) * w;
}

extern "C" PPC_FUNC(__imp__sub_83247E78);
PPC_FUNC(sub_83247E78)
{
    static const bool trace = getenv("SCDA_TRACE_CAMERA") != nullptr;
    const uint32_t p = ctx.r3.u32;
    const uint32_t lr = uint32_t(ctx.lr);
    const bool player = lr == 0x8279E3AC || lr == 0x8279E3E8;
    const uint32_t fovBits = GuestLoad32(p), widthBits = GuestLoad32(p + 12);
    float fov, width;
    memcpy(&fov, &fovBits, 4);
    memcpy(&width, &widthBits, 4);
    const float k = CameraHorPlusFactor();
    const float t = player && fov > 0.05f && fov < 3.0f ? UserFovScale(fov) * k : 1.0f;
    if (t != 1.0f)
    {
        // Wider than 170 degrees is not useful (and tan grows without bound).
        const float f2 = std::min(2.0f * std::atan(t * std::tan(fov * 0.5f)), 2.967f);
        uint32_t b;
        memcpy(&b, &f2, 4);
        GuestStore32(p, b);
        if (k > 1.0f)
        {
            const float w2 = width * k;
            memcpy(&b, &w2, 4);
            GuestStore32(p + 12, b);
        }
    }
    if (trace)
    {
        static std::mutex m;
        static std::unordered_map<uint32_t, ULONGLONG> next;
        std::lock_guard lock(m);
        ULONGLONG& n = next[lr];
        if (GetTickCount64() >= n && next.size() < 64)
        {
            n = GetTickCount64() + 1000;
            auto F = [&](uint32_t o) { uint32_t b = GuestLoad32(p + o); float f; memcpy(&f, &b, 4); return double(f); };
            RuntimeLog("[proj] lr %08X params %08X flags %X fov %g +4 %g +8 %g w %g h %g r31 %08X r30 %08X\n", lr, p, ctx.r4.u32, F(0), F(4), F(8),
                F(12), F(16), ctx.r31.u32, ctx.r30.u32);
        }
    }
    __imp__sub_83247E78(ctx, base);
    if (t != 1.0f)
    {
        GuestStore32(p, fovBits);
        GuestStore32(p + 12, widthBits);
    }
}
