#include <windows.h>
#include <runtime.h>
#include <cstdlib>
#include <cstring>
#include <bit>
#include <cstdio>
#include <atomic>

// Conviction debug hooks (SCDA_TRACE_ALLOC=1).
// sub_824B1370: TArray realloc (this, count) -> allocator(this+12)->vtable[1](ptr, count*elemsize, tag).
extern "C" PPC_FUNC(__imp__sub_824B1370);

PPC_FUNC(sub_824B1370)
{
    static const bool trace = getenv("SCDA_TRACE_ALLOC") != nullptr;
    const uint32_t self = ctx.r3.u32, count = ctx.r4.u32, lr = uint32_t(ctx.lr);
    __imp__sub_824B1370(ctx, base);
    if (!trace)
        return;
    const uint32_t data = PPC_LOAD_U32(self + 0), cap = PPC_LOAD_U32(self + 8), alloc = PPC_LOAD_U32(self + 12);
    if (count != 0 && cap != 0 && data < 0x10000)
        RuntimeLog("[alloc] TArray 0x%08X realloc count %u cap %u alloc 0x%08X vt 0x%08X -> NULL (lr 0x%08X)\n",
            self, count, cap, alloc, alloc ? PPC_LOAD_U32(alloc) : 0, lr);
}

// Stack-array block pool (base at 0x836CA9F4): ctor sub_824B02C8 allocates 16 KB, dtor sub_824B0388 frees it.
extern "C" PPC_FUNC(__imp__sub_824B02C8);
extern "C" PPC_FUNC(__imp__sub_824B0388);
PPC_FUNC(sub_824B02C8)
{
    const uint32_t lr = uint32_t(ctx.lr);
    __imp__sub_824B02C8(ctx, base);
    if (getenv("SCDA_TRACE_ALLOC"))
        RuntimeLog("[alloc] block pool ctor -> base 0x%08X (lr 0x%08X)\n", PPC_LOAD_U32(0x836CA9F4), lr);
}
PPC_FUNC(sub_824B0388)
{
    if (getenv("SCDA_TRACE_ALLOC"))
        RuntimeLog("[alloc] block pool DTOR base 0x%08X (lr 0x%08X) host thread %lu\n", PPC_LOAD_U32(0x836CA9F4),
            uint32_t(ctx.lr), GetCurrentThreadId());
    __imp__sub_824B0388(ctx, base);
}

// Game malloc sub_82A89848(size, tag, align?, ...): log NULL returns.
extern "C" PPC_FUNC(__imp__sub_82A89848);
PPC_FUNC(sub_82A89848)
{
    const uint32_t size = ctx.r3.u32, a4 = ctx.r4.u32, a5 = ctx.r5.u32, a6 = ctx.r6.u32, lr = uint32_t(ctx.lr);
    __imp__sub_82A89848(ctx, base);
    static const bool trace = getenv("SCDA_TRACE_ALLOC") != nullptr;
    if (trace && ctx.r3.u32 == 0 && size != 0)
        RuntimeLog("[alloc] malloc(0x%X, 0x%08X, %u, %u) -> NULL (lr 0x%08X)\n", size, a4, a5, a6, lr);
}

// SCDA_TRACE_PHYS=1: physics step sub_831CB208 passes a world vector (gravity?) to sub_832080D8(body, vec3*).
extern "C" PPC_FUNC(__imp__sub_832080D8);
PPC_FUNC(sub_832080D8)
{
    static const bool trace = getenv("SCDA_TRACE_PHYS") != nullptr;
    static int n;
    if (trace && n < 40)
    {
        n++;
        auto f = [&](uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float v; memcpy(&v, &u, 4); return v; };
        RuntimeLog("[phys] body 0x%08X vec (%g %g %g) lr 0x%08X\n", ctx.r3.u32, f(ctx.r4.u32), f(ctx.r4.u32 + 4), f(ctx.r4.u32 + 8),
            uint32_t(ctx.lr));
    }
    __imp__sub_832080D8(ctx, base);
}

// SCDA_TRACE_SETLOC=<guest actor>: log sub_82F1F4C0 (SetLocation?) calls on that actor with the guest call
// chain (back chain at 0(r1), saved LR at -8(caller sp)).
extern "C" PPC_FUNC(__imp__sub_82F1F4C0);
PPC_FUNC(sub_82F1F4C0)
{
    static const uint32_t actor = [] { const char* s = getenv("SCDA_TRACE_SETLOC"); return s ? uint32_t(strtoul(s, nullptr, 16)) : 0u; }();
    static int n;
    const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = uint32_t(ctx.lr), sp0 = ctx.r1.u32;
    const uint32_t before = actor ? PPC_LOAD_U32(actor + 0x124) : 0;
    __imp__sub_82F1F4C0(ctx, base);
    if (actor && n < 60 && PPC_LOAD_U32(actor + 0x124) != before)
    {
        n++;
        auto f = [&](uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float v; memcpy(&v, &u, 4); return v; };
        char chain[256] = {};
        int len = 0;
        uint32_t sp = sp0;
        for (int i = 0; i < 10 && sp > 0x10000 && sp < 0xF0000000u; i++)
        {
            const uint32_t next = PPC_LOAD_U32(sp);
            if (next <= sp || next >= 0xF0000000u)
                break;
            len += snprintf(chain + len, sizeof(chain) - len, " %08X", PPC_LOAD_U32(next - 8));
            sp = next;
        }
        RuntimeLog("[setloc] r3 %08X r4 %08X r5 %08X z %g -> %g lr 0x%08X chain%s\n", r3, r4, r5,
            std::bit_cast<float>(before), f(actor + 0x124), lr, chain);
    }
}

// SCDA_TRACE_GETDATA=1: sub_825283A0(obj, out, size/flags?) returns D3DERR_WASSTILLDRAWING (0x8876086A) while busy.
// Log the first calls per distinct (obj type, lr) and a summary every 2^n calls.
extern "C" PPC_FUNC(__imp__sub_825283A0);
PPC_FUNC(sub_825283A0)
{
    static const bool trace = getenv("SCDA_TRACE_GETDATA") != nullptr;
    const uint32_t obj = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = uint32_t(ctx.lr);
    const uint32_t type = trace ? PPC_LOAD_U32(obj + 4) : 0, flags = trace ? PPC_LOAD_U8(obj + 20) : 0;
    __imp__sub_825283A0(ctx, base);
    if (!trace)
        return;
    static std::atomic<uint64_t> calls;
    static std::atomic<uint64_t> ready;
    const uint64_t n = ++calls;
    if (ctx.r3.u32 == 0 && ready++ < 20)
        RuntimeLog("[getdata] READY #%llu obj 0x%08X fence 0x%08X\n", (unsigned long long)n, obj, PPC_LOAD_U32(obj + 24));
    if (n < 40 || (n & (n - 1)) == 0)
    {
        const uint32_t dev = PPC_LOAD_U32(obj), donePtr = PPC_LOAD_U32(dev + 10896);
        RuntimeLog("[getdata] #%llu obj 0x%08X type %u flags 0x%02X +24 0x%08X r4 0x%08X r5 0x%08X -> 0x%08X lr 0x%08X tid %lu dev 0x%08X cur 0x%08X done@0x%08X=0x%08X ready %llu\n",
            (unsigned long long)n, obj, type, flags, PPC_LOAD_U32(obj + 24), r4, r5, ctx.r3.u32, lr, GetCurrentThreadId(),
            dev, PPC_LOAD_U32(dev + 10908), donePtr, PPC_LOAD_U32(donePtr), (unsigned long long)ready.load());
    }
}
