// SCDA_TRACE_FILEMGR=1: logs the names the engine's file manager is asked to open (sub_8250C5C0, the
// FFileManager reader factory: this r3, name r4 as char*). Names containing ".asstrm" are redirected by that
// function to the registered content-package root (this+312, set after the HD Texture Pack probe sub_8296E338
// finds SC6DLC:\Default\UMDs\S_AFB_Global_00_strm_m.asstrm). First 400 names, then every 1024th.
#include <cstdlib>
#include <cstring>
#include <runtime.h>

extern "C" PPC_FUNC(__imp__sub_8250C5C0);

PPC_FUNC(sub_8250C5C0)
{
    static const bool on = getenv("SCDA_TRACE_FILEMGR") != nullptr;
    if (on)
    {
        static int n = 0;
        const uint32_t self = ctx.r3.u32, name = ctx.r4.u32;
        // Once: the object the HD pack probe registers the package with ([0x83F990FC], vtable +228).
        if (n == 30)
        {
            const uint32_t obj = GuestLoad32(0x83F990FC), vt = obj >= 0x10000 ? GuestLoad32(obj) : 0;
            RuntimeLog("[filemgr] file manager 0x%08X vtable 0x%08X; [0x83F990FC] = 0x%08X vtable 0x%08X +228 -> 0x%08X\n",
                self, GuestLoad32(self), obj, vt, vt >= 0x82000000 ? GuestLoad32(vt + 228) : 0);
        }
        if ((n < 400 || !(n & 1023)) && name >= 0x10000)
        {
            char buf[160] = {};
            strncpy(buf, (const char*)GuestPtr(name), sizeof(buf) - 1);
            const uint32_t rootLen = GuestLoad32(self + 316);
            RuntimeLog("[filemgr] #%d open %s (package root length %u) lr 0x%08X\n", n, buf, rootLen, uint32_t(ctx.lr));
        }
        n++;
    }
    __imp__sub_8250C5C0(ctx, base);
}

// HDD-install manager (fn tables 0x8205DFA0 / 0x82403B10): sub_8271E220 mounts the registered content package as
// "HDD_INSTALL", sub_8271E380 decides whether to. Logged with their arguments and results under SCDA_TRACE_FILEMGR.
extern "C" PPC_FUNC(__imp__sub_8271E220);
extern "C" PPC_FUNC(__imp__sub_8271E380);
extern "C" PPC_FUNC(__imp__sub_8271D850);

static void TraceCall(const char* name, PPCContext& ctx, uint8_t* base, void (*real)(PPCContext&, uint8_t*))
{
    static const bool on = getenv("SCDA_TRACE_FILEMGR") != nullptr;
    if (!on)
        return real(ctx, base);
    const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, r6 = ctx.r6.u32, lr = uint32_t(ctx.lr);
    real(ctx, base);
    static int n = 0;
    if (n == 0 && r3 >= 0x10000)
        RuntimeLog("[install] object 0x%08X vtable 0x%08X\n", r3, GuestLoad32(r3));
    if (n++ < 200)
        RuntimeLog("[install] %s(0x%08X, 0x%08X, 0x%08X, 0x%08X) -> 0x%08X lr 0x%08X\n", name, r3, r4, r5, r6, ctx.r3.u32, lr);
}

PPC_FUNC(sub_8271E220) { TraceCall("mount sub_8271E220", ctx, base, __imp__sub_8271E220); }
PPC_FUNC(sub_8271E380) { TraceCall("decide sub_8271E380", ctx, base, __imp__sub_8271E380); }
PPC_FUNC(sub_8271D850) { TraceCall("sub_8271D850", ctx, base, __imp__sub_8271D850); }
