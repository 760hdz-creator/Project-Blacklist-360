// Blacklist 360's statically linked XAudio drives XMA hardware contexts through registers; nothing traps
// register writes here, so these hooks stand in for them (addresses from the 0.0.3.5 / TU3 image).
//   sub_8354E780: reads the context array address (register 0x7FEA1800, physical) into 0x82088258.
//   sub_8354F178(set): copies each entry's context image to its hardware context and kicks it
//     (0x7FEA1940, one bit per context), then clears set flag 0x20000.
//   sub_8354F008(): for every voice set in the table at 0x82088260 (320 slots) with flag 0x4 and without
//     0x20000, copies each hardware context back and locks it (0x7FEA1A40), then sets 0x20000.
// Voice set layout as in xma.cpp: {u32 count, u32 flags, entries (96 bytes, +64 hardware context, +80 index)}.
// Without these the contexts were created but never enabled: no XMA decoding at all.
#include <runtime.h>

void XmaEnsureArray();
void XmaKickVoiceSet(uint32_t set);
void XmaLockVoiceSet(uint32_t set);

extern "C" PPC_FUNC(__imp__sub_8354E780);
PPC_FUNC(sub_8354E780)
{
    XmaEnsureArray();
    __imp__sub_8354E780(ctx, base);
}

extern "C" PPC_FUNC(__imp__sub_8354F178);
PPC_FUNC(sub_8354F178)
{
    const uint32_t set = ctx.r3.u32;
    __imp__sub_8354F178(ctx, base);
    XmaKickVoiceSet(set);
}

// Lock first (the decoder finishes any running pass), so the guest's read-back is a stable snapshot.
extern "C" PPC_FUNC(__imp__sub_8354F008);
PPC_FUNC(sub_8354F008)
{
    constexpr uint32_t kSetTable = 0x82088260, kSets = 320;
    for (uint32_t i = 0; i < kSets; i++)
    {
        const uint32_t set = GuestLoad32(kSetTable + 4 * i);
        // Slots hold small non-pointer values too (boot18: guest fault at 0x10); voice sets live in the heaps.
        if (set < 0x10000000 || set >= 0xC0000000)
            continue;
        const uint32_t count = GuestLoad32(set), entries = GuestLoad32(set + 8);
        if (!count || count > 64 || entries < 0x10000000 || entries >= 0xC0000000)
            continue;
        const uint32_t flags = GuestLoad32(set + 4);
        if ((flags & 0x4) && !(flags & 0x20000))
            XmaLockVoiceSet(set);
    }
    __imp__sub_8354F008(ctx, base);
}
