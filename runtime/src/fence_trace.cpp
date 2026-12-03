// SCDA_TRACE_BLOCKFENCE=1: counts calls to D3D BlockOnFence (sub_82536EC8: device r3, fence r4; spins until
// GPU progress [device+11024] passes the fence) per caller (lr) with the host time spent inside, and logs the
// top callers every 10 s; the same for the blocking occlusion-result wait sub_832B0AD8. Speed investigation:
// the main thread spends ~40% of its time in BlockOnFence in mission 1.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <runtime.h>

extern "C" PPC_FUNC(__imp__sub_82536EC8);
extern "C" PPC_FUNC(__imp__sub_832B0AD8);

// One table per traced function: calls and host time per caller, logged every 10 s.
template <int Id>
static void Timed(const char* tag, PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*))
{
    static const bool on = getenv("SCDA_TRACE_BLOCKFENCE") != nullptr;
    if (!on)
        return real(ctx, base);
    using Clock = std::chrono::steady_clock;
    struct Stat { uint64_t calls = 0, us = 0; };
    static std::mutex m;
    static std::unordered_map<uint32_t, Stat> stats;
    static Clock::time_point last = Clock::now();
    const uint32_t lr = uint32_t(ctx.lr);
    const auto t0 = Clock::now();
    real(ctx, base);
    const auto t1 = Clock::now();
    std::lock_guard lock(m);
    Stat& s = stats[lr];
    s.calls++;
    s.us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
    if (t1 - last < std::chrono::seconds(10))
        return;
    last = t1;
    std::vector<std::pair<uint32_t, Stat>> v(stats.begin(), stats.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.us > b.second.us; });
    for (size_t i = 0; i < v.size() && i < 8; i++)
        RuntimeLog("[%s] lr 0x%08X calls %llu wait %.1f ms\n", tag, v[i].first, (unsigned long long)v[i].second.calls,
            v[i].second.us / 1000.0);
    stats.clear();
}

PPC_FUNC(sub_82536EC8) { Timed<0>("blockfence", ctx, base, __imp__sub_82536EC8); }
// Blocking occlusion result wait (GetData loop: sub_832344C8(device r3, query r4, &out, 4, 1) until it stops
// returning 1 = not ready; result u32 or -1), called by sub_832B1DE8 / sub_832B1EA0, which store the result
// per owner object (r27; type at record r31+4: 1 -> owner+1020, 2 -> owner+56, 4 -> a flag).
// SCDA_LATE_QUERIES=1 (experiment): poll once; when the result is not ready, return the owner's last result
// (a frame late, like PC D3D) instead of spinning until the renderer and the host GPU catch up. An owner
// with no earlier result still waits.
extern "C" PPC_FUNC(__imp__sub_832344C8);

static void LateQueryWait(PPCContext& ctx, uint8_t* base)
{
    static const bool late = getenv("SCDA_LATE_QUERIES") != nullptr;
    const uint32_t lr = uint32_t(ctx.lr);
    if (!late || (lr != 0x832B1E4C && lr != 0x832B1F48))
        return Timed<1>("querywait", ctx, base, __imp__sub_832B0AD8);
    const uint64_t key = uint64_t(ctx.r27.u32) << 32 | GuestLoad32(ctx.r31.u32 + 4);
    static std::mutex m;
    static std::unordered_map<uint64_t, uint32_t> last;
    const PPCRegister r1 = ctx.r1, r3 = ctx.r3, r4 = ctx.r4;
    ctx.r1.u64 = r1.u32 - 128;
    const uint32_t out = ctx.r1.u32 + 80;
    GuestStore32(out, 0xFFFFFFFF);
    ctx.r5.u64 = out;
    ctx.r6.u64 = 4;
    ctx.r7.u64 = 1;
    __imp__sub_832344C8(ctx, base);
    const uint32_t status = ctx.r3.u32, value = GuestLoad32(out);
    ctx.r1 = r1;
    if (status != 1)
    {
        std::lock_guard lock(m);
        last[key] = value;
        ctx.r3.u64 = value;
        return;
    }
    {
        std::lock_guard lock(m);
        if (auto it = last.find(key); it != last.end())
        {
            ctx.r3.u64 = it->second;
            return;
        }
    }
    ctx.r3 = r3;
    ctx.r4 = r4;
    __imp__sub_832B0AD8(ctx, base);
    std::lock_guard lock(m);
    last[key] = ctx.r3.u32;
}

PPC_FUNC(sub_832B0AD8) { LateQueryWait(ctx, base); }
