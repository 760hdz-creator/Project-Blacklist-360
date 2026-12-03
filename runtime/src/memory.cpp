// Virtual and physical memory kernel HLE over the runtime's guest bump allocators.
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <alloc_tracker.h>
#include <runtime.h>

// ---- Memory ----

constexpr uint32_t kMemDecommit = 0x4000, kMemRelease = 0x8000, kMemLargePages = 0x20000000;
constexpr uint32_t kStatusNoMemory = 0xC0000017, kStatusConflictingAddresses = 0xC0000018;

// Who asks the Gear pool for memory: for each page request of the Gear page provider (sub_824CCC40 through XAPI
// VirtualAlloc), walk the guest back chain ([frame] = caller frame, return address at caller frame - 8) and key
// the bytes by the first two return addresses outside Gear (0x824C0000-0x824E0000) and XAPI (0x834E0000-0x834F0000).
// Logged at 300 MB, 600 MB and on demand (GearAttributionDump, first out-of-memory). SCDA_NO_GEAR_STACKS=1: off.
#include <array>
#include <map>
#include <mutex>

// Debug switches, read once (memory calls are hot).
static bool TraceMem() { static const bool on = getenv("SCDA_TRACE_MEM") != nullptr; return on; }
static bool NoLowHeap() { static const bool on = getenv("SCDA_NO_LOW_HEAP") != nullptr; return on; }
static bool AllocAlign64K() { static const bool on = getenv("SCDA_ALLOC_ALIGN64K") != nullptr; return on; }
namespace
{
std::mutex g_gearMutex;
std::map<std::array<uint32_t, 5>, std::pair<uint64_t, uint32_t>> g_gearBy; // first 5 return addresses -> (bytes, count)
uint64_t g_gearTotal = 0;
}

