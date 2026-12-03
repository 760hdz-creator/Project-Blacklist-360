// Memory budget tracker (SCDA_MEMTRACK=1): who holds the game's heap memory, over time.
//
// Every engine heap allocation ends in one allocator object (0x83E11C14, "Gear::MemAllocSmall..."; sub_8275EA08
// puts it in all 73 tag slots of 0x83F99890), vtable 0x8206423C:
//   +0 sub_8275E178(this, size, 0, align, tag, ...)      malloc (tag = memory category)
//   +4 sub_8275E3C0(this, ptr, size, 0, align, tag, ...)  realloc
//   +8 sub_8275E5D8(this, ptr)                           free
// reached through the GMalloc wrappers sub_82722108 / 82722180 / 82722278 / 827221E8 / 82722330, the GMalloc proxy
// (vtable 0x820ADA30) or the object directly. Only the outermost hooked call on a thread counts (realloc may
// call malloc/free inside). Each live block is keyed by its caller chain: the first three return addresses up the
// guest back chain ([r1] = caller frame, its return address at [frame] - 8) outside the wrappers, so operator new
// style wrappers still show who called them. Logged lines (tools/memtrack_report.py names the addresses):
//   [memtrack] T s: live X MB peak Y MB blocks N | tag live MB ... | top live callers ...    every 20 s
//   [memtrack] crossed M MB at T s: ...                                                      at 256/384/512/768/1024 MB
// A real Xbox 360 has 512 MB for everything. Off (default): the hooks only call through.
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <runtime.h>

extern "C" PPC_FUNC(__imp__sub_8275E178);
extern "C" PPC_FUNC(__imp__sub_8275E3C0);
extern "C" PPC_FUNC(__imp__sub_8275E5D8);

namespace
{
using Chain = std::array<uint32_t, 3>;

struct ChainHash
{
    size_t operator()(const Chain& c) const { return (size_t(c[0]) * 0x9E3779B1u) ^ (size_t(c[1]) << 16) ^ c[2]; }
};

struct Block
{
    uint32_t size;
    uint32_t tag;
    uint32_t chain; // index into chains
};

struct ChainStat
{
    Chain chain;
    uint32_t tag;
    uint64_t live = 0, peak = 0, total = 0;
    uint32_t blocks = 0;
};

constexpr uint64_t kMarksMB[] = { 256, 384, 512, 768, 1024 };

// One tracked allocator level: the engine heap ([memtrack]) or the Gear manager ([geartrack]).
struct Tracker
{
    const char* prefix;
    bool (*skip)(uint32_t ret); // return addresses left out of caller chains (the allocator's own wrappers)
    std::mutex mutex;
    std::unordered_map<uint32_t, Block> blocks;           // guest pointer -> block
    std::unordered_map<Chain, uint32_t, ChainHash> chainIx; // chain -> index
    std::vector<ChainStat> chains;
    std::unordered_map<uint32_t, uint64_t> tagLive;
    uint64_t live = 0, peak = 0;
    size_t nextMark = 0;
    ULONGLONG start = 0, lastReport = 0;

