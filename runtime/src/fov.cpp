// Field of view setting (F1 menu, [Display] FOV). Blacklist applies it in the projection builder hook
// (camera_trace.cpp, sub_83247E78). The Conviction version of this file found the player controller by
// UE2 reflection through Conviction addresses (GNames 0x82F284D4, hooks in travel_trace.cpp on
// sub_8258E908 / sub_825C6C68); in Blacklist those addresses are other code, so the controller was never
// found and the slider did nothing. The hooks' calls into here are now no-ops.
#include <atomic>
#include <cstdint>
#include <string>
#include <fov.h>

namespace
{
std::atomic<float> g_userFov{ 75.0f };
}

void SetFovOverride(float degrees) { g_userFov = degrees; }
float FovOverride() { return g_userFov.load(std::memory_order_relaxed); }

void FovReset() {}
void FovTick() {}
void FovSeeObject(uint32_t) {}
std::string GuestFNameOf(uint32_t index) { return "#" + std::to_string(index); }
