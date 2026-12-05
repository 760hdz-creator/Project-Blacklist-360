// Online rewards and DLC that can no longer be earned or bought, unlocked: Xbox Live pre-order / DLC packages,
// Uplay rewards and Spider-Bot Alpha gear.
// DLC packages: unlock ids 2000..2029 (names in sub_829CE818, offers UBIPACKAGE0020xx: early-access weapons,
// glows, Upper Echelon / 4E Eclipse / Revenant / Elite suits, boots, gloves, Dead Coast and Billionaire's Yacht
// maps, MP skins and weapons). Same unlock map as the Uplay rewards below. 2035 (Uplay Passport) is left alone.
// SCDA_LOCK_DLC=1 keeps them locked.
// Uplay rewards unlocked. Uplay on Xbox 360 is shut down, so its four Blacklist rewards (SC6REWARD01XBOX360,
// SC6REWARD02..04: suits, gear and a customization pack) can no longer be redeemed in-game.
//
// How the game unlocks them (docs: STATE.md 2026-12-05 Uplay rewards):
//   sub_829AAA58   after Uplay returns the purchased rewards: sub_829599F0(svc) clears unlock ids 2030..2034,
//                  each reward code -> index 1..4 (sub_82930C38) -> sub_82959A68(svc, index) sets the ids
//                  (1: 2030, 2: 2031+2032, 3: 2033, 4: 2034) through sub_8294BEB0(svc, id, value).
//   svc            *(*(0x82012178)+20); unlock map at svc+1124 (node+20 -> {u32 id, u8 value}).
//   sub_82961488   unlock getter: item locks call it (item key -> unlock id via sub_8298D030, then this).
//   sub_82980088   "Uplay Reward %d" groups: reads the map values directly, not through the getter.
// Here: the getter answers "unlocked" for 2030..2034, the first getter call stores 1 for them in the map, and
// every later write of them (the clear in sub_829599F0, profile loads) stores 1.
// SCDA_LOCK_UPLAY_REWARDS=1 keeps the game's behaviour.
#include <cstdio>
#include <cstdlib>
#include <runtime.h>

namespace
{
constexpr uint32_t kFirstDlc = 2000, kLastDlc = 2029, kFirstUplay = 2030, kLastUplay = 2034;

bool UnlockUplay()
{
    static const bool on = getenv("SCDA_LOCK_UPLAY_REWARDS") == nullptr;
    return on;
}

bool UnlockDlc()
{
    static const bool on = getenv("SCDA_LOCK_DLC") == nullptr;
    return on;
}

// An unlock id this file forces on.
bool IsForcedId(uint32_t id)
{
    return (UnlockDlc() && id >= kFirstDlc && id <= kLastDlc) || (UnlockUplay() && id >= kFirstUplay && id <= kLastUplay);
}
}

extern "C" PPC_FUNC(__imp__sub_8294BEB0);

// sub_8294BEB0(svc, id, value): stores value in the unlock map entry for id (returns 1 if the entry exists).
PPC_FUNC(sub_8294BEB0)
{
    if (IsForcedId(ctx.r4.u32))
        ctx.r5.u64 = 1;
    __imp__sub_8294BEB0(ctx, base);
}

extern "C" PPC_FUNC(__imp__sub_82961488);

PPC_FUNC(sub_82961488)
{
    const uint32_t id = ctx.r4.u32;
    if (IsForcedId(id))
    {
        static uint32_t storedSvc;
        if (storedSvc != ctx.r3.u32)
        {
            storedSvc = ctx.r3.u32;
            int stored = 0, missing = 0;
            for (uint32_t i = kFirstDlc; i <= kLastUplay; i++)
            {
                if (!IsForcedId(i))
                    continue;
                PPCContext c = ctx;
                c.r3.u64 = storedSvc;
                c.r4.u64 = i;
                c.r5.u64 = 1;
                __imp__sub_8294BEB0(c, base);
                c.r3.u32 ? stored++ : missing++;
                if (!c.r3.u32)
                    fprintf(stderr, "[unlock] id %u: no map entry (getter only)\n", i);
            }
            fprintf(stderr, "[unlock] DLC %s, Uplay rewards %s: %d unlock ids stored, %d without a map entry\n",
                    UnlockDlc() ? "unlocked" : "locked", UnlockUplay() ? "unlocked" : "locked", stored, missing);
        }
        ctx.r3.u64 = 1;
        return;
    }
    __imp__sub_82961488(ctx, base);
}

