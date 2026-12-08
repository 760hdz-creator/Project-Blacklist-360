// XAudio render driver HLE. The game registers a client callback that the audio hardware calls
// each time it consumes a frame (256 samples, 48 kHz: ~5.33 ms). The pump calls it on its own
// guest context so the game's mixer keeps running. Submitted frames are downmixed to stereo and
// queued on an XAudio2 source voice (none when headless or no device: frames are dropped).
// shortcut: QPC paces the pump, not the device; drift costs a dropped or late frame now and then.
// SCDA_DUMP_AUDIO=<file.wav> writes every submitted frame (6 channels, float) for checks.
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <runtime.h>
#include <settings.h>
#include <thread_context.h>
#include <title.h>
#include <watchdog.h>


constexpr uint32_t kDriverHandle = 0x41550000; // + client slot
constexpr uint32_t kAudioThreadId = 0x101;
constexpr int kMaxClients = 8;

// Render clients: one per guest XAudio engine. Blacklist runs two at once (Bink's and the Dare sound
// engine's); the hardware mixes every client's frame. Only the last one ran before, so video sound
// (the first engine) starved: no sound in the intro (2026-12-03 test play).
struct Client
{
    std::atomic<uint32_t> callback{ 0 }, arg{ 0 };
};
static Client g_clients[kMaxClients];
static std::atomic<bool> g_pumpStarted;
static void FlushMix();

// Output health, logged every 30 s when anything went wrong (stutter reports from tester logs):
// underruns = the host voice had nothing queued when the next frame arrived (audible gap),
// drops = the queue was full and the frame was thrown away (audible skip), late = pump ticks more
// than 2 frames (~11 ms) behind schedule (the guest callback or the thread was slow).
static uint32_t g_underruns, g_drops, g_lateTicks;
static double g_maxLateMs;
static bool g_voiceFed;
static void AudioHealthReport();

// A title thread (title.h): it stops with the title; the next instance's client registration
// starts it again on the same guest context (service region, allocated once).
static DWORD WINAPI AudioPump(void*)
{
    static PPCContext* ctx;
    static PPCContext initial;
    if (!ctx)
    {
        ctx = new PPCContext{};
        InitThreadContext(*ctx, 0, kAudioThreadId, 0, true);
        initial = *ctx;
    }
    *ctx = initial;
    WatchdogRegisterThread(kAudioThreadId, ctx);
    TitleThreadRegister(kAudioThreadId);
    LARGE_INTEGER freq, next, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&next);
    const LONGLONG period = freq.QuadPart * 256 / 48000;
    LONGLONG reportAt = next.QuadPart + freq.QuadPart * 30;
    for (;;)
    {
        QueryPerformanceCounter(&now);
        if (now.QuadPart < next.QuadPart)
        {
            TitleSleep(1);
            continue;
        }
        if (now.QuadPart > next.QuadPart + period * 2)
        {
            g_lateTicks++;
            g_maxLateMs = std::max(g_maxLateMs, double(now.QuadPart - next.QuadPart) * 1000.0 / double(freq.QuadPart));
        }
        if (now.QuadPart >= reportAt)
        {
            reportAt = now.QuadPart + freq.QuadPart * 30;
            AudioHealthReport();
        }
        next.QuadPart += period;
        if (now.QuadPart > next.QuadPart + period * 8)
            next.QuadPart = now.QuadPart + period;
        // Each client renders and submits its frame from its callback; the frames are summed, then output.
        for (Client& c : g_clients)
            if (uint32_t cb = c.callback.load())
            {
                ctx->r3.u64 = c.arg.load();
                (PPC_LOOKUP_FUNC(g_base, cb))(*ctx, g_base);
            }
        FlushMix();
    }
}

// Title relaunch (the pump has stopped with the title): the new instance registers its own clients.
void AudioReset()
{
    for (Client& c : g_clients)
        c.callback = 0;
    g_pumpStarted = false;
}

