// [General] Language against the language stored in the save. The title starts in the console language, then
// sub_83410BD8 (once per boot, after sign-in) switches to the three title language indices of the profile
// settings object: +41 / +43 voice, +42 text. An old save therefore turned a new Language setting back to English.
// With a language picked in the settings, the title's own default step runs on that object first: sub_82850810
// (this = object - 12) fills the three bytes from the console language, as for a new save.
#include <runtime.h>
#include <settings.h>

extern "C" PPC_FUNC(__imp__sub_83410BD8);
extern "C" PPC_FUNC(__imp__sub_8334ECF8); // profile holder, 0 = none
extern "C" PPC_FUNC(__imp__sub_82CF91A0); // holder -> settings object
extern "C" PPC_FUNC(__imp__sub_82850810);

PPC_FUNC(sub_83410BD8)
{
    if (ChosenGameLanguage())
    {
        const PPCContext saved = ctx;
        __imp__sub_8334ECF8(ctx, base);
        if (ctx.r3.u32)
            __imp__sub_82CF91A0(ctx, base);
        if (const uint32_t object = ctx.r3.u32)
        {
            const uint32_t before = PPC_LOAD_U8(object + 42);
            ctx.r3.u64 = object - 12;
            __imp__sub_82850810(ctx, base);
            RuntimeLog("[language] save text language %u -> %u (voice %u)\n", before, PPC_LOAD_U8(object + 42), PPC_LOAD_U8(object + 43));
        }
        ctx = saved;
    }
    __imp__sub_83410BD8(ctx, base);
}
