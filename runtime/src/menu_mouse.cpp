// Mouse in the game's own menus (work in progress). SCDA_TRACE_MENU=1 logs the list menus' item layout.
//
// List menu (sub_83381508 adds items): +572 item widgets (12-byte entries, widget pointer first), +608 id
// list, +612 count, +584 map id -> entry. sub_83375040 (refresh) lays the item widgets out itself: widget
// +392 = node, node +16 x / +20 y (floats), +76 flags (bit 2 = moved); vertical lists (+624 == 0) stack
// y += height (widget vfunc +208) + spacing (+644), horizontal ones x += width (vfunc +216) + spacing.
#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <runtime.h>

extern "C" PPC_FUNC(__imp__sub_83375040);

namespace
{
bool Trace()
{
    static const bool on = getenv("SCDA_TRACE_MENU") != nullptr;
    return on;
}

float LoadF(uint8_t* base, uint32_t addr)
{
    const uint32_t v = PPC_LOAD_U32(addr);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

// Widget virtual call returning a float (f1), no arguments besides this.
float VCallF(PPCContext& ctx, uint8_t* base, uint32_t self, uint32_t slot)
{
    const PPCContext saved = ctx;
    ctx.r3.u64 = self;
    const uint32_t fn = PPC_LOAD_U32(PPC_LOAD_U32(self) + slot);
    (PPC_LOOKUP_FUNC(base, fn))(ctx, base);
    const float r = float(ctx.f1.f64);
    ctx = saved;
    return r;
}

void Dump(PPCContext& ctx, uint8_t* base, uint32_t list)
{
    const int count = int(PPC_LOAD_U32(list + 612));
    const uint32_t items = PPC_LOAD_U32(list + 572);
    RuntimeLog("[menu] list %08X count %d vert %u spacing %.2f fixed %.2f\n", list, count,
        PPC_LOAD_U32(list + 624), LoadF(base, list + 644), LoadF(base, list + 648));
    for (int i = 0; i < count && i < 16; i++)
    {
        const uint32_t w = PPC_LOAD_U32(items + 12 * i);
        if (!w)
            continue;
        const uint32_t node = PPC_LOAD_U32(w + 392);
        RuntimeLog("[menu]  item %d widget %08X vt %08X node %08X h %.2f w %.2f\n", i, w, PPC_LOAD_U32(w), node,
            VCallF(ctx, base, w, 208), VCallF(ctx, base, w, 216));
        if (!node)
            continue;
        char line[512];
        int n = 0;
        for (uint32_t o = 0; o < 128; o += 4)
        {
            const uint32_t v = PPC_LOAD_U32(node + o);
            float f;
            memcpy(&f, &v, 4);
            const uint32_t e = v >> 24;
            if ((e >= 0x3A && e <= 0x47) || (e >= 0xBA && e <= 0xC7))
                n += snprintf(line + n, sizeof(line) - n, " %g", double(f));
            else
                n += snprintf(line + n, sizeof(line) - n, " %X", v);
        }
        RuntimeLog("[menu]   node%s\n", line);
    }
}
} // namespace

PPC_FUNC(sub_83375040)
{
    const uint32_t list = ctx.r3.u32;
    __imp__sub_83375040(ctx, base);
    if (Trace())
    {
        const PPCRegister r3 = ctx.r3;
        Dump(ctx, base, list);
        ctx.r3 = r3;
    }
}
