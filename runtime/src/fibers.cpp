// Guest XAPI fibers on host (Windows) fibers. Blacklist 360 runs work on fibers (ConvertThreadToFiber /
// CreateFiber / SwitchToFiber, linked into the title from XAPI). Guest SwitchToFiber (sub_834ED760, TU3 image)
// saves the non-volatile registers into the current fiber ([KTHREAD+356]), loads the target's and tail-calls
// KeSetCurrentStackPointers to swap r1 and return into the target's saved lr. In recompiled code that cannot
// work: the call chain lives on the host stack, so "returning into the other fiber" would return into this
// fiber's caller with the other fiber's registers (boot: r26 = 0 after the switch, crash in sub_82787F30).
//
// Here every guest fiber gets a host fiber with its own PPCContext, so each fiber's registers simply stay in its
// own context while it is switched out. A fiber's first run loads r1, r14-r31, f14-f31 and lr from the fiber
// struct (as the guest restore half would, CreateFiber filled them in) and calls the guest function at lr.
// Fiber struct offsets (from sub_834ED760): lr +28, r1 +48 (64-bit), r14-r31 +152 (8 each), cr +296,
// f14-f31 +424 (8 each). Vector registers are not loaded: a fresh fiber has no live vector state.
#include <windows.h>
#include <cstdio>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <runtime.h>
#include <perf.h>

namespace
{
struct GuestFiber
{
    LPVOID host = nullptr;
    uint32_t guest = 0;   // fiber struct address
    PPCContext start{};   // first-run context (fresh fibers only)
};

std::mutex g_mutex;
std::unordered_map<uint32_t, GuestFiber*> g_fibers; // guest fiber struct -> host fiber

uint32_t CurrentGuestFiber(const PPCContext& ctx)
{
    const uint32_t kthread = GuestLoad32(ctx.r13.u32 + 256);
    return kthread ? GuestLoad32(kthread + 356) : 0;
}

void WINAPI FiberMain(void* p)
{
    auto* f = (GuestFiber*)p;
    PPCContext ctx = f->start;   // this fiber's own register file from now on
    const uint32_t entry = uint32_t(ctx.lr);
    BL_THREAD_NAME("guest fiber");
    PPCFunc* fn = PPC_LOOKUP_FUNC(g_base, entry);
    if (!fn)
    {
        RuntimeLog("[fiber] 0x%08X: entry 0x%08X is not a known function\n", f->guest, entry);
        return;
    }
    fn(ctx, g_base);
    // An XAPI fiber start routine never returns (the thunk exits the thread). Returning from a host fiber
    // procedure would end the host thread, so park here instead of taking the thread down.
    RuntimeLog("[fiber] 0x%08X: entry 0x%08X returned, parking\n", f->guest, entry);
    for (;;)
        Sleep(INFINITE);
}
} // namespace

extern "C" PPC_FUNC(__imp__sub_834ED760);

// SwitchToFiber(r3 = target fiber struct)
PPC_FUNC(sub_834ED760)
{
    const uint32_t target = ctx.r3.u32;
    const uint32_t current = CurrentGuestFiber(ctx);
    const uint32_t kthread = GuestLoad32(ctx.r13.u32 + 256);
    GuestFiber* cur;
    GuestFiber* tgt;
    {
        std::lock_guard lock(g_mutex);
        GuestFiber*& c = g_fibers[current];
        if (!c)
        {
            c = new GuestFiber;
            c->guest = current;
            c->host = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
        }
        cur = c;
        GuestFiber*& t = g_fibers[target];
        if (!t)
        {
            t = new GuestFiber;
            t->guest = target;
            PPCContext& s = t->start;
            s = ctx;   // r13, fpscr and the rest of this thread's state
            s.lr = PPC_LOAD_U32(target + 28);
            s.r1.u64 = PPC_LOAD_U32(target + 52);  // low word of the 64-bit r1 at +48
            for (int i = 0; i < 18; i++)
            {
                (&s.r14)[i].u64 = PPC_LOAD_U64(target + 152 + 8 * i);
                (&s.f14)[i].u64 = PPC_LOAD_U64(target + 424 + 8 * i);
            }
            s.r3.u64 = target;
            t->host = CreateFiberEx(64 * 1024, 16 * 1024 * 1024, FIBER_FLAG_FLOAT_SWITCH, FiberMain, t);
            static int n = 0;
            if (n++ < 16)
                RuntimeLog("[fiber] new 0x%08X: entry 0x%08X r1 0x%08X (from 0x%08X)\n", target, uint32_t(s.lr),
                    s.r1.u32, current);
        }
        tgt = t;
    }
    {
        static std::atomic<uint64_t> switches{ 0 };
        const uint64_t k = ++switches;
        if (k <= 40 || (k % 10000) == 0)
            RuntimeLog("[fiber] switch #%llu 0x%08X -> 0x%08X lr 0x%08X\n", (unsigned long long)k, current, target,
                uint32_t(ctx.lr));
    }
    if (kthread)
        PPC_STORE_U32(kthread + 356, target);   // as the guest does before switching
    if (tgt == cur || !tgt->host)
        return;
    SwitchToFiber(tgt->host);
    // Back on this fiber: its PPCContext (ctx) still holds its own registers.
}

extern "C" PPC_FUNC(__imp__sub_834E44A0);

// DeleteFiber(r3 = fiber struct). The guest frees the struct and its stack, and the next CreateFiber can hand
// out the same address. The host fiber keyed by that address must go too: otherwise the "new" fiber resumes the
// old one, parked in its old start routine with its old registers (boot: the loader fiber that follows the
// opening cinematic ran the previous task's loop forever, black "Loading data" screen).
PPC_FUNC(sub_834E44A0)
{
    const uint32_t target = ctx.r3.u32;
    const bool self = target == CurrentGuestFiber(ctx);
    if (!self)
    {
        GuestFiber* f = nullptr;
        {
            std::lock_guard lock(g_mutex);
            auto it = g_fibers.find(target);
            if (it != g_fibers.end())
            {
                f = it->second;
                g_fibers.erase(it);
            }
        }
        if (f)
        {
            if (f->host && f->host != GetCurrentFiber())
                DeleteFiber(f->host);
            delete f;
        }
    }
    __imp__sub_834E44A0(ctx, base);   // self: the guest exits the thread, host fiber goes with it
}