    Chain CallerChain(PPCContext& ctx);
    std::string Report(const char* head, size_t topN);
    std::string Tick();
    std::string Add(uint32_t ptr, uint32_t size, uint32_t tag, const Chain& chain);
    std::string Remove(uint32_t ptr);
};

// Return addresses inside the GMalloc wrappers (sub_82722108..827223E8) and the allocator itself are skipped.
bool HeapWrapper(uint32_t ret) { return (ret >= 0x82722000 && ret < 0x82722400) || (ret >= 0x8275DF00 && ret < 0x8275EB00); }
// Gear's own code (page map, manager, allocators): 0x824C0000-0x824E0000. The heap stays visible (8275Exxx = via heap).
bool GearInternal(uint32_t ret) { return ret >= 0x824C0000 && ret < 0x824E0000; }

Tracker g_heap{ "[memtrack]", HeapWrapper };
Tracker g_gear{ "[geartrack]", GearInternal };

bool Enabled()
{
    static const bool on = getenv("SCDA_MEMTRACK") != nullptr;
    return on;
}

bool GearEnabled()
{
    static const bool on = getenv("SCDA_GEARTRACK") != nullptr;
    return on;
}

Chain Tracker::CallerChain(PPCContext& ctx)
{
    Chain c{};
    size_t n = 0;
    if (!skip(uint32_t(ctx.lr)))
        c[n++] = uint32_t(ctx.lr);
    uint32_t f = ctx.r1.u32;
    for (int depth = 0; depth < 16 && n < 3; depth++)
    {
        if (f < 0x10000000 || f >= 0x80000000)
            break;
        const uint32_t prev = GuestLoad32(f);
        if (prev <= f || prev >= 0x80000000)
            break;
        const uint32_t ret = GuestLoad32(prev - 8);
        if (ret < 0x82000000 || ret >= 0x84200000)
            break;
        if (!skip(ret))
            c[n++] = ret;
        f = prev;
    }
    return c;
}

thread_local int t_depth;     // > 0 inside a hooked heap call
thread_local int t_gearDepth; // > 0 inside a hooked Gear manager call

// The report text, built under the lock and logged after it (RuntimeLog may feed other hooks).
std::string Tracker::Report(const char* head, size_t topN)
{
    char buf[256];
    std::string s;
    snprintf(buf, sizeof(buf), "%s %s: live %llu MB peak %llu MB blocks %zu | tags", prefix, head,
        (unsigned long long)(live >> 20), (unsigned long long)(peak >> 20), blocks.size());
    s += buf;
    std::vector<std::pair<uint32_t, uint64_t>> tags(tagLive.begin(), tagLive.end());
    std::sort(tags.begin(), tags.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (size_t i = 0; i < tags.size() && i < 8; i++)
    {
        snprintf(buf, sizeof(buf), tags[i].first > 0xFFFF ? " %08X:%llu" : " %u:%llu", tags[i].first, (unsigned long long)(tags[i].second >> 20));
        s += buf;
    }
    s += "\n";
    std::vector<const ChainStat*> v;
    v.reserve(chains.size());
    for (auto& c : chains)
        v.push_back(&c);
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->live > b->live; });
    for (size_t i = 0; i < v.size() && i < topN && v[i]->live >= (256u << 10); i++)
    {
        snprintf(buf, sizeof(buf), "%s   %08X <- %08X <- %08X tag %u: live %.1f MB peak %.1f MB total %.1f MB blocks %u\n", prefix,
            v[i]->chain[0], v[i]->chain[1], v[i]->chain[2], v[i]->tag, v[i]->live / 1048576.0, v[i]->peak / 1048576.0,
            v[i]->total / 1048576.0, v[i]->blocks);
        s += buf;
    }
    // Churn: the chains that allocated the most in total (freed blocks the allocator may not have reused).
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->total > b->total; });
    for (size_t i = 0; i < v.size() && i < topN / 2 + 1 && v[i]->total >= (1u << 20); i++)
    {
        snprintf(buf, sizeof(buf), "%s + %08X <- %08X <- %08X tag %u: live %.1f MB peak %.1f MB total %.1f MB blocks %u\n", prefix,
            v[i]->chain[0], v[i]->chain[1], v[i]->chain[2], v[i]->tag, v[i]->live / 1048576.0, v[i]->peak / 1048576.0,
            v[i]->total / 1048576.0, v[i]->blocks);
        s += buf;
    }
    return s;
}

// After an add or remove: periodic report (20 s) and threshold reports. Returns text to log, or empty.
std::string Tracker::Tick()
{
    const ULONGLONG now = GetTickCount64();
    if (!start)
        start = lastReport = now;
    char head[64];
    if (nextMark < std::size(kMarksMB) && live >= (kMarksMB[nextMark] << 20))
    {
        snprintf(head, sizeof(head), "crossed %llu MB at %.0f s", (unsigned long long)kMarksMB[nextMark], (now - start) / 1000.0);
        nextMark++;
        lastReport = now;
        return Report(head, 25);
    }
    if (now - lastReport >= 20000)
    {
        lastReport = now;
        snprintf(head, sizeof(head), "%.0f s", (now - start) / 1000.0);
        return Report(head, 8);
    }
    return {};
}

std::string Tracker::Add(uint32_t ptr, uint32_t size, uint32_t tag, const Chain& chain)
{
    std::lock_guard lock(mutex);
    auto [it, fresh] = chainIx.try_emplace(chain, uint32_t(chains.size()));
    if (fresh)
        chains.push_back({ chain, tag });
    ChainStat& c = chains[it->second];
    if (auto old = blocks.find(ptr); old != blocks.end()) // reused without a free we saw
    {
        ChainStat& o = chains[old->second.chain];
        o.live -= old->second.size, o.blocks--;
        tagLive[old->second.tag] -= old->second.size;
        live -= old->second.size;
    }
    blocks[ptr] = { size, tag, it->second };
    c.live += size, c.total += size, c.blocks++;
    c.peak = std::max(c.peak, c.live);
    tagLive[tag] += size;
    live += size;
    peak = std::max(peak, live);
    return Tick();
}