// XAudioRegisterRenderDriverClient(Callback* {u32 function, u32 argument}, u32* Driver)
SCDA_IMPORT(XAudioRegisterRenderDriverClient)
{
    uint32_t info = ctx.r3.u32, pDriver = ctx.r4.u32;
    int slot = 0;
    while (slot < kMaxClients && g_clients[slot].callback.load())
        slot++;
    if (slot == kMaxClients)
    {
        RuntimeLog("[audio] too many render clients\n");
        ctx.r3.u64 = 0x80004005;
        return;
    }
    // The hardware hands the callback a pointer to a cell holding the argument, not the argument
    // itself (Xenia: wrapped_callback_arg; Conviction's callback does `this = *r3`).
    const uint32_t cell = GuestAllocVirtual(4, 4);
    GuestStore32(cell, GuestLoad32(info + 4));
    g_clients[slot].arg = cell;
    g_clients[slot].callback = GuestLoad32(info);
    GuestStore32(pDriver, kDriverHandle + slot);
    RuntimeLog("[audio] client %d callback 0x%08X arg 0x%08X\n", slot, GuestLoad32(info), cell);
    if (!g_pumpStarted.exchange(true))
        CloseHandle(CreateThread(nullptr, 16 * 1024 * 1024, AudioPump, nullptr, 0, nullptr));
    ctx.r3.u64 = 0;
}

// XAudioUnregisterRenderDriverClient(Driver)
SCDA_IMPORT(XAudioUnregisterRenderDriverClient)
{
    const uint32_t slot = ctx.r3.u32 - kDriverHandle;
    if (slot < uint32_t(kMaxClients))
        g_clients[slot].callback = 0;
    RuntimeLog("[audio] client %d unregistered\n", int(slot));
    ctx.r3.u64 = 0;
}

// A frame: 6 channels (FL FR C LFE BL BR) one after another, 256 big-endian floats each.
constexpr int kFrameSamples = 256, kFrameChannels = 6;

// 6 interleaved channels -> stereo.
void AudioDownmix(const float* six, float* stereo)
{
    constexpr float k = 0.7071f;
    for (int i = 0; i < kFrameSamples; i++)
    {
        const float* f = &six[i * kFrameChannels];
        stereo[i * 2] = f[0] + k * f[2] + k * f[4];
        stereo[i * 2 + 1] = f[1] + k * f[2] + k * f[5];
    }
}

// Planar big-endian 6 channels -> interleaved host floats (6ch) and a stereo downmix.
void AudioConvertFrame(const uint8_t* guest, float* six, float* stereo)
{
    const uint32_t* in = reinterpret_cast<const uint32_t*>(guest);
    for (int c = 0; c < kFrameChannels; c++)
        for (int i = 0; i < kFrameSamples; i++)
        {
            uint32_t v = __builtin_bswap32(in[c * kFrameSamples + i]);
            memcpy(&six[i * kFrameChannels + c], &v, 4);
        }
    AudioDownmix(six, stereo);
}