void GearAttributionDump(const char* why)
{
    std::lock_guard lock(g_gearMutex);
    std::vector<std::pair<std::array<uint32_t, 5>, std::pair<uint64_t, uint32_t>>> v(g_gearBy.begin(), g_gearBy.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
    RuntimeLog("[gear] %s: %llu MB requested through the Gear page provider, top callers:\n", why, (unsigned long long)(g_gearTotal >> 20));
    for (size_t i = 0; i < v.size() && i < 15; i++)
        RuntimeLog("[gear]   %08X <- %08X <- %08X <- %08X <- %08X: %llu MB in %u requests\n", v[i].first[0], v[i].first[1],
            v[i].first[2], v[i].first[3], v[i].first[4], (unsigned long long)(v[i].second.first >> 20), v[i].second.second);
}

static void GearAttribute(uint32_t r1, uint32_t size)
{
    static const bool off = getenv("SCDA_NO_GEAR_STACKS") != nullptr;
    if (off)
        return;
    std::array<uint32_t, 5> found{};
    uint32_t n = 0, f = r1;
    for (int depth = 0; depth < 32 && n < 5; depth++)
    {
        if (f < 0x10000000 || f >= 0x80000000)
            break;
        const uint32_t prev = GuestLoad32(f);
        if (prev <= f || prev >= 0x80000000)
            break;
        const uint32_t ret = GuestLoad32(prev - 8);
        const bool gear = ret >= 0x824C0000 && ret < 0x824E0000, xapi = ret >= 0x834E0000 && ret < 0x834F0000;
        if (ret >= 0x82000000 && ret < 0x84200000 && !gear && !xapi)
            found[n++] = ret;
        f = prev;
    }
    std::lock_guard lock(g_gearMutex);
    auto& e = g_gearBy[found];
    e.first += size;
    e.second++;
    const uint64_t before = g_gearTotal;
    g_gearTotal += size;
    for (uint64_t mark : { 300ull << 20, 600ull << 20 })
        if (before < mark && g_gearTotal >= mark)
        {
            g_gearMutex.unlock();
            GearAttributionDump(mark == (300ull << 20) ? "300 MB" : "600 MB");
            g_gearMutex.lock();
        }
}

// For logs: the word at r1+88 (through the XAPI wrappers, their caller's lr). 0 when r1 is not a guest stack
// address (unit tests call the imports with r1 = 0, and guest page 0 is unmapped).
static uint32_t StackWord88(const PPCContext& ctx) { return ctx.r1.u32 >= 0x10000 ? GuestLoad32(ctx.r1.u32 + 88) : 0; }

// NtAllocateVirtualMemory(u32* BaseAddress, u32* RegionSize, AllocationType, Protect, ...)
// Guest memory is committed host-side up front, so reserve/commit only differ in bookkeeping.
SCDA_IMPORT(NtAllocateVirtualMemory)
{
    uint32_t pBase = ctx.r3.u32, pSize = ctx.r4.u32;
    // MEM_LARGE_PAGES allocations use 64 KB pages; sizes and bases round to the page size.
    uint32_t page = (ctx.r5.u32 & kMemLargePages) ? 0x10000 : 0x1000;
    uint32_t want = GuestLoad32(pBase), size = (GuestLoad32(pSize) + page - 1) & ~(page - 1);
    uint32_t addr;
    if (want)
    {
        // Commit inside an existing reservation. Anywhere else would overlap other allocations.
        addr = want & ~(page - 1);
        if (!GuestAllocations().SizeOf(addr))
        {
            static int n = 0;
            if (n++ < 40)
                RuntimeLog("[mem] NtAllocateVirtualMemory at 0x%08X size 0x%X type 0x%X refused (not inside an allocation) lr 0x%08X r1+88 0x%08X\n",
                    want, GuestLoad32(pSize), ctx.r5.u32, uint32_t(ctx.lr), StackWord88(ctx));
            ctx.r3.u64 = kStatusConflictingAddresses;
            return;
        }
    }
    // SCDA_TITLE_MEM_MB=<n>: console-like budget, new allocations fail once the title's live allocations
    // would pass n MB (a 360 has 512 MB; Blacklist grows its pools until allocation fails).
    else if (static const uint64_t budget = getenv("SCDA_TITLE_MEM_MB") ? uint64_t(atoi(getenv("SCDA_TITLE_MEM_MB"))) << 20 : 0;
             budget && GuestTitleAllocatedBytes() + size > budget)
    {
        static int n = 0;
        if (n++ < 20 || !(n & 1023))
            RuntimeLog("[mem] title budget: NtAllocateVirtualMemory 0x%X refused (%llu MB live) lr 0x%08X (#%d)\n", size,
                (unsigned long long)(GuestTitleAllocatedBytes() >> 20), uint32_t(ctx.lr), n);
        ctx.r3.u64 = kStatusNoMemory;
        return;
    }
    // Tag: the guest caller; through XAPI VirtualAlloc (sub_834E3F00, frame 96) its caller's lr at r1+88.
    else if ((GuestAllocTag(uint32_t(ctx.lr) == 0x834E3F24 ? GuestLoad32(ctx.r1.u32 + 88) : uint32_t(ctx.lr)),
                 // Page-aligned (4 KB, 64 KB for large pages) like the 360 kernel / Xenia: a 64 KB alignment for
                 // every request made Blacklist's thousands of 4 KB reservations waste ~60 KB each (campaign
                 // load 250 -> 688 MB, hub load out of memory). SCDA_ALLOC_ALIGN64K=1: old behaviour.
                 // 4 KB pages from the low heap (Xenia layout); SCDA_NO_LOW_HEAP=1: all from the main heap (old).
                 !(addr = page == 0x1000 && !NoLowHeap() ? GuestAllocVirtualLow(size, page)
                                                                       : GuestAllocVirtual(size, AllocAlign64K() ? 0x10000 : page))))
    {
        ctx.r3.u64 = kStatusNoMemory;
        return;
    }
    if (!want && uint32_t(ctx.lr) == 0x834E3F24 && GuestLoad32(ctx.r1.u32 + 88) == 0x824CCC8C)
        GearAttribute(ctx.r1.u32, size);
    GuestStore32(pBase, addr);
    GuestStore32(pSize, size);
    if (TraceMem())
        RuntimeLog("[mem] alloc want 0x%08X size 0x%X type 0x%X -> 0x%08X\n", want, size, ctx.r5.u32, addr);
    ctx.r3.u64 = 0;
}

// Back to the heap the range came from (service allocations are never freed).
static void FreeGuestRange(uint32_t base, uint32_t size)
{
    if (base >= 0x10000000 && base < 0x7F000000)
        GuestFreeVirtual(base, size);
    else if (base >= 0xA0000000 && base < 0xC0000000)
        GuestFreePhysical(base, size);
}

// NtFreeVirtualMemory(u32* BaseAddress, u32* RegionSize, FreeType). Freed and decommitted pages
// are zeroed now: the next commit must return zero-filled memory (the game's heap relies on it).
SCDA_IMPORT(NtFreeVirtualMemory)
{
    uint32_t start = GuestLoad32(ctx.r3.u32), size = GuestLoad32(ctx.r4.u32), type = ctx.r5.u32;
    uint32_t allocBase = GuestAllocations().BaseOf(start), allocSize = GuestAllocations().SizeOf(start);
    // First calls (and every failure, capped): type, range, caller (through XAPI VirtualFree its caller's lr).
    static int freeLogged = 0, failLogged = 0;
    if (freeLogged++ < 40 || ((!allocBase || ((type & kMemRelease) && start != allocBase)) && failLogged++ < 40))
        RuntimeLog("[mem] NtFreeVirtualMemory 0x%08X size 0x%X type 0x%X (alloc 0x%08X size 0x%X) lr 0x%08X r1+88 0x%08X\n", start, size,
            type, allocBase, allocSize, uint32_t(ctx.lr), StackWord88(ctx));
    if (!allocBase)
    {
        ctx.r3.u64 = 0xC000009F; // STATUS_FREE_VM_NOT_AT_BASE (not inside any allocation)
        return;
    }
    uint32_t region = start & ~0xFFFu, end;
    if (type & kMemRelease)
    {
        if (start != allocBase)
        {
            ctx.r3.u64 = 0xC000009F; // STATUS_FREE_VM_NOT_AT_BASE
            return;
        }
        end = allocBase + allocSize;
        GuestAllocations().Remove(allocBase);
    }
    else
    {
        // Size 0 = to the end of the allocation; never past it.
        uint64_t want = size ? (uint64_t(start) + size + 0xFFF) & ~0xFFFull : uint64_t(allocBase) + allocSize;
        end = uint32_t(want < uint64_t(allocBase) + allocSize ? want : uint64_t(allocBase) + allocSize);
    }
    if (TraceMem())
        RuntimeLog("[mem] free 0x%08X-0x%08X type 0x%X\n", region, end, type);
    if (type & (kMemRelease | kMemDecommit))
        memset(GuestPtr(region), 0, end - region);
    if (type & kMemRelease)
        FreeGuestRange(allocBase, allocSize);
    GuestStore32(ctx.r3.u32, region);
    GuestStore32(ctx.r4.u32, end - region);
    ctx.r3.u64 = 0;
}

// NtQueryVirtualMemory(BaseAddress, X_MEMORY_BASIC_INFORMATION*): 7 big-endian u32 (Xenia layout) BaseAddress,
// AllocationBase, AllocationProtect, RegionSize, State, Protect, Type. Blacklist's Gear allocator (dlmalloc, munmap
// sub_824CD278 through the page provider's query sub_824CCEA0) frees a large mmapped block only when the query says
// base == allocation base == the block, committed, region size <= block size. The stub failed, so every large block
// freed (PersistData load buffers, ~600 KB each) kept its pages: Gear held ~566 MB for 145 MB live in mission 1.
// Regions: an allocation from the queried page to its end, committed (decommitted pages are not tracked; they are
// zeroed and recommitted in place). Outside any allocation: one free page. SCDA_NO_QUERY_VM=1: the old failing stub.
SCDA_IMPORT(NtQueryVirtualMemory)
{
    static const bool old = getenv("SCDA_NO_QUERY_VM") != nullptr;
    const uint32_t addr = ctx.r3.u32, info = ctx.r4.u32;
    if (old || !info)
    {
        ctx.r3.u64 = 0xC000000D; // STATUS_INVALID_PARAMETER
        return;
    }
    constexpr uint32_t kMemCommit = 0x1000, kMemFree = 0x10000, kMemPrivate = 0x20000, kPageReadWrite = 0x04;
    const uint32_t page = addr & ~0xFFFu;
    const uint32_t allocBase = GuestAllocations().BaseOf(addr), allocSize = GuestAllocations().SizeOf(addr);
    const bool used = allocSize != 0;
    GuestStore32(info + 0, page);
    GuestStore32(info + 4, used ? allocBase : 0);
    GuestStore32(info + 8, used ? kPageReadWrite : 0);
    GuestStore32(info + 12, used ? allocBase + allocSize - page : 0x1000);
    GuestStore32(info + 16, used ? kMemCommit : kMemFree);
    GuestStore32(info + 20, used ? kPageReadWrite : 0);
    GuestStore32(info + 24, used ? kMemPrivate : 0);
    static int logged = 0;
    if (logged++ < 8)
        RuntimeLog("[mem] NtQueryVirtualMemory 0x%08X -> base 0x%08X size 0x%X %s lr 0x%08X\n", addr, allocBase,
            used ? allocBase + allocSize - page : 0x1000, used ? "commit" : "free", uint32_t(ctx.lr));
    ctx.r3.u64 = 0;
}

// MmAllocatePhysicalMemoryEx(Flags, Size, Protect, MinAddress, MaxAddress, Alignment)
SCDA_IMPORT(MmAllocatePhysicalMemoryEx)
{
    uint32_t size = ctx.r4.u32, align = ctx.r8.u32 ? ctx.r8.u32 : 0x1000;
    ctx.r3.u64 = GuestAllocPhysical(size, align);
    if (!ctx.r3.u32)
    {
        static int n = 0;
        if (n++ < 20)
            RuntimeLog("[mem] MmAllocatePhysicalMemoryEx(size 0x%X, protect 0x%X, align 0x%X) failed, lr 0x%08X\n",
                size, ctx.r7.u32, align, uint32_t(ctx.lr));
    }
}

// MmFreePhysicalMemory(Type, BaseAddress): only an allocation's own base frees it.
SCDA_IMPORT(MmFreePhysicalMemory)
{
    uint32_t addr = ctx.r4.u32;
    if (GuestAllocations().BaseOf(addr) != addr)
        return;
    uint32_t size = GuestAllocations().SizeOf(addr);
    GuestAllocations().Remove(addr);
    FreeGuestRange(addr, size);
}

// MmQueryAllocationSize(BaseAddress): size of the allocation holding the address.
SCDA_IMPORT(MmQueryAllocationSize) { ctx.r3.u64 = GuestAllocations().SizeOf(ctx.r3.u32); }
SCDA_IMPORT(MmGetPhysicalAddress) { ctx.r3.u64 = ctx.r3.u32 & 0x1FFFFFFF; }
// MmMapIoSpace(Type, PhysicalAddress, Size, Protect) -> virtual address. Blacklist's XMA layer maps each
// XMA context (MmGetPhysicalAddress of the context) for an uncached view it reads the decoder state through
// (voice +92). Physical memory is the 0xA0000000 view here; the stub returned 0, so the audio engine read
// its context state from low memory.
SCDA_IMPORT(MmMapIoSpace) { ctx.r3.u64 = 0xA0000000u | (ctx.r4.u32 & 0x1FFFFFFF); }
SCDA_IMPORT(MmQueryAddressProtect) { ctx.r3.u64 = PAGE_READWRITE; }

// MmQueryStatistics(MM_STATISTICS*): 26 big-endian u32, Length (104) first. The title's
// GlobalMemoryStatus (821E2DB0) reads total/available physical pages and title virtual bytes.
SCDA_IMPORT(MmQueryStatistics)
{
    uint32_t s = ctx.r3.u32;
    if (!s || GuestLoad32(s) != 104)
    {
        ctx.r3.u64 = 0xC000000D; // STATUS_INVALID_PARAMETER
        return;
    }
    // 512 MB console, 32 MB kept by the kernel; the image and every title allocation count as used.
    constexpr uint32_t kTotalPages = 0x20000, kKernelPages = 0x2000, kImagePages = 0x1300;
    uint32_t used = kKernelPages + kImagePages + GuestTitleAllocatedBytes() / 0x1000;
    uint32_t avail = used < kTotalPages ? kTotalPages - used : 0;
    for (uint32_t i = 1; i < 26; i++)
        GuestStore32(s + i * 4, 0);
    GuestStore32(s + 4, kTotalPages);
    GuestStore32(s + 8, kKernelPages);
    GuestStore32(s + 12, avail);
    // Title total virtual bytes: reserved + what physical memory is left, so total - reserved (the free virtual
    // memory GlobalMemoryStatus reports) is the free RAM of a 512 MB console. Xenia's constant 0x2FFE0000
    // (768 MB) made Blacklist size its Gear pool to 768 MB - reserved: +515 MB at the campaign load, 860 MB live,
    // the hub load then ran the 1 GB heap out. SCDA_TITLE_VIRTUAL_XENIA=1: the constant (old).
    static const bool xeniaTotal = getenv("SCDA_TITLE_VIRTUAL_XENIA") != nullptr;
    GuestStore32(s + 16, xeniaTotal ? 0x2FFE0000u : uint32_t(std::min<uint64_t>(GuestTitleAllocatedBytes() + uint64_t(avail) * 0x1000, 0x2FFE0000u)));
    GuestStore32(s + 20, GuestTitleAllocatedBytes()); // title reserved virtual bytes
    GuestStore32(s + 24, kTotalPages - kKernelPages - avail);
    GuestStore32(s + 36, kImagePages);
    GuestStore32(s + 100, kTotalPages - 1);           // highest physical page
    if (TraceMem())
        RuntimeLog("[mem] statistics used %u avail %u pages\n", used, avail);
    ctx.r3.u64 = 0;
}


// MmCreateKernelStack(StackSize, Unknown) -> top of a new stack (Xenia: allocate, return base + size).
// Blacklist creates its own stacks this way at boot; the logging stub returned 0 and the game dereferenced it
// (sub_834ED760, guest 0x128).
SCDA_IMPORT(MmCreateKernelStack)
{
    uint32_t size = (ctx.r3.u32 + 0xFFF) & ~0xFFFu;
    if (!size)
        size = 0x10000;
    GuestAllocTag(0x53544B00); // 'STK'
    uint32_t stack = GuestAllocVirtual(size, (ctx.r3.u32 & 0xF000) ? 0x1000 : 0x10000);
    ctx.r3.u64 = stack ? stack + size : 0;
}

// MmDeleteKernelStack(StackBase (top), StackLimit (bottom))
SCDA_IMPORT(MmDeleteKernelStack)
{
    uint32_t top = ctx.r3.u32, bottom = ctx.r4.u32;
    if (top > bottom && bottom)
        GuestFreeVirtual(bottom, top - bottom);
    ctx.r3.u64 = 0;
}
