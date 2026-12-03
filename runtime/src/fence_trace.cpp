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
// Blocking occlusion result wait (GetData loop), called by sub_832B1DE8 / sub_832B1EA0.
PPC_FUNC(sub_832B0AD8) { Timed<1>("querywait", ctx, base, __imp__sub_832B0AD8); }
