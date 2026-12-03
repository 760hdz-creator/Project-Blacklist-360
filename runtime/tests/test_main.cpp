#include "check.h"
#include <cstdarg>
#include <cstdint>
#include <cstring>

#include <string>
#include <alloc_tracker.h>

// Runtime globals normally defined in src/main.cpp. RuntimeLog output is captured for tests.
uint8_t* g_base;

// Bump allocators over the test guest memory (tests/guest_memory.h commits on touch).
static uint32_t TestBump(uint32_t& cursor, uint32_t size, uint32_t align)
{
    if (align < 16)
        align = 16;
    uint32_t a = (cursor + align - 1) & ~(align - 1);
    cursor = a + size;
    GuestAllocations().Add(a, size);
    return a;
}
uint32_t GuestAllocVirtual(uint32_t size, uint32_t align)
{
    static uint32_t cursor = 0x60000000;
    return TestBump(cursor, size, align);
}
uint32_t GuestAllocPhysical(uint32_t size, uint32_t align)
{
    static uint32_t cursor = 0xB0000000;
    return TestBump(cursor, size, align);
}
uint32_t GuestAllocService(uint32_t size, uint32_t align)
{
    static uint32_t cursor = 0x7F000000;
    return TestBump(cursor, size, align);
}
uint32_t GuestAllocVirtualLow(uint32_t size, uint32_t align)
{
    static uint32_t cursor = 0x10000000;
    return TestBump(cursor, size, align);
}
void GuestAllocTag(uint32_t) {}
std::string GuestAllocTagReport() { return ""; }
uint32_t GuestTitleAllocatedBytes() { return 0x100000; }
void GuestFreeVirtual(uint32_t, uint32_t) {}
void GuestFreePhysical(uint32_t, uint32_t) {}

std::string& CapturedLog()
{
    static std::string log;
    return log;
}

void RuntimeLog(const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    CapturedLog() += buf;
}

TEST(harness_runs)
{
    CHECK_EQ(1 + 1, 2);
}

// scda_tests [substring]: only the tests whose name contains the substring.
int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0); // a crashing test must not swallow earlier results
    int failures = 0, run = 0;
    for (auto& t : TestRegistry())
    {
        if (argc > 1 && !std::strstr(t.name, argv[1]))
            continue;
        run++;
        TestFailed() = false;
        std::printf("[ .. ] %s\n", t.name); // the last line shown if the test crashes
        t.fn();
        std::printf("[%s] %s\n", TestFailed() ? "FAIL" : " ok ", t.name);
        failures += TestFailed();
    }
    std::printf("%d/%d passed\n", run - failures, run);
    return failures ? 1 : 0;
}
