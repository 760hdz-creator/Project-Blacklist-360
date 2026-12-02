#include <windows.h>
#include <alloc_tracker.h>
#include <runtime.h>
#include <thread_context.h>

constexpr uint32_t PCR_SIZE = 0xAB0;
constexpr uint32_t TLS_MIN = 0x100;
// Static TLS from the XEX tls_info header (ThreadTlsTemplate): each thread's TLS pointer ([r13+0]) points at a
// copy of the title's .tls template, as on the console. Blacklist: 0x170 bytes at 0x84108200 (all zero). The
// old fixed 0x100 area was too small for it (writes ran into the TEB) and its [tls+0x10] = -1 seed made
// Blacklist read -1 as an already-created per-thread object (crash at sub_827E8438 on the first boot).
static uint32_t g_tlsTemplate, g_tlsTemplateSize, g_tlsSize = TLS_MIN;

void ThreadTlsTemplate(uint32_t address, uint32_t rawSize, uint32_t dataSize)
{
    g_tlsTemplate = address;
    g_tlsTemplateSize = rawSize < dataSize ? rawSize : dataSize;
    uint32_t need = (dataSize + 0xFF) & ~0xFFu;
    g_tlsSize = need > TLS_MIN ? need : TLS_MIN;
}
constexpr uint32_t TEB_SIZE = 0x2E0;

void InitThreadContext(PPCContext& ctx, uint32_t cpu, uint32_t threadId, uint32_t stackSize, bool service)
{
    if (!stackSize)
        stackSize = kDefaultStackSize;
    stackSize = (stackSize + 0xFFFF) & ~0xFFFFu;
    const uint32_t size = kGuardSize + stackSize + PCR_SIZE + g_tlsSize + TEB_SIZE;
    uint32_t block = service ? GuestAllocService(size, 0x10000) : GuestAllocVirtual(size, 0x10000);
    // A stack overflow faults here instead of silently overwriting the PCR (or another allocation).
    DWORD old;
    VirtualProtect(g_base + block, kGuardSize, PAGE_NOACCESS, &old);

    uint32_t pcr = block + kGuardSize + stackSize, tls = pcr + PCR_SIZE, teb = tls + g_tlsSize;
    GuestStore32(pcr, tls);          // TLS pointer
    GuestStore32(pcr + 0x100, teb);  // current thread (TEB)
    g_base[pcr + 0x10C] = uint8_t(cpu);
    if (g_tlsTemplate && g_tlsTemplateSize)
        memcpy(g_base + tls, g_base + g_tlsTemplate, g_tlsTemplateSize);
    GuestStore32(teb + 0x14C, threadId);

    ctx.r1.u64 = pcr - kStackHeadroom;
    ctx.r13.u64 = pcr;
    ctx.fpscr.loadFromHost();
}

uint32_t ThreadStackSize(const PPCContext& ctx)
{
    uint32_t pcr = ctx.r13.u32, block = GuestAllocations().BaseOf(pcr);
    return block ? pcr - (block + kGuardSize) : 0;
}