std::string Tracker::Remove(uint32_t ptr)
{
    std::lock_guard lock(mutex);
    auto it = blocks.find(ptr);
    if (it == blocks.end())
        return {};
    ChainStat& c = chains[it->second.chain];
    c.live -= it->second.size, c.blocks--;
    tagLive[it->second.tag] -= it->second.size;
    live -= it->second.size;
    blocks.erase(it);
    return Tick();
}

void Log(const std::string& s)
{
    if (!s.empty())
        RuntimeLog("%s", s.c_str());
}
} // namespace

// malloc(this, size, 0, align, tag, ...)
PPC_FUNC(sub_8275E178)
{
    if (!Enabled() || t_depth)
        return __imp__sub_8275E178(ctx, base);
    const uint32_t size = ctx.r4.u32, tag = ctx.r7.u32;
    const Chain chain = g_heap.CallerChain(ctx);
    t_depth++;
    __imp__sub_8275E178(ctx, base);
    t_depth--;
    if (ctx.r3.u32)
        Log(g_heap.Add(ctx.r3.u32, size, tag, chain));
}

// free(this, ptr)
PPC_FUNC(sub_8275E5D8)
{
    if (!Enabled() || t_depth)
        return __imp__sub_8275E5D8(ctx, base);
    const uint32_t ptr = ctx.r4.u32;
    t_depth++;
    __imp__sub_8275E5D8(ctx, base);
    t_depth--;
    if (ptr)
        Log(g_heap.Remove(ptr));
}

// realloc(this, ptr, size, 0, align, tag, ...)
PPC_FUNC(sub_8275E3C0)
{
    if (!Enabled() || t_depth)
        return __imp__sub_8275E3C0(ctx, base);
    const uint32_t old = ctx.r4.u32, size = ctx.r5.u32, tag = ctx.r8.u32;
    const Chain chain = g_heap.CallerChain(ctx);
    t_depth++;
    __imp__sub_8275E3C0(ctx, base);
    t_depth--;
    if (old)
        Log(g_heap.Remove(old));
    if (ctx.r3.u32 && size)
        Log(g_heap.Add(ctx.r3.u32, size, tag, chain));
}

// ---- Gear manager level (SCDA_GEARTRACK=1) ----
// Every Gear allocation goes through the manager object at [[0x841011C4]] (Gear free sub_824DACA0 / malloc callers
// such as sub_8275E0F0 load it and call its vtable). Vtable 0x823E7CB0 (the real manager) and 0x823E7C70 (a wrapper
// that forwards to the object at this+8 with the same registers):
//   +8  malloc(mgr, heap, size, align?, allocator, ...) -> allocator->vt+8   (sub_824DB208 / wrapper sub_824DB940)
//   +20 free(mgr, heap, ptr, allocator)                -> allocator->vt+20  (sub_824DB258 / wrapper sub_824DBE80)
// Blocks are tagged with the allocator object (r7 / r6), so the report shows which Gear allocator holds memory, and
// keyed by caller chain outside Gear (8275Exxx frames = through the engine heap). The other slots are only counted
// (first calls logged with their registers) to find realloc / size queries.
extern "C" PPC_FUNC(__imp__sub_824DB208);
extern "C" PPC_FUNC(__imp__sub_824DB940);
extern "C" PPC_FUNC(__imp__sub_824DB258);
extern "C" PPC_FUNC(__imp__sub_824DBE80);
extern "C" PPC_FUNC(__imp__sub_824DB1F0);
extern "C" PPC_FUNC(__imp__sub_824DB228);
extern "C" PPC_FUNC(__imp__sub_824DB240);
extern "C" PPC_FUNC(__imp__sub_824DB270);
extern "C" PPC_FUNC(__imp__sub_824DB288);
extern "C" PPC_FUNC(__imp__sub_824DB2A0);

