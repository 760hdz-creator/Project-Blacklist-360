// Raw mouse aim (experimental, SCDA_MOUSE_RAW=1): the mouse's turn value without the stick's +-1 clamp.
//
// Mouse look is stick emulation (input.cpp): the mouse becomes the right stick, which tops out at full deflection,
// so a fast flick turns no faster than the stick's top speed (the PC release's "mouse deceleration" complaint).
// The pad poll sub_82522E38 hands each stick axis to sub_8288B650(r3, r4 client, r5 key, f1 value, f2 dt) as a
// float (thumb / 32767; key 226 = right X, 233 = right Y, already negated), which jumps to sub_827E4498: the key's
// binding text (client + (key + 61) * 12: "Axis aTurn DeadZone=0.0", "Axis aLookUp DeadZone=0.0") is executed
// through client vtable +176 (sub_82773A60). The value reaches aTurn unclamped (13.7 seen), but the turn is the
// same as at 1.0: the cap is further on (script side, STATE.md 2026-12-05 ~5 PM). Until it is found this stays
// off by default. SCDA_TRACE_AIM=1 logs the values.
#include <runtime.h>
#include <input.h>
#include <cstdlib>

extern "C" PPC_FUNC(__imp__sub_8288B650);

PPC_FUNC(sub_8288B650)
{
    const uint32_t key = ctx.r5.u32;
    const double in = ctx.f1.f64;
    float x, y;
    const bool aim = (key == 226 || key == 233) && MouseAimAxis(x, y);
    if (aim)
        ctx.f1.f64 = key == 226 ? x : y;
    static const bool trace = getenv("SCDA_TRACE_AIM") != nullptr;
    if (trace && key == 226 && (in != 0.0 || aim))
        RuntimeLog("[aim] key %u in %.4f out %.4f dt %.4f\n", key, in, ctx.f1.f64, ctx.f2.f64);
    __imp__sub_8288B650(ctx, base);
}
