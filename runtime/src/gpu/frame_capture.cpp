// Frame capture / replay: see frame_capture.h.
#include <gpu/frame_capture.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <gpu/shader_cache.h>
#include <gpu_state.h>
#include <runtime.h>

namespace
{
constexpr uint32_t kMagic = 0x50414342; // "BCAP"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kPhysicalBytes = 0x20000000; // 512 MB

struct Writer
{
    FILE* f = nullptr;
    bool ok = true;
    void Bytes(const void* p, size_t n) { ok &= !n || fwrite(p, 1, n, f) == n; }
    template <class T> void Pod(const T& v) { Bytes(&v, sizeof(v)); }
    template <class T> void PodVector(const std::vector<T>& v)
    {
        Pod(uint64_t(v.size()));
        Bytes(v.data(), v.size() * sizeof(T));
    }
};

struct Reader
{
    FILE* f = nullptr;
    bool ok = true;
    void Bytes(void* p, size_t n) { ok &= !n || fread(p, 1, n, f) == n; }
    template <class T> T Pod()
    {
        T v{};
        Bytes(&v, sizeof(v));
        return v;
    }
    template <class T> void PodVector(std::vector<T>& v)
    {
        const uint64_t n = Pod<uint64_t>();
        if (!ok || n > (1ull << 32))
        {
            ok = false;
            return;
        }
        v.resize(size_t(n));
        Bytes(v.data(), v.size() * sizeof(T));
    }
};

struct Config
{
    std::string dir;
    uint64_t frame = 0, count = 3;
};

const Config& CaptureConfig()
{
    static const Config c = []
    {
        Config c;
        if (const char* s = getenv("SCDA_CAPTURE"))
        {
            const char* comma = strchr(s, ',');
            if (comma)
            {
                c.dir.assign(s, comma);
                unsigned long long frame = 0, count = 3;
                sscanf(comma + 1, "%llu,%llu", &frame, &count);
                c.frame = frame;
                c.count = std::max<unsigned long long>(count, 1);
            }
        }
        return c;
    }();
    return c;
}

void WriteShader(Writer& w, const ShaderBlob* b)
{
    w.Pod(uint8_t(b->type));
    w.Pod(b->hash);
    std::vector<uint32_t> be(b->ucode.size());
    for (size_t i = 0; i < be.size(); i++)
        be[i] = _byteswap_ulong(b->ucode[i]);
    w.PodVector(be);
}

void WriteFrame(Writer& w, const Frame& f, std::unordered_map<uint64_t, bool>& shadersWritten)
{
    // Shaders first (only the ones not written yet), so the reader can resolve the draw hashes.
    std::vector<const ShaderBlob*> fresh;
    for (const DrawCall& d : f.draws)
        for (const ShaderBlob* b : { d.vs, d.ps })
            if (b && shadersWritten.emplace(b->hash, true).second)
                fresh.push_back(b);
    w.Pod(uint64_t(fresh.size()));
    for (const ShaderBlob* b : fresh)
        WriteShader(w, b);

    w.Pod(f.stats);
    w.Pod(uint8_t(f.partial));
    w.Pod(f.frontbuffer);
    w.Pod(f.frontbufferSize);
    w.PodVector(f.regWrites);
    w.PodVector(f.resolves);
    w.PodVector(f.queries);
    w.PodVector(f.fences);
    w.Pod(uint64_t(f.memory.size()));
    for (const Frame::Snapshot& s : f.memory)
    {
        w.Pod(s.key);
        w.Pod(s.id);
        w.PodVector(s.Bytes());
    }
    w.Pod(uint64_t(f.draws.size()));
    for (const DrawCall& d : f.draws)
    {
        w.Pod(d.primType);
        w.Pod(d.indexCount);
        w.Pod(uint8_t(d.source));
        w.Pod(uint8_t(d.index32));
        w.Pod(d.indexBase);
        w.Pod(d.indexBytes);
        w.Pod(d.indexEndian);
        w.PodVector(d.immediateIndices);
        w.PodVector(d.memory);
        w.Pod(d.indexSnapshot);
        w.Pod(d.vs ? d.vs->hash : 0ull);
        w.Pod(d.ps ? d.ps->hash : 0ull);
        w.Pod(d.regWritesEnd);
        w.Pod(d.constantsHash);
    }
}

bool ReadFrame(Reader& r, Frame& f, std::unordered_map<uint64_t, const ShaderBlob*>& shaders,
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint8_t>>>& snapshotsById)
{
    const uint64_t shaderCount = r.Pod<uint64_t>();
    for (uint64_t i = 0; r.ok && i < shaderCount; i++)
    {
        const ShaderType type = ShaderType(r.Pod<uint8_t>());
        const uint64_t hash = r.Pod<uint64_t>();
        std::vector<uint32_t> be;
        r.PodVector(be);
        const ShaderBlob* b = r.ok ? ShaderCacheInsert(type, be.data(), uint32_t(be.size())) : nullptr;
        if (!b || b->hash != hash)
        {
            RuntimeLog("[replay] shader %016llx: hash mismatch after insert\n", (unsigned long long)hash);
            return false;
        }
        shaders[hash] = b;
    }
    f.stats = r.Pod<FrameStats>();
    f.partial = r.Pod<uint8_t>() != 0;
    f.frontbuffer = r.Pod<uint32_t>();
    f.frontbufferSize = r.Pod<uint32_t>();
    r.PodVector(f.regWrites);
    r.PodVector(f.resolves);
    r.PodVector(f.queries);
    r.PodVector(f.fences);
    const uint64_t snapshots = r.Pod<uint64_t>();
    for (uint64_t i = 0; r.ok && i < snapshots; i++)
    {
        Frame::Snapshot s;
        s.key = r.Pod<uint64_t>();
        s.id = r.Pod<uint64_t>();
        std::vector<uint8_t> bytes;
        r.PodVector(bytes);
        // Frames share unchanged snapshots (same id): keep sharing them, the renderer skips re-uploads by id.
        auto& shared = snapshotsById[s.id];
        if (!shared)
            shared = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
        s.data = shared;
        f.memory.push_back(std::move(s));
    }
    const uint64_t draws = r.Pod<uint64_t>();
    for (uint64_t i = 0; r.ok && i < draws; i++)
    {
        DrawCall d;
        d.primType = r.Pod<uint32_t>();
        d.indexCount = r.Pod<uint32_t>();
        d.source = IndexSource(r.Pod<uint8_t>());
        d.index32 = r.Pod<uint8_t>() != 0;
        d.indexBase = r.Pod<uint32_t>();
        d.indexBytes = r.Pod<uint32_t>();
        d.indexEndian = r.Pod<uint32_t>();
        r.PodVector(d.immediateIndices);
        r.PodVector(d.memory);
        d.indexSnapshot = r.Pod<int32_t>();
        const uint64_t vs = r.Pod<uint64_t>(), ps = r.Pod<uint64_t>();
        d.vs = vs ? shaders[vs] : nullptr;
        d.ps = ps ? shaders[ps] : nullptr;
        if ((vs && !d.vs) || (ps && !d.ps))
        {
            RuntimeLog("[replay] draw %llu: shader %016llx/%016llx not in the capture\n", (unsigned long long)i,
                (unsigned long long)vs, (unsigned long long)ps);
            return false;
        }
        d.regWritesEnd = r.Pod<uint32_t>();
        d.constantsHash = r.Pod<uint64_t>();
        f.draws.push_back(std::move(d));
    }
    return r.ok;
}

// Capture in progress (render thread only).
struct Capture
{
    Writer w;
    std::unordered_map<uint64_t, bool> shadersWritten;
    uint64_t frames = 0;
    bool active = false, done = false;
};
} // namespace

