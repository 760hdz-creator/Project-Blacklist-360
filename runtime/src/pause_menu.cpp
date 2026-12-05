// Pause menu additions: RECOMP SETTINGS (opens the Extra Settings menu) and QUIT GAME (closes the game).
//
// The pause screens build their item list in native code (docs: STATE.md 2026-12-04 pause menu):
//   sub_833B54D0  Paladin (hub) pause: SMI MAP, SETTINGS, EXTRAS, CUSTOMIZE GEAR, GO TO UPLAY, QUIT TO TITLE
//   sub_833B58E8  mission pause: SMI MAP, RETRY CHECKPOINT, RESTART, ABORT, SETTINGS, QUIT TO TITLE
// Each item is sub_83381508(menu, UTF-16BE text, int* id, 13); the ids come from an int table at 0x82277AE0
// (SETTINGS 1, UPLAY 4, QUIT TO TITLE 9). Activating an item calls sub_8341BF70(screen, *id).
// Here: in the Paladin, GO TO UPLAY becomes RECOMP SETTINGS; in missions RECOMP SETTINGS is added after
// SETTINGS; QUIT GAME is added after QUIT TO TITLE in both. Our items carry ids the game never uses
// (sub_8341BF70 ignores unknown ids), handled before it. SCDA_NATIVE_PAUSE_MENU=1 keeps the game's menu.
#include <windows.h>
#include <cstdlib>
#include <runtime.h>
#include "overlay.h"

extern "C" PPC_FUNC(__imp__sub_833B54D0);
extern "C" PPC_FUNC(__imp__sub_833B58E8);
extern "C" PPC_FUNC(__imp__sub_83381508);
extern "C" PPC_FUNC(__imp__sub_8341BF70);

namespace
{
constexpr uint32_t kIdTable = 0x82277AE0;
constexpr uint32_t kIdSettings = 1, kIdUplay = 4, kIdQuitToTitle = 9;
constexpr uint32_t kCmdRecompSettings = 0x52530001, kCmdQuitGame = 0x52530002; // never game command ids

enum class Build { None, Paladin, Mission };
thread_local Build t_build = Build::None;

bool Enabled()
{
    static const bool on = getenv("SCDA_NATIVE_PAUSE_MENU") == nullptr;
    return on;
}

// Guest copies of our item texts and ids, made once.
struct Items
{
    uint32_t textSettings = 0, textQuit = 0, idSettings = 0, idQuit = 0;
};

uint32_t GuestWide(uint8_t* base, const char* text)
{
    const uint32_t n = uint32_t(strlen(text));
    const uint32_t addr = GuestAllocVirtual(2 * (n + 1), 16);
    for (uint32_t i = 0; i <= n; i++)
        PPC_STORE_U16(addr + 2 * i, uint16_t(uint8_t(text[i])));
    return addr;
}

const Items& GuestItems(uint8_t* base)
{
    static Items items = [base]
    {
        Items it;
        it.textSettings = GuestWide(base, "RECOMP SETTINGS");
        it.textQuit = GuestWide(base, "QUIT GAME");
        it.idSettings = GuestAllocVirtual(8, 16);
        it.idQuit = it.idSettings + 4;
        PPC_STORE_U32(it.idSettings, kCmdRecompSettings);
        PPC_STORE_U32(it.idQuit, kCmdQuitGame);
        return it;
    }();
    return items;
}

// AddItem(menu, text, id, 13) with our text and id.
void AddItem(PPCContext& ctx, uint8_t* base, uint32_t menu, uint32_t text, uint32_t id)
{
    const PPCContext saved = ctx;
    ctx.r3.u64 = menu;
    ctx.r4.u64 = text;
    ctx.r5.u64 = id;
    ctx.r6.u64 = 13;
    __imp__sub_83381508(ctx, base);
    ctx = saved;
}

void BuildWith(Build build, PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*))
{
    const Build outer = t_build;
    t_build = Enabled() ? build : Build::None;
    original(ctx, base);
    t_build = outer;
}
} // namespace

PPC_FUNC(sub_833B54D0) { BuildWith(Build::Paladin, ctx, base, __imp__sub_833B54D0); }
PPC_FUNC(sub_833B58E8) { BuildWith(Build::Mission, ctx, base, __imp__sub_833B58E8); }

PPC_FUNC(sub_83381508)
{
    const uint32_t id = ctx.r5.u32;
    if (t_build == Build::None || id < kIdTable || id >= kIdTable + 36 * 4)
        return __imp__sub_83381508(ctx, base);
    const Items& items = GuestItems(base);
    const uint32_t menu = ctx.r3.u32, value = PPC_LOAD_U32(id);
    if (t_build == Build::Paladin && value == kIdUplay)
    {
        ctx.r4.u64 = items.textSettings; // GO TO UPLAY -> RECOMP SETTINGS, same place
        ctx.r5.u64 = items.idSettings;
        return __imp__sub_83381508(ctx, base);
    }
    __imp__sub_83381508(ctx, base);
    const PPCRegister result = ctx.r3;
    if (t_build == Build::Mission && value == kIdSettings)
        AddItem(ctx, base, menu, items.textSettings, items.idSettings);
    if (value == kIdQuitToTitle)
        AddItem(ctx, base, menu, items.textQuit, items.idQuit);
    ctx.r3 = result;
}

// Item activation: sub_83423E78 reads the focused item's *id and calls sub_8341BF70(screen, id), which maps
// it to a screen command. Ours are handled here.
PPC_FUNC(sub_8341BF70)
{
    const uint32_t command = ctx.r4.u32;
    if (command == kCmdQuitGame)
    {
        RuntimeLog("[pause] QUIT GAME\n");
        ExitProcess(0);
    }
    if (command == kCmdRecompSettings)
    {
        RuntimeLog("[pause] RECOMP SETTINGS\n");
        OverlayRequestOpen(true);
        return;
    }
    __imp__sub_8341BF70(ctx, base);
}
