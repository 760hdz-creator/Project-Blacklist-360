#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <gpu/d3d11_renderer.h>
#include <gpu_state.h>
#include <gpu/draw_state.h>
#include <gpu/frame_capture.h>
#include <gpu/shader_compiler.h>
#include <display_devices.h>
#include <host_window.h>
#include <input.h>
#include <overlay.h>
#include <runtime.h>

static std::atomic<HWND> g_hwnd;
static std::atomic<uint32_t> g_resizeW, g_resizeH;
static bool g_mouseLook;   // capture the cursor and feed raw motion to the right stick
static bool g_cursorHeld;  // cursor hidden and clipped to the client area now
static std::atomic<bool> g_dumpKeyRequest{ false }; // F8 (SCDA_DEBUG_KEYS): dump the next frame

// Mouse look while the window is in the foreground: the cursor is hidden and kept inside the
// client area; Alt+Tab (focus loss) releases it.
static void HoldCursor(HWND hwnd, bool hold)
{
    if (hold)
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&rc), 2);
        ClipCursor(&rc);
    }
    else
        ClipCursor(nullptr);
    if (hold != g_cursorHeld)
        ShowCursor(hold ? FALSE : TRUE);
    g_cursorHeld = hold;
}

// Window mode at creation (WM_DPICHANGED: windowed resizes, borderless/fullscreen re-cover the monitor).
static std::atomic<bool> g_windowed{ true };

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    // F1 or L3+R3 (kOverlayToggleMessage) opens and closes the Extra Settings menu (Esc closes it too);
    // while it is open the cursor is free and mouse/keyboard messages go to the menu, not the game.
    if ((msg == WM_KEYDOWN && !(lp & (1 << 30)) && (wp == VK_F1 || (wp == VK_ESCAPE && OverlayOpen() && !OverlayCapturingKey()))) || msg == kOverlayToggleMessage ||
        (msg == kOverlayOpenMessage && !OverlayOpen()))
    {
        const bool open = OverlayToggle();
        if (g_mouseLook)
            HoldCursor(hwnd, !open && GetForegroundWindow() == hwnd);
        return 0;
    }
    // SCDA_DEBUG_KEYS=1: F9 occlusion queries all visible, F11 culling off (F10 is a system key) (draw_state.h), toggled live;
    // F8 dumps the next frame (scda_frame_<n>.bmp; with SCDA_TRACE_DUMPED=1 also its full draw trace).
    static const bool debugKeys = getenv("SCDA_DEBUG_KEYS") != nullptr;
    if (debugKeys && msg == WM_KEYDOWN && !(lp & (1 << 30)) && wp == VK_F8)
    {
        g_dumpKeyRequest = true;
        RuntimeLog("[debug] F8: dumping the next frame\n");
        return 0;
    }
    if (debugKeys && msg == WM_KEYDOWN && !(lp & (1 << 30)) && (wp == VK_F9 || wp == VK_F11))
    {
        std::atomic<bool>& flag = wp == VK_F9 ? g_debugQueriesVisible : g_debugNoCull;
        flag = !flag;
        RuntimeLog("[debug] %s: %s\n", wp == VK_F9 ? "queries all visible (F9)" : "culling off (F11)", flag ? "on" : "off");
        return 0;
    }
    if (OverlayWndProc(hwnd, msg, wp, lp))
        return 0;
    switch (msg)
    {
    case WM_DPICHANGED:
        // Moved to a monitor with another scale: windowed takes the size Windows suggests, borderless /
        // fullscreen covers the new monitor.
        if (g_windowed)
        {
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        else
        {
            MONITORINFO mi{ sizeof(mi) };
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
                SetWindowPos(hwnd, nullptr, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                    mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_SIZE:
        g_resizeH = HIWORD(lp);
        g_resizeW = LOWORD(lp);
        if (g_cursorHeld)
            HoldCursor(hwnd, true);
        return 0;
    case WM_MOVE:
        if (g_cursorHeld)
            HoldCursor(hwnd, true);
        return 0;
    case WM_ACTIVATE:
        // Activated by a click: it may be on the title bar (a window drag), so the cursor is taken by the
        // first click inside the game instead (WM_LBUTTONDOWN).
        if (g_mouseLook)
            HoldCursor(hwnd, LOWORD(wp) == WA_ACTIVE && !OverlayOpen());
        break; // DefWindowProc gives the window keyboard focus
    case WM_LBUTTONDOWN:
        if (g_mouseLook && !g_cursorHeld && !OverlayOpen() && GetForegroundWindow() == hwnd)
            HoldCursor(hwnd, true);
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        // Ctrl+Alt frees the cursor (move the window, use another program); a click in the game takes it back.
        // Not Alt alone: left Alt is the Walk key.
        if (g_cursorHeld && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_MENU) & 0x8000))
            HoldCursor(hwnd, false);
        break;
    case WM_ENTERSIZEMOVE: // dragging or resizing the window
        if (g_cursorHeld)
            HoldCursor(hwnd, false);
        break;
    case WM_INPUT:
    {
        RAWINPUT raw;
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == UINT(-1))
            return DefWindowProcW(hwnd, msg, wp, lp);
        const uint64_t device = uint64_t(reinterpret_cast<uintptr_t>(raw.header.hDevice));
        if (raw.header.dwType == RIM_TYPEMOUSE)
        {
            const RAWMOUSE& m = raw.data.mouse;
            const bool relative = !(m.usFlags & MOUSE_MOVE_ABSOLUTE);
            // Motion only with mouse look (the cursor is held then); buttons and the wheel always.
            InputRawMouse(device, relative && g_mouseLook ? m.lLastX : 0, relative && g_mouseLook ? m.lLastY : 0,
                (m.usButtonFlags & RI_MOUSE_WHEEL) ? short(m.usButtonData) / WHEEL_DELTA : 0, m.usButtonFlags);
        }
        else if (raw.header.dwType == RIM_TYPEKEYBOARD)
        {
            const RAWKEYBOARD& k = raw.data.keyboard;
            // Shift, Ctrl and Alt arrive as the generic key: the scan code / E0 flag says which side.
            int vk = k.VKey;
            if (vk == VK_SHIFT)
                vk = int(MapVirtualKeyW(k.MakeCode, MAPVK_VSC_TO_VK_EX));
            else if (vk == VK_CONTROL)
                vk = (k.Flags & RI_KEY_E0) ? VK_RCONTROL : VK_LCONTROL;
            else if (vk == VK_MENU)
                vk = (k.Flags & RI_KEY_E0) ? VK_RMENU : VK_LMENU;
            if (vk > 0 && vk < 0xFF) // 0xFF: a fake key of an escaped sequence
                InputRawKey(device, vk, !(k.Flags & RI_KEY_BREAK));
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_KILLFOCUS:
        InputRawClear(); // key releases no longer arrive
        break;
    case WM_MOUSEWHEEL:
        // Split keyboards: the wheel comes per mouse with WM_INPUT.
        if (!CurrentInputSettings().splitKeyboards)
            MouseAccumulate(0, 0, GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
        return 0;
    case WM_CLOSE:
        // Guest threads have no shutdown path: end the process.
        RuntimeLog("[window] closed by user\n");
        ExitProcess(0);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void WindowThread(DisplaySettings s)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) /* IDC_ARROW */;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"BlacklistRecompWindow";
    RegisterClassExW(&wc);

    DWORD style = s.mode == DisplaySettings::Windowed ? WS_OVERLAPPEDWINDOW : WS_POPUP;
    // [Display] Monitor (the primary when unset or unplugged): windowed opens centred in its work area,
    // borderless / fullscreen cover it.
    const MonitorEntry monitor = PickMonitor(s.monitor);
    RECT work = monitor.work, screen = monitor.rect;
    if (work.right <= work.left)
    {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        screen = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }
    RuntimeLog("[window] monitor %s %ldx%ld at %ld,%ld\n", monitor.device.empty() ? "(default)" : monitor.device.c_str(),
        screen.right - screen.left, screen.bottom - screen.top, screen.left, screen.top);
    RECT frame{ 0, 0, 0, 0 };
    AdjustWindowRect(&frame, style, FALSE);
    auto [cw, ch] = WindowClientSize(uint32_t(work.right - work.left - (frame.right - frame.left)),
                                     uint32_t(work.bottom - work.top - (frame.bottom - frame.top)), GetDpiForSystem());
    g_windowed = s.mode == DisplaySettings::Windowed;
    // SCDA_WINDOW_SIZE=<w>x<h>: client size of a windowed run (aspect tests, e.g. 1680x720 = 21:9).
    if (const char* ws = getenv("SCDA_WINDOW_SIZE"); ws && s.mode == DisplaySettings::Windowed)
        if (unsigned w = 0, h = 0; sscanf(ws, "%ux%u", &w, &h) == 2 && w >= 320 && h >= 180)
            cw = w, ch = h;
    RECT r{ 0, 0, LONG(cw), LONG(ch) };
    int x, y;
    if (s.mode != DisplaySettings::Windowed)
    {
        r = { 0, 0, screen.right - screen.left, screen.bottom - screen.top };
        x = screen.left;
        y = screen.top;
    }
    else
    {
        AdjustWindowRect(&r, style, FALSE);
        x = work.left + std::max(0L, ((work.right - work.left) - (r.right - r.left)) / 2);
        y = work.top + std::max(0L, ((work.bottom - work.top) - (r.bottom - r.top)) / 2);
    }
    // A launcher that sets the start position (STARTF_USEPOSITION: the test runner's second monitor) wins.
    STARTUPINFOW si{ sizeof(si) };
    GetStartupInfoW(&si);
    if (s.mode == DisplaySettings::Windowed && (si.dwFlags & STARTF_USEPOSITION))
        x = y = CW_USEDEFAULT;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Splinter Cell: Blacklist Recomp", style, x, y,
        r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    ShowWindow(hwnd, SW_SHOW);
    // Scripted runs (SCDA_AUTOPRESS) never take the mouse: an unattended window must not trap the cursor.
    g_mouseLook = LoadInputSettings(SettingsPath()).mouseLook && !getenv("SCDA_AUTOPRESS");
    // Raw Input says which mouse and which keyboard an event is from (split screen with two of each).
    // Legacy key and mouse messages still arrive (no RIDEV_NOLEGACY): the F1 menu reads those.
    RAWINPUTDEVICE rid[2] = { { 0x01 /* generic desktop */, 0x02 /* mouse */, 0, hwnd }, { 0x01, 0x06 /* keyboard */, 0, hwnd } };
    RegisterRawInputDevices(rid, 2, sizeof(rid[0]));
    if (g_mouseLook && GetForegroundWindow() == hwnd)
        HoldCursor(hwnd, true);
    g_hwnd = hwnd;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0))
    {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static void RenderThread(DisplaySettings s)
{
    RuntimeLog("[thread] renderer host %lu\n", GetCurrentThreadId());
    while (!g_hwnd.load())
        Sleep(1);
    HWND hwnd = g_hwnd.load();
    RECT rc;
    GetClientRect(hwnd, &rc);
    D3D11Renderer renderer;
    renderer.SetGpuPreference(s.gpu);
    if (!renderer.Init(hwnd, rc.right, rc.bottom, s.vsync, UpscalingScale(s.upscaling, uint32_t(rc.bottom), s.scale), s.anisotropy))
    {
        RuntimeLog("[window] no Direct3D 11 device\n");
        return;
    }
    OverlayAttach(renderer, hwnd, s);
    Frame frame;
    DWORD lastTitle = 0;
    // SCDA_REPLAY=<dir> (frame_capture.h): the captured Frames instead of the title's, then exit.
    FrameCaptureState replay;
    size_t replayNext = 0;
    const bool replaying = !FrameReplayDir().empty();
    if (replaying)
    {
        if (!FrameReplayLoad(FrameReplayDir(), replay))
        {
            fflush(nullptr);
            ExitProcess(3);
        }
        renderer.LoadReplayState(replay.regs, replay.presented);
        renderer.LoadHostState(FrameReplayDir() + "/host.bin");
    }
    auto nextFrame = [&](Frame& out)
    {
        if (!replaying)
            return Frames().PopFrame(out);
        // SCDA_REPLAY_LOOPS=<n>: run the captured Frames n times (stable SCDA_GPU_TIMING numbers).
        static int loopsLeft = getenv("SCDA_REPLAY_LOOPS") ? std::max(1, atoi(getenv("SCDA_REPLAY_LOOPS"))) - 1 : 0;
        if (replayNext == replay.frames.size() && loopsLeft > 0)
        {
            loopsLeft--;
            replayNext = 0;
        }
        if (replayNext == replay.frames.size())
        {
            GpuTimingReport();
            RuntimeLog("[replay] done: %zu Frames executed, presented %llu\n", replayNext,
                (unsigned long long)renderer.PresentedFrames());
            fflush(nullptr);
            ExitProcess(0);
        }
        out = replay.frames[replayNext++];
        return true;
    };
    for (;;)
    {
        if (uint32_t w = g_resizeW.exchange(0))
            renderer.Resize(w, g_resizeH.load());
        if (!nextFrame(frame))
        {
            // The title may be waiting for a query result before it swaps: run the queries it has
            // issued so far (partial frame), then collect results.
            const bool flushed = Frames().FlushOpenIfWaiting();
            renderer.PollQueries();
            if (flushed)
                continue; // the partial is queued: run it now
            // SCDA_IDLE_SLEEP=1: old idle loop (Sleep(1) between polls).
            static const bool oldIdle = getenv("SCDA_IDLE_SLEEP") != nullptr;
            if (oldIdle)
                Sleep(1);
            else if (renderer.HasPendingFences())
                SwitchToThread(); // a fence waits on host query results: collect them as soon as they land
            else
                Frames().WaitForFrame(std::chrono::microseconds(500));
            continue;
        }
        // SCDA_TRACE_FRAME=<n>: log every draw and resolve of the first frame >= n (renderer development).
        static const long long traceFrame = getenv("SCDA_TRACE_FRAME") ? atoll(getenv("SCDA_TRACE_FRAME")) : -1;
        // First frame at or after n: the renderer may drop frame n itself.
        // Every Frame of that guest frame: its partial Frames hold most draws (each replays its log on
        // the renderer's state after the previous Frame).
        static long long tracedFrame = -1;
        if (tracedFrame < 0 && traceFrame >= 0 && (long long)frame.stats.frame >= traceFrame)
            tracedFrame = (long long)frame.stats.frame;
        const bool tracing = tracedFrame >= 0 && (long long)frame.stats.frame == tracedFrame;
        if (tracing)
        {
            // Register state per draw: the renderer's (end of the last frame) plus this frame's log.
            RegisterFile regs = renderer.Registers();
            size_t applied = 0;
            auto replay = [&](uint32_t end)
            {
                for (; applied < end && applied < frame.regWrites.size(); applied++)
                    if (frame.regWrites[applied].index == kRegClearAll)
                        regs.Clear();
                    else
                        regs.Set(frame.regWrites[applied].index, frame.regWrites[applied].value);
            };
            for (auto& d : frame.draws)
            {
                replay(d.regWritesEnd);
                RuntimeLog("[frame] draw prim %u src %u idx32 %d count %u base 0x%08X vs %016llx ps %016llx rt 0x%08X/0x%08X mode %u zctl 0x%08X zinfo 0x%08X\n",
                    d.primType, uint32_t(d.source), d.index32, d.indexCount, d.indexBase,
                    (unsigned long long)(d.vs ? d.vs->hash : 0), (unsigned long long)(d.ps ? d.ps->hash : 0),
                    regs[kRegRbSurfaceInfo], regs[kRegRbColorInfo], regs[kRegRbModeControl] & 7, regs[0x2200], regs[kRegRbDepthInfo]);
            }
            regs = renderer.Registers();
            applied = 0;
            for (auto& d : frame.draws)
            {
                replay(d.regWritesEnd);
                const RegisterFile& r = regs;
                RuntimeLog("[frame]  vte 0x%08X vp %08X %08X %08X %08X %08X %08X winoff 0x%08X scis 0x%08X 0x%08X blend 0x%08X mask 0x%08X\n",
                    r[0x2206], r[0x210F], r[0x2110], r[0x2111], r[0x2112], r[0x2113], r[0x2114], r[0x2080], r[0x2081], r[0x2082], r[0x2201], r[0x2104]);
                for (uint32_t i = 0; i < 18; i += 6) // fetch dwords 0-17: texture slots 0-2 / vertex slots 0-8
                    RuntimeLog("[frame]  fetch %2u: %08X %08X %08X %08X %08X %08X\n", i, r[0x4800 + i], r[0x4801 + i], r[0x4802 + i],
                        r[0x4803 + i], r[0x4804 + i], r[0x4805 + i]);
                if (d.vs)
                {
                    std::bitset<96> slots = ShaderVertexFetchSlots(*d.vs);
                    for (uint32_t slot = 0; slot < 96; slot++)
                    {
                        MemoryRange m;
                        if (slots[slot] && VertexFetchRange(r, slot, m))
                            RuntimeLog("[frame]  vertex slot %u: 0x%08X + %u\n", slot, m.physical, m.bytes);
                    }
                    for (uint32_t s : d.memory)
                        RuntimeLog("[frame]  snapshot %u\n", s);
                }
                for (uint32_t c = 20; c < 30; c++) // VS constants of the UI shaders (glyph rects)
                {
                    auto f = [&](uint32_t i) { return std::bit_cast<float>(r[0x4000 + c * 4 + i]); };
                    RuntimeLog("[frame]  c%u: %g %g %g %g\n", c, f(0), f(1), f(2), f(3));
                }
            }
            for (auto& r : frame.resolves)
                RuntimeLog("[frame] resolve @draw %u ctrl 0x%08X dest 0x%08X pitch 0x%08X info 0x%08X surf 0x%08X color 0x%08X depth 0x%08X clear 0x%08X zclear 0x%08X rect %d %d %d %d (%d)\n",
                    r.drawIndex, r.copyControl, r.destBase, r.destPitch, r.destInfo, r.surfaceInfo, r.colorInfo, r.depthInfo, r.colorClear, r.depthClear,
                    r.rect[0], r.rect[1], r.rect[2], r.rect[3], int(r.hasRect));
            RuntimeLog("[frame] frontbuffer 0x%08X\n", frame.frontbuffer);
        }
        // SCDA_DUMP_FRAME=<n>[,<n>...] (ascending): write the presented image of the first frame at or
        // after each n (the renderer may drop frames) to scda_frame_<frame>.bmp.
        static std::vector<uint64_t> dumpFrames = []
        {
            std::vector<uint64_t> v;
            for (const char* p = getenv("SCDA_DUMP_FRAME"); p && *p; p += strcspn(p, ",") + (p[strcspn(p, ",")] ? 1 : 0))
                v.push_back(strtoull(p, nullptr, 10));
            return v;
        }();
        static size_t nextDump = 0;
        // Partial Frames of the dumped guest frame arm the dump too (their resolves and draws feed
        // SCDA_DUMP_RESOLVES / SCDA_DUMP_DRAWS); the image is written by the rest of the frame.
        bool dumping = (nextDump < dumpFrames.size() && frame.stats.frame >= dumpFrames[nextDump]) || g_dumpKeyRequest;
        if (dumping)
        {
            renderer.DumpNextFrame("scda_frame_" + std::to_string(frame.stats.frame) + ".bmp");
            // SCDA_DUMP_BACKBUFFER=1: also the window image (post-processing, menu): scda_window_<n>.bmp.
            static const bool backBuffer = getenv("SCDA_DUMP_BACKBUFFER") != nullptr;
            if (backBuffer && !frame.partial)
                renderer.DumpNextBackBuffer("scda_window_" + std::to_string(frame.stats.frame) + ".bmp");
            if (!frame.partial)
                g_dumpKeyRequest = false;
            if (!frame.partial)
                while (nextDump < dumpFrames.size() && dumpFrames[nextDump] <= frame.stats.frame)
                    nextDump++;
        }
        dumping &= !frame.partial;
        // SCDA_DUMP_RAM=<n>[,<n>...] (ascending): at the first frame at or after each n, write every committed
        // guest page range to ramdump_<frame>.bin as records {u32 guest addr, u32 size (LE), bytes}. Racy
        // (guest threads keep running); good enough for value scans.
        static std::vector<uint64_t> ramFrames = []
        {
            std::vector<uint64_t> v;
            for (const char* p = getenv("SCDA_DUMP_RAM"); p && *p; p += strcspn(p, ",") + (p[strcspn(p, ",")] ? 1 : 0))
                v.push_back(strtoull(p, nullptr, 10));
            return v;
        }();
        static size_t nextRam = 0;
        if (!frame.partial && nextRam < ramFrames.size() && frame.stats.frame >= ramFrames[nextRam])
        {
            while (nextRam < ramFrames.size() && ramFrames[nextRam] <= frame.stats.frame)
                nextRam++;
            const std::string name = "ramdump_" + std::to_string(frame.stats.frame) + ".bin";
            if (FILE* f = fopen(name.c_str(), "wb"))
            {
                uint64_t total = 0;
                for (uint64_t a = 0; a < 0x100000000ull;)
                {
                    MEMORY_BASIC_INFORMATION mbi;
                    if (!VirtualQuery(g_base + a, &mbi, sizeof(mbi)))
                        break;
                    const uint64_t start = uint64_t((uint8_t*)mbi.BaseAddress - g_base);
                    uint64_t end = start + mbi.RegionSize;
                    if (end > 0x100000000ull)
                        end = 0x100000000ull;
                    if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                        for (uint64_t s = start; s < end; s += 0x1000000) // 16 MB records
                        {
                            const uint32_t addr = uint32_t(s), size = uint32_t(std::min<uint64_t>(end - s, 0x1000000));
                            fwrite(&addr, 4, 1, f);
                            fwrite(&size, 4, 1, f);
                            fwrite(g_base + s, 1, size, f);
                            total += size;
                        }
                    a = end;
                }
                fclose(f);
                RuntimeLog("[ramdump] %s: %llu MB\n", name.c_str(), (unsigned long long)(total >> 20));
            }
        }
        // Renderer busy time (Present = execute + present), reported on [frame] lines since the last one.
        static LARGE_INTEGER qpf = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
        static uint64_t busyTicks = 0, busyDraws = 0, busyFrames = 0;
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        TimelineEvent('R', frame.partial, uint32_t(frame.draws.size()));
        if (!replaying)
            FrameCaptureObserve(frame, renderer.Registers(), renderer.PresentedFrames(),
                [&](const std::string& path) { renderer.SaveHostState(path); });
        renderer.Present(frame);
        TimelineEvent('r', frame.partial);
        QueryPerformanceCounter(&t1);
        busyTicks += t1.QuadPart - t0.QuadPart;
        // A frame (or partial) that took over 100 ms to render: log it with the shader counters, so a
        // reported stutter can be matched to compiles (or ruled out).
        // Also where the time went: textures converted (CPU decode + create), host shader objects created,
        // memexport readback waits (RenderCost, reset every Frame).
        const RenderCost cost = TakeRenderCost();
        if (const double ms = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(qpf.QuadPart); ms > 100.0)
            RuntimeLog("[hitch] frame %llu render %.0f ms: shaders compiled %u failed %u pending %u, draws %u; textures %u (%.0f MB) %.0f ms, "
                "shader objects %u %.0f ms, memexport wait %.0f ms; all draws %.0f ms, resolves %.0f ms\n",
                (unsigned long long)frame.stats.frame, ms, ShaderCompilerCompileCount(), ShaderCompilerFailedCount(),
                ShaderCompilerPendingCount(), frame.stats.draws, cost.textures, double(cost.textureBytes) / (1 << 20), cost.textureMs,
                cost.shaders, cost.shaderMs, cost.exportMs, cost.drawMs, cost.resolveMs);
        busyDraws += renderer.LastDrawn();
        if (frame.partial)
            continue;
        busyFrames++;
        RouteFeedDraws(renderer.LastDrawn(), Frames().FramesEnded()); // SCDA_AUTOPRESS "wait:draws:<n>"
        static uint64_t presents = 0;
        static const ULONGLONG startTick = GetTickCount64();
        presents++;
        // SCDA_TRACE_PRESENT=1: one line per present (frame, draws, frontbuffer address, fallback).
        static const bool tracePresent = getenv("SCDA_TRACE_PRESENT") != nullptr;
        if (tracePresent)
            RuntimeLog("[present] %llu draws %u drawn %u skipped %u resolves %u fb %08X %s\n", (unsigned long long)frame.stats.frame, frame.stats.draws,
                renderer.LastDrawn(), renderer.LastSkipped(), frame.stats.resolves, frame.frontbuffer,
                renderer.LastPresentedFrontbuffer() ? "frontbuffer" : "target");
        if (dumping || tracing)
        {
            const double busyMs = 1000.0 * double(busyTicks) / double(qpf.QuadPart);
            RuntimeLog("[frame] %llu: drawn %u skipped %u resolved %u presented %s (present #%llu, %.1f s) render %.2f ms/frame %.2f us/draw"
                       " (partials %llu, dropped %llu)\n",
                (unsigned long long)frame.stats.frame, renderer.LastDrawn(), renderer.LastSkipped(), renderer.LastResolved(),
                renderer.LastPresentedFrontbuffer() ? "frontbuffer" : "target", (unsigned long long)presents, (GetTickCount64() - startTick) / 1000.0,
                busyFrames ? busyMs / double(busyFrames) : 0.0, busyDraws ? 1000.0 * busyMs / double(busyDraws) : 0.0,
                (unsigned long long)Frames().Partials(), (unsigned long long)Frames().Dropped());
            busyTicks = busyDraws = busyFrames = 0;
        }
        if (GetTickCount() - lastTitle > 500)
        {
            lastTitle = GetTickCount();
            // SCDA_TRACE_GAMMA=1: display-controller registers (0x1800-0x1FFF, CPU MMIO writes land in
            // the register file in guest memory) logged when they change.
            static const bool traceGamma = getenv("SCDA_TRACE_GAMMA") != nullptr;
            if (traceGamma)
            {
                static uint32_t last[0x800];
                for (uint32_t i = 0; i < 0x800; i++)
                    if (uint32_t v = GuestLoad32(kGpuRegBase + (0x1800 + i) * 4); v != last[i])
                    {
                        RuntimeLog("[gamma] frame %llu dc reg %04X = %08X (was %08X)\n", (unsigned long long)frame.stats.frame, 0x1800 + i, v, last[i]);
                        last[i] = v;
                    }
            }
            wchar_t title[200];
            swprintf(title, 200, L"Splinter Cell: Blacklist Recomp - frame %llu draws %u (drawn %u skipped %u) resolves %u shaders %u compiled %u failed %u",
                (unsigned long long)frame.stats.frame, frame.stats.draws, renderer.LastDrawn(), renderer.LastSkipped(),
                frame.stats.resolves, frame.stats.shaders,
                ShaderCompilerReadyCount(), ShaderCompilerFailedCount());
            SetWindowTextW(hwnd, title);
            // Leak watch: host memory and handles once a minute.
            static ULONGLONG lastMem = 0;
            if (GetTickCount64() - lastMem > 20000)
            {
                lastMem = GetTickCount64();
                PROCESS_MEMORY_COUNTERS_EX pmc{ sizeof(pmc) };
                DWORD handles = 0;
                GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
                GetProcessHandleCount(GetCurrentProcess(), &handles);
                std::string GuestAllocTagReport();
                RuntimeLog("[mem] %.0f s: working set %zu MB, private %zu MB, handles %lu, guest title %u MB; tags live/alloc/freed MB:%s\n",
                    (GetTickCount64() - startTick) / 1000.0, size_t(pmc.WorkingSetSize >> 20), size_t(pmc.PrivateUsage >> 20), handles,
                    uint32_t(GuestTitleAllocatedBytes() >> 20), GuestAllocTagReport().c_str());
            }
        }
    }
}

std::pair<uint32_t, uint32_t> WindowClientSize(uint32_t workW, uint32_t workH, uint32_t dpi)
{
    // 1280x720 at 100% scale, larger on scaled displays (150% -> 1920x1080).
    uint32_t w = std::max<uint32_t>(dpi, 96) * 1280 / 96 / 16 * 16, h = w * 9 / 16;
    if (w > workW || h > workH)
    {
        w = std::min(workW, workH * 16 / 9) / 16 * 16;
        h = w * 9 / 16;
    }
    return { w, h };
}

void HostWindowStart(const DisplaySettings& s)
{
    std::thread(WindowThread, s).detach();
    std::thread(RenderThread, s).detach();
}