void FrameCaptureObserve(const Frame& frame, const RegisterFile& regs, uint64_t presented)
{
    const Config& c = CaptureConfig();
    static Capture cap;
    if (c.dir.empty() || cap.done)
        return;
    const uint64_t first = c.frame + 1 >= c.count ? c.frame + 1 - c.count : 0;
    if (!cap.active)
    {
        // Start on a guest frame boundary: the first Frame of a guest frame >= first. Partials come
        // before the rest of their guest frame, so the previous Frame must have been non-partial;
        // approximated by starting at any Frame whose guest frame number reached `first`.
        if (frame.stats.frame < first)
            return;
        std::filesystem::create_directories(c.dir);
        // Physical memory first: the frames' textures are read from it.
        const std::string memPath = c.dir + "/physical.bin";
        if (FILE* m = fopen(memPath.c_str(), "wb"))
        {
            const size_t n = fwrite(GuestPtr(GuestPhysical(0)), 1, kPhysicalBytes, m);
            fclose(m);
            RuntimeLog("[capture] %s: %zu MB\n", memPath.c_str(), n >> 20);
        }
        const std::string path = c.dir + "/capture.bin";
        cap.w.f = fopen(path.c_str(), "wb");
        if (!cap.w.f)
        {
            RuntimeLog("[capture] cannot write %s\n", path.c_str());
            cap.done = true;
            return;
        }
        cap.w.Pod(kMagic);
        cap.w.Pod(kVersion);
        cap.w.Pod(presented);
        cap.w.Bytes(regs.Data(), RegisterFile::kCount * sizeof(uint32_t));
        cap.active = true;
        RuntimeLog("[capture] start at guest frame %llu (presented %llu) -> %s\n", (unsigned long long)frame.stats.frame,
            (unsigned long long)presented, path.c_str());
    }
    cap.w.Pod(uint8_t(1)); // another frame follows
    WriteFrame(cap.w, frame, cap.shadersWritten);
    cap.frames++;
    if (!cap.w.ok) // disk full or similar: stop at once, the file is unusable
    {
        fclose(cap.w.f);
        cap.active = false;
        cap.done = true;
        RuntimeLog("[capture] WRITE ERROR after %llu Frames: capture abandoned\n", (unsigned long long)cap.frames);
        return;
    }
    if (!frame.partial && frame.stats.frame >= c.frame)
    {
        cap.w.Pod(uint8_t(0));
        const bool ok = cap.w.ok;
        fclose(cap.w.f);
        cap.active = false;
        cap.done = true;
        RuntimeLog("[capture] done: %llu Frames, last guest frame %llu, %s\n", (unsigned long long)cap.frames,
            (unsigned long long)frame.stats.frame, ok ? "ok" : "WRITE ERROR");
    }
}