namespace
{
// First sight of each Gear allocator object: its vtable and first 8 slots (identifies the allocator class).
void LogAllocator(uint32_t a)
{
    static std::mutex m;
    static std::unordered_map<uint32_t, bool> seen;
    {
        std::lock_guard lock(m);
        if (!seen.emplace(a, true).second)
            return;
    }
    if (a < 0x10000000 || a >= 0x90000000)
        return;
    const uint32_t vt = GuestLoad32(a);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "[geartrack] allocator %08X vtable %08X:", a, vt);
    if (vt >= 0x82000000 && vt < 0x84200000)
        for (int i = 0; i < 12 && n < 220; i++)
            n += snprintf(buf + n, sizeof(buf) - n, " %08X", GuestLoad32(vt + i * 4));
    RuntimeLog("%s\n", buf);
}

void GearMalloc(PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*))
{
    if (!GearEnabled() || t_gearDepth)
        return real(ctx, base);
    const uint32_t size = ctx.r5.u32, allocator = ctx.r7.u32;
    static int logged;
    if (logged < 12)
    {
        logged++;
        RuntimeLog("[geartrack] malloc r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X lr %08X\n", ctx.r3.u32, ctx.r4.u32,
            ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, uint32_t(ctx.lr));
    }
    const Chain chain = g_gear.CallerChain(ctx);
    t_gearDepth++;
    real(ctx, base);
    t_gearDepth--;
    if (ctx.r3.u32)
        Log(g_gear.Add(ctx.r3.u32, size, allocator, chain));
    LogAllocator(allocator);
}

void GearFree(PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*))
{
    if (!GearEnabled() || t_gearDepth)
        return real(ctx, base);
    const uint32_t ptr = ctx.r5.u32;
    t_gearDepth++;
    real(ctx, base);
    t_gearDepth--;
    if (ptr)
        Log(g_gear.Remove(ptr));
}

void GearOther(PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*), int slot)
{
    if (GearEnabled() && !t_gearDepth)
    {
        static std::atomic<int> counts[12];
        const int n = counts[slot]++;
        if (n < 6 || !(n & (n - 1)) && n >= 1024)
            RuntimeLog("[geartrack] slot +%d call #%d r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X lr %08X\n", slot * 4, n + 1,
                ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, uint32_t(ctx.lr));
    }
    real(ctx, base);
}
} // namespace

PPC_FUNC(sub_824DB208) { GearMalloc(ctx, base, __imp__sub_824DB208); }
PPC_FUNC(sub_824DB940) { GearMalloc(ctx, base, __imp__sub_824DB940); }
PPC_FUNC(sub_824DB258) { GearFree(ctx, base, __imp__sub_824DB258); }
PPC_FUNC(sub_824DBE80) { GearFree(ctx, base, __imp__sub_824DBE80); }
// +4 malloc(mgr, heap, size, allocator) -> allocator->vt+4(allocator, size)
PPC_FUNC(sub_824DB1F0)
{
    if (!GearEnabled() || t_gearDepth)
        return __imp__sub_824DB1F0(ctx, base);
    const uint32_t size = ctx.r5.u32, allocator = ctx.r6.u32;
    const Chain chain = g_gear.CallerChain(ctx);
    t_gearDepth++;
    __imp__sub_824DB1F0(ctx, base);
    t_gearDepth--;
    if (ctx.r3.u32)
        Log(g_gear.Add(ctx.r3.u32, size, allocator, chain));
    LogAllocator(allocator);
}

// +12 realloc(mgr, ptr, size, allocator) and +16 realloc(mgr, ptr, size, align?, allocator)
static void GearRealloc(PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*), uint32_t allocator)
{
    if (!GearEnabled() || t_gearDepth)
        return real(ctx, base);
    const uint32_t old = ctx.r4.u32, size = ctx.r5.u32;
    const Chain chain = g_gear.CallerChain(ctx);
    t_gearDepth++;
    real(ctx, base);
    t_gearDepth--;
    if (old)
        Log(g_gear.Remove(old));
    if (ctx.r3.u32 && size)
        Log(g_gear.Add(ctx.r3.u32, size, allocator, chain));
}
PPC_FUNC(sub_824DB228) { GearRealloc(ctx, base, __imp__sub_824DB228, ctx.r6.u32); }
PPC_FUNC(sub_824DB240) { GearRealloc(ctx, base, __imp__sub_824DB240, ctx.r7.u32); }
PPC_FUNC(sub_824DB270) { GearOther(ctx, base, __imp__sub_824DB270, 6); }
PPC_FUNC(sub_824DB288) { GearOther(ctx, base, __imp__sub_824DB288, 7); }
PPC_FUNC(sub_824DB2A0) { GearOther(ctx, base, __imp__sub_824DB2A0, 8); }