// SCDA_TRACE_UPLAY=1: log the item keys that map to the reward unlock ids (sub_8298D030(svc, key, int* id)).
extern "C" PPC_FUNC(__imp__sub_8298D030);

PPC_FUNC(sub_8298D030)
{
    static const bool trace = getenv("SCDA_TRACE_UPLAY") != nullptr;
    if (!trace)
        return __imp__sub_8298D030(ctx, base);
    const uint32_t key = ctx.r4.u32, out = ctx.r5.u32;
    char text[96] = {};
    if (PPC_LOAD_U32(key + 4))
    {
        const uint32_t s = PPC_LOAD_U32(key);
        for (int i = 0; i < 95; i++)
        {
            const uint8_t c = PPC_LOAD_U8(s + i);
            if (!c)
                break;
            text[i] = char(c >= 32 && c < 127 ? c : '.');
        }
    }
    __imp__sub_8298D030(ctx, base);
    const uint32_t id = PPC_LOAD_U32(out);
    if (ctx.r3.u32 && id >= 2030 && id <= 2034)
        fprintf(stderr, "[uplay] key \"%s\" -> unlock id %u\n", text, id);
}

// ---- Spider-Bot (mobile app, "W2G") Alpha gear ----
// The Spider-Bot companion app is gone, so its Alpha goggles, boots and gloves can no longer be earned.
//   sub_828178D0   profile fields: obj+56 m_bW2GUnlocks1, +60 m_bW2GUnlocks2, +64 m_bW2GUnlocks3, +68 m_iAwardedW2GMoney.
//   sub_8280D530   returns the player profile; the W2G object is profile+376.
//   sub_82B35C68   inventory build: +56 -> SPHelmetSuitC (Alpha goggles), +60 -> SPBootsSuitL (Alpha boots),
//                  +64 -> SPGlovesSuitL (Alpha gloves), each via sub_82B1EE10(inventory, item name).
// Here every profile lookup sets the three flags (as if the app had been used). The currency is not added.
// SCDA_LOCK_MOBILE_REWARDS=1 keeps the game's behaviour.
extern "C" PPC_FUNC(__imp__sub_8280D530);

PPC_FUNC(sub_8280D530)
{
    __imp__sub_8280D530(ctx, base);
    static const bool unlock = getenv("SCDA_LOCK_MOBILE_REWARDS") == nullptr;
    const uint32_t profile = ctx.r3.u32;
    if (!unlock || !profile)
        return;
    const uint32_t w2g = profile + 376;
    if (PPC_LOAD_U32(w2g + 56) && PPC_LOAD_U32(w2g + 60) && PPC_LOAD_U32(w2g + 64))
        return;
    PPC_STORE_U32(w2g + 56, 1);
    PPC_STORE_U32(w2g + 60, 1);
    PPC_STORE_U32(w2g + 64, 1);
    static uint32_t logged;
    if (logged != profile)
    {
        logged = profile;
        fprintf(stderr, "[mobile] Alpha goggles, boots and gloves unlocked (profile %08X)\n", profile);
    }
}

// SCDA_TRACE_UPLAY=1 also logs the object sub_828178D0 registers the W2G fields on (should be profile+376).
extern "C" PPC_FUNC(__imp__sub_828178D0);

PPC_FUNC(sub_828178D0)
{
    static const bool trace = getenv("SCDA_TRACE_UPLAY") != nullptr;
    if (trace)
        fprintf(stderr, "[mobile] profile field registration r3 %08X r30 %08X\n", ctx.r3.u32, ctx.r30.u32);
    __imp__sub_828178D0(ctx, base);
}
