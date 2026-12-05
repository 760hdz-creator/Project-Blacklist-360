// Frame capture / replay (renderer development): record a few guest frames once, then re-execute them
// in a fresh process in seconds instead of replaying the game route to that point.
//
// Capture: SCDA_CAPTURE=<dir>,<frame>[,<count>] (count default 3). At the first non-partial guest frame
// >= frame - count + 1 the render thread writes <dir>/capture.bin: the renderer's register file and
// presented counter, then every Frame (partials included) up to and including guest frame <frame>, with
// their vertex/index snapshots and the microcode of every shader they draw with, and <dir>/physical.bin
// (the 512 MB physical memory view at that moment: textures are read live from it) and <dir>/host.bin (v2:
// EDRAM stand-in targets and resolve copies, so a replay matches without warm-up frames).
// Replay: SCDA_REPLAY=<dir> (game image argument still required for paths; the title never starts):
// the render thread loads the capture, executes its Frames in order with the usual debug env vars
// (SCDA_DUMP_FRAME / SCDA_DUMP_DRAWS / SCDA_HLSL_OVERRIDE / traces ...) and exits the process.
// Dump only the last frame: earlier ones rebuild host-only state (EDRAM targets, resolve copies).
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
#include <gpu/frame_queue.h>

struct FrameCaptureState
{
    RegisterFile regs;
    uint64_t presented = 0;
    std::vector<Frame> frames;
};

// Render thread, after PopFrame and before Present. Returns after writing (blocks the renderer).
// saveHostState(path): writes the renderer's host-only state (host.bin) when the capture starts.
void FrameCaptureObserve(const Frame& frame, const RegisterFile& regs, uint64_t presented,
    const std::function<void(const std::string&)>& saveHostState);
// Windows Compression API (XPRESS_HUFF, cabinet.dll) for the big capture files: a u64 raw size, a u64
// packed size, then the packed bytes. ReadPacked fails (false) on a short or corrupt record.
bool WritePacked(FILE* f, const void* data, size_t bytes);
bool ReadPacked(FILE* f, std::vector<uint8_t>& out);
// SCDA_REPLAY directory, or empty.
const std::string& FrameReplayDir();
// Loads <dir>/capture.bin (shaders inserted into the shader cache) and copies <dir>/physical.bin into
// guest physical memory. False (logged) on a bad file.
bool FrameReplayLoad(const std::string& dir, FrameCaptureState& out);