const std::string& FrameReplayDir()
{
    static const std::string dir = getenv("SCDA_REPLAY") ? getenv("SCDA_REPLAY") : "";
    return dir;
}

bool FrameReplayLoad(const std::string& dir, FrameCaptureState& out)
{
    const std::string memPath = dir + "/physical.bin";
    if (FILE* m = fopen(memPath.c_str(), "rb"))
    {
        const size_t n = fread(GuestPtr(GuestPhysical(0)), 1, kPhysicalBytes, m);
        fclose(m);
        RuntimeLog("[replay] %s: %zu MB\n", memPath.c_str(), n >> 20);
    }
    else
        RuntimeLog("[replay] no %s: textures will be empty\n", memPath.c_str());
    const std::string path = dir + "/capture.bin";
    Reader r{ fopen(path.c_str(), "rb") };
    if (!r.f)
    {
        RuntimeLog("[replay] cannot open %s\n", path.c_str());
        return false;
    }
    bool ok = r.Pod<uint32_t>() == kMagic && r.Pod<uint32_t>() == kVersion;
    out.presented = r.Pod<uint64_t>();
    std::vector<uint32_t> regs(RegisterFile::kCount);
    r.Bytes(regs.data(), regs.size() * sizeof(uint32_t));
    for (uint32_t i = 0; i < RegisterFile::kCount; i++)
        out.regs.Set(i, regs[i]);
    std::unordered_map<uint64_t, const ShaderBlob*> shaders;
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint8_t>>> snapshots;
    while (ok && r.ok && r.Pod<uint8_t>() == 1)
    {
        Frame f;
        ok = ReadFrame(r, f, shaders, snapshots);
        out.frames.push_back(std::move(f));
    }
    fclose(r.f);
    ok &= r.ok;
    RuntimeLog("[replay] %s: %zu Frames, presented %llu, %zu shaders, %s\n", path.c_str(), out.frames.size(),
        (unsigned long long)out.presented, shaders.size(), ok ? "ok" : "BAD FILE");
    return ok;
}