// Host output: one 48 kHz stereo float source voice, buffers from a ring XAudio2 reads in place.
namespace
{
constexpr int kRing = 32, kMaxQueued = 16;
std::mutex g_outLock;
bool g_outTried;
IXAudio2* g_xaudio;
IXAudio2SourceVoice* g_voice;
float g_ring[kRing][kFrameSamples * 2];
int g_ringNext;
FILE* g_dump;
uint32_t g_dumpFrames;

void OpenOutput()
{
    g_outTried = true;
    if (const char* path = getenv("SCDA_DUMP_AUDIO"))
        if ((g_dump = fopen(path, "wb")))
        {
            static const uint8_t header[44] = {};
            fwrite(header, 1, 44, g_dump);
        }
    if (getenv("SCDA_HEADLESS") || getenv("SCDA_NO_AUDIO"))
        return;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IXAudio2MasteringVoice* master;
    WAVEFORMATEX fmt{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
    if (FAILED(XAudio2Create(&g_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(g_xaudio->CreateMasteringVoice(&master)) ||
        FAILED(g_xaudio->CreateSourceVoice(&g_voice, &fmt)) || FAILED(g_voice->Start()))
    {
        RuntimeLog("[audio] no host output device: silent\n");
        g_voice = nullptr;
        return;
    }
    g_voice->SetVolume(AudioVolumeSetting() / 100.0f);
    RuntimeLog("[audio] XAudio2 output 48000 Hz stereo, volume %u%%\n", AudioVolumeSetting());
}
}

static void AudioHealthReport()
{
    std::lock_guard lock(g_outLock);
    if (g_underruns || g_drops || g_lateTicks)
        RuntimeLog("[audio] last 30 s: %u underruns, %u dropped frames, %u late ticks (worst %.0f ms)\n",
                   g_underruns, g_drops, g_lateTicks, g_maxLateMs);
    g_underruns = g_drops = g_lateTicks = 0;
    g_maxLateMs = 0;
}

void AudioSetVolume(float volume)
{
    std::lock_guard lock(g_outLock);
    if (g_voice)
        g_voice->SetVolume(std::clamp(volume, 0.0f, 1.0f));
}

namespace
{
// RIFF header for g_dumpFrames frames of 6-channel float, rewritten after each frame so a killed
// run still leaves a valid file.
void WriteDumpHeader()
{
    uint32_t data = g_dumpFrames * kFrameSamples * kFrameChannels * 4;
    struct
    {
        char riff[4]; uint32_t size; char wave[4], fmt[4]; uint32_t fmtSize;
        uint16_t tag, channels; uint32_t rate, bytesPerSec; uint16_t align, bits;
        char dataTag[4]; uint32_t dataSize;
    } h{{'R','I','F','F'}, 36 + data, {'W','A','V','E'}, {'f','m','t',' '}, 16, 3, kFrameChannels,
        48000, 48000 * kFrameChannels * 4, kFrameChannels * 4, 32, {'d','a','t','a'}, data};
    static_assert(sizeof(h) == 44);
    fseek(g_dump, 0, SEEK_SET);
    fwrite(&h, 1, 44, g_dump);
    fseek(g_dump, 0, SEEK_END);
}
}

// Sum of the clients' frames for the current tick (interleaved 6 channels), output by FlushMix.
static float g_mix[kFrameSamples * kFrameChannels];
static int g_mixClients;

// XAudioSubmitRenderDriverFrame(Driver, Samples)
SCDA_IMPORT(XAudioSubmitRenderDriverFrame)
{
    float six[kFrameSamples * kFrameChannels], stereo[kFrameSamples * 2];
    std::lock_guard lock(g_outLock);
    if (ctx.r4.u32)
    {
        AudioConvertFrame(static_cast<const uint8_t*>(GuestPtr(ctx.r4.u32)), six, stereo);
        for (int i = 0; i < kFrameSamples * kFrameChannels; i++)
            g_mix[i] = g_mixClients ? g_mix[i] + six[i] : six[i];
        g_mixClients++;
    }
    ctx.r3.u64 = 0;
}

// One tick's mix to the host voice (and the dump). Nothing submitted: nothing output, as before.
static void FlushMix()
{
    std::lock_guard lock(g_outLock);
    if (!g_outTried)
        OpenOutput();
    if (!g_mixClients)
        return;
    g_mixClients = 0;
    if (!g_voice && !g_dump)
        return;
    float* stereo = g_ring[g_ringNext];
    AudioDownmix(g_mix, stereo);
    if (g_dump)
    {
        fwrite(g_mix, sizeof(g_mix), 1, g_dump);
        g_dumpFrames++;
        WriteDumpHeader();
    }
    XAUDIO2_VOICE_STATE state;
    if (!g_voice)
        return;
    g_voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    if (state.BuffersQueued == 0 && g_voiceFed)
        g_underruns++;
    if (state.BuffersQueued >= kMaxQueued)
        g_drops++;
    else
    {
        g_voiceFed = true;
        XAUDIO2_BUFFER buffer{};
        buffer.AudioBytes = sizeof(g_ring[0]);
        buffer.pAudioData = reinterpret_cast<const BYTE*>(stereo);
        g_voice->SubmitSourceBuffer(&buffer);
        g_ringNext = (g_ringNext + 1) % kRing;
    }
}

SCDA_IMPORT(XAudioGetSpeakerConfig)
{
    GuestStore32(ctx.r3.u32, 0x00010001);
    ctx.r3.u64 = 0;
}

// XAudioGetVoiceCategoryVolume(Category, float* Volume)
SCDA_IMPORT(XAudioGetVoiceCategoryVolume)
{
    GuestStore32(ctx.r4.u32, 0x3F800000);
    ctx.r3.u64 = 0;
}

// XAudioGetVoiceCategoryVolumeChangeMask(Driver, u32* Mask)
SCDA_IMPORT(XAudioGetVoiceCategoryVolumeChangeMask)
{
    if (ctx.r4.u32)
        GuestStore32(ctx.r4.u32, 0);
    ctx.r3.u64 = 0;
}
