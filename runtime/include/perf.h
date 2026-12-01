// Performance instrumentation (Blacklist 360). Everything here compiles to nothing unless the runtime is built
// with -DBL_TRACY=ON (runtime/CMakeLists.txt), so release builds pay nothing.
//
//   BL_ZONE("name")            scoped CPU zone (string literal)
//   BL_ZONE_C("name", 0xRRGGBB) same, coloured
//   BL_ZONE_TEXT(str, len)     attach text to the current zone (e.g. a file name)
//   BL_FRAME()                 one presented frame (call right after Present)
//   BL_THREAD_NAME("name")     name the calling thread in the profiler
//   BL_PLOT("name", value)     a numeric track (queue depth, draws per frame, ...)
//
// Tracy (external/tracy, v0.11.1, BSD-3) runs on Windows and Linux; connect with the Tracy profiler GUI
// (tracy-profiler.exe, same version) while the game runs. See docs/PERF.md.
#pragma once

#if defined(BL_TRACY)
#include <tracy/Tracy.hpp>
#define BL_ZONE(name) ZoneScopedN(name)
#define BL_ZONE_C(name, color) ZoneScopedNC(name, color)
#define BL_ZONE_TEXT(str, len) ZoneText(str, len)
#define BL_FRAME() FrameMark
#define BL_THREAD_NAME(name) tracy::SetThreadName(name)
#define BL_PLOT(name, value) TracyPlot(name, (int64_t)(value))
#else
#define BL_ZONE(name) ((void)0)
#define BL_ZONE_C(name, color) ((void)0)
#define BL_ZONE_TEXT(str, len) ((void)0)
#define BL_FRAME() ((void)0)
#define BL_THREAD_NAME(name) ((void)0)
#define BL_PLOT(name, value) ((void)0)
#endif

// Colours used across the runtime, so a trace reads the same everywhere.
#define BL_COLOR_WAIT 0x808080   // guest blocked (kernel wait)
#define BL_COLOR_GPU 0x3080FF    // GPU command processing / draw submission
#define BL_COLOR_SHADER 0xFF4040 // shader translation / compile (stutter source)
#define BL_COLOR_IO 0x40C040     // file reads
#define BL_COLOR_AUDIO 0xC060FF  // XMA decode / audio mix
#define BL_COLOR_PRESENT 0xFFC020
