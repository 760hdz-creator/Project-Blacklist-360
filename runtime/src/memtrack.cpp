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
    uint32_t chain; // index into g_chains
};

struct ChainStat
{
    Chain chain;
    uint32_t tag;
    uint64_t live = 0, peak = 0, total = 0;
    uint32_t blocks = 0;
};

std::mutex g_mutex;
std::unordered_map<uint32_t, Block> g_blocks;            // guest pointer -> block
std::unordered_map<Chain, uint32_t, ChainHash> g_chainIx; // chain -> index
std::vector<ChainStat> g_chains;
std::unordered_map<uint32_t, uint64_t> g_tagLive;
uint64_t g_live = 0, g_peak = 0;
size_t g_nextMark = 0;
ULONGLONG g_start = 0, g_lastReport = 0;
constexpr uint64_t kMarksMB[] = { 256, 384, 512, 768, 1024 };

bool Enabled()
{
    static const bool on = getenv("SCDA_MEMTRACK") != nullptr;
    return on;
}

// Return addresses inside the GMalloc wrappers (sub_82722108..827223E8) and the allocator itself are skipped.
bool Wrapper(uint32_t ret) { return (ret >= 0x82722000 && ret < 0x82722400) || (ret >= 0x8275DF00 && ret < 0x8275EB00); }

Chain CallerChain(PPCContext& ctx)
{
    Chain c{};
    size_t n = 0;
    if (!Wrapper(uint32_t(ctx.lr)))
        c[n++] = uint32_t(ctx.lr);
    uint32_t f = ctx.r1.u32;
    for (int depth = 0; depth < 12 && n < 3; depth++)
    {
        if (f < 0x10000000 || f >= 0x80000000)
            break;
        const uint32_t prev = GuestLoad32(f);
        if (prev <= f || prev >= 0x80000000)
            break;
        const uint32_t ret = GuestLoad32(prev - 8);
        if (ret < 0x82000000 || ret >= 0x84200000)
            break;
        if (!Wrapper(ret))
            c[n++] = ret;
        f = prev;
    }
    return c;
}

thread_local int t_depth; // > 0 inside a hooked allocator call

// The report text, built under the lock and logged after it (RuntimeLog may feed other hooks).
std::string Report(const char* head, size_t topN)
{
    char buf[256];
    std::string s;
    snprintf(buf, sizeof(buf), "[memtrack] %s: live %llu MB peak %llu MB blocks %zu | tags", head,
        (unsigned long long)(g_live >> 20), (unsigned long long)(g_peak >> 20), g_blocks.size());
    s += buf;
    std::vector<std::pair<uint32_t, uint64_t>> tags(g_tagLive.begin(), g_tagLive.end());
    std::sort(tags.begin(), tags.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (size_t i = 0; i < tags.size() && i < 8; i++)
    {
        snprintf(buf, sizeof(buf), " %u:%llu", tags[i].first, (unsigned long long)(tags[i].second >> 20));
        s += buf;
    }
    s += "\n";
    std::vector<const ChainStat*> v;
    v.reserve(g_chains.size());
    for (auto& c : g_chains)
        v.push_back(&c);
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->live > b->live; });
    for (size_t i = 0; i < v.size() && i < topN && v[i]->live >= (256u << 10); i++)
    {
        snprintf(buf, sizeof(buf), "[memtrack]   %08X <- %08X <- %08X tag %u: live %.1f MB peak %.1f MB total %.1f MB blocks %u\n",
            v[i]->chain[0], v[i]->chain[1], v[i]->chain[2], v[i]->tag, v[i]->live / 1048576.0, v[i]->peak / 1048576.0,
            v[i]->total / 1048576.0, v[i]->blocks);
        s += buf;
    }
    // Churn: the chains that allocated the most in total (freed blocks the heap may not have reused).
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->total > b->total; });
    for (size_t i = 0; i < v.size() && i < topN / 2 + 1 && v[i]->total >= (1u << 20); i++)
    {
        snprintf(buf, sizeof(buf), "[memtrack] + %08X <- %08X <- %08X tag %u: live %.1f MB peak %.1f MB total %.1f MB blocks %u\n",
            v[i]->chain[0], v[i]->chain[1], v[i]->chain[2], v[i]->tag, v[i]->live / 1048576.0, v[i]->peak / 1048576.0,
            v[i]->total / 1048576.0, v[i]->blocks);
        s += buf;
    }
    return s;
}

// After an add or remove: periodic report (20 s) and threshold reports. Returns text to log, or empty.
std::string Tick()
{
    const ULONGLONG now = GetTickCount64();
    if (!g_start)
        g_start = g_lastReport = now;
    char head[64];
    if (g_nextMark < std::size(kMarksMB) && g_live >= (kMarksMB[g_nextMark] << 20))
    {
        snprintf(head, sizeof(head), "crossed %llu MB at %.0f s", (unsigned long long)kMarksMB[g_nextMark], (now - g_start) / 1000.0);
        g_nextMark++;
        g_lastReport = now;
        return Report(head, 25);
    }
    if (now - g_lastReport >= 20000)
    {
        g_lastReport = now;
        snprintf(head, sizeof(head), "%.0f s", (now - g_start) / 1000.0);
        return Report(head, 8);
    }
    return {};
}

std::string Add(uint32_t ptr, uint32_t size, uint32_t tag, const Chain& chain)
{
    std::lock_guard lock(g_mutex);
    auto [it, fresh] = g_chainIx.try_emplace(chain, uint32_t(g_chains.size()));
    if (fresh)
        g_chains.push_back({ chain, tag });
    ChainStat& c = g_chains[it->second];
    if (auto old = g_blocks.find(ptr); old != g_blocks.end()) // reused without a free we saw
    {
        ChainStat& o = g_chains[old->second.chain];
        o.live -= old->second.size, o.blocks--;
        g_tagLive[old->second.tag] -= old->second.size;
        g_live -= old->second.size;
    }
    g_blocks[ptr] = { size, tag, it->second };
    c.live += size, c.total += size, c.blocks++;
    c.peak = std::max(c.peak, c.live);
    g_tagLive[tag] += size;
    g_live += size;
    g_peak = std::max(g_peak, g_live);
    return Tick();
}

std::string Remove(uint32_t ptr)
{
    std::lock_guard lock(g_mutex);
    auto it = g_blocks.find(ptr);
    if (it == g_blocks.end())
        return {};
    ChainStat& c = g_chains[it->second.chain];
    c.live -= it->second.size, c.blocks--;
    g_tagLive[it->second.tag] -= it->second.size;
    g_live -= it->second.size;
    g_blocks.erase(it);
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
    const Chain chain = CallerChain(ctx);
    t_depth++;
    __imp__sub_8275E178(ctx, base);
    t_depth--;
    if (ctx.r3.u32)
        Log(Add(ctx.r3.u32, size, tag, chain));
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
        Log(Remove(ptr));
}

// realloc(this, ptr, size, 0, align, tag, ...)
PPC_FUNC(sub_8275E3C0)
{
    if (!Enabled() || t_depth)
        return __imp__sub_8275E3C0(ctx, base);
    const uint32_t old = ctx.r4.u32, size = ctx.r5.u32, tag = ctx.r8.u32;
    const Chain chain = CallerChain(ctx);
    t_depth++;
    __imp__sub_8275E3C0(ctx, base);
    t_depth--;
    if (old)
        Log(Remove(old));
    if (ctx.r3.u32 && size)
        Log(Add(ctx.r3.u32, size, tag, chain));
}
