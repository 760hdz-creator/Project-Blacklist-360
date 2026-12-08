#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <runtime.h>
#include <gpu/draw_state.h>
#include <gpu/shader_compiler.h>
#include <gpu/xenos/translate.h>
#include <perf.h>

// Bump when the translator or shader_common changes: old disk entries are then ignored.
static constexpr uint32_t kTranslatorVersion = 32; // v32: texel offsets in guest texels (Dims2DSlot); v31: 7e3 rounding (g_ColorClamp bits 4-7); v30: cube returns hardware T, S, 2*ma (register LOD from T); v29: PS depth export (oDepth -> SV_Depth); v28: fresh v33-v35 (setp_*_push, vfetch index floor, X3511 loop fallback), cube direction, light list; v27: tx_coord_denorm (fresh 081f0f3), colour exp bias + tfetch exp_adjust (fresh 4ffcc99); v26: PS memexport (MemExport, u7 window), param-gen integer pixel for memexport PS; v25: VS memexport log; v25: memory export (eA/eM# -> g_MemExportLog u7); v24: sky nudge only for w > 0 (behind-camera vertices); v22: user clip planes (v21: far-only sky depth nudge in XenosViewport; v20: PRED_SET_INV 1 -> 0)
static constexpr uint32_t kCacheMagic = 0x53444353; // "SCDS"

struct CacheHeader
{
    uint32_t magic, version, type, size;
    uint64_t hash, checksum;
};

static std::mutex g_mutex;
static std::unordered_map<uint64_t, std::unique_ptr<CompiledShader>> g_compiled;
static std::atomic<uint32_t> g_compileCount, g_failedCount, g_readyCount; // async workers too

static uint64_t Fnv1a(const uint8_t* p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// Blacklist depth of field composite (ps c4f316a8, STATE.md 2026-12-05 face bleed). Its far-blur layer (s1,
// 300x180) is a plain downsample, so a bright in-focus face bleeds into the dark background beside it as
// quarter-size blocks (the console look, very visible in close-ups). The patch upsamples that layer edge-aware:
// of 4x4 tent taps, those much brighter than this pixel's sharp colour (s4, r3) lose their weight; lights and
// the rest of the blur keep their look. SCDA_DOF_BLEED=1 keeps the game's composite.
// Graphics > Effects (DisplaySettings, d3d11_renderer.cpp SetGameFx) reach these patches through g_SharedPad:
// bits 0-7 bloom percent (bright pass ba78c0c5 output x percent / 100), bit 8 depth of field off (the DOF
// composite returns its sharp input). Patched shaders get their own cache name (CachePath, "p2").
static constexpr uint64_t kDofCompositePs = 0xc4f316a83765c6cfull, kBloomBrightPassPs = 0xba78c0c502510438ull;
static bool DofPatchOn(uint64_t hash)
{
    static const bool off = getenv("SCDA_DOF_BLEED") != nullptr;
    return hash == kDofCompositePs && !off;
}
static bool Patched(uint64_t hash) { return hash == kDofCompositePs || hash == kBloomBrightPassPs; }

// Inserts text after the line holding anchor (once); false when the anchor is missing.
static bool InsertAfterLine(std::string& hlsl, const std::string& anchor, const std::string& text)
{
    const size_t at = hlsl.find(anchor);
    if (at == std::string::npos)
        return false;
    hlsl.insert(hlsl.find('\n', at) + 1, text);
    return true;
}

static void PatchHlsl(uint64_t hash, std::string& hlsl)
{
    if (hash == kBloomBrightPassPs)
    {
        const std::string out = "oC0.xyz = r1.yzw * r1.xxx;";
        const size_t at = hlsl.find(out);
        if (at == std::string::npos)
            printf("[shader] %016llx: bloom patch site not found, left as is\n", (unsigned long long)hash);
        else
            hlsl.replace(at, out.size(), "oC0.xyz = r1.yzw * r1.xxx * (float(g_SharedPad & 255u) / 100.0);");
        return;
    }
    if (hash != kDofCompositePs)
        return;
    // Depth of field off: the composite returns its sharp input (s4, fetched first into r3).
    if (!InsertAfterLine(hlsl, "r3.xyz = tfetch2D(s4_", "\tconst float3 fxSharp = r3.xyz;\n") ||
        !InsertAfterLine(hlsl, "oC0.w = 1.0;", "\tif (g_SharedPad & 0x100u) oC0.xyz = fxSharp;\n"))
        printf("[shader] %016llx: DOF off patch site not found\n", (unsigned long long)hash);
    if (!DofPatchOn(hash))
        return;
    const std::string fetch = "r6.xyz = tfetch2D(s1_Texture2DDescriptorIndex, s1_SamplerDescriptorIndex, r0.xy, float2(0, 0)).xyz;";
    const size_t at = hlsl.find(fetch), sharp = hlsl.find("r3.xyz = tfetch2D(s4_");
    if (at == std::string::npos || sharp == std::string::npos || sharp > at)
    {
        printf("[shader] %016llx: DOF patch site not found, left as is\n", (unsigned long long)hash);
        return;
    }
    hlsl.replace(at, fetch.size(), R"({
		const float2 qd = Dims2D(s1_Texture2DDescriptorIndex);
		const float2 qp = r0.xy * qd - 0.5;
		const float2 qf = frac(qp);
		const float2 qb = (floor(qp) + 0.5) / qd;
		const float lp = dot(r3.xyz, float3(0.3, 0.59, 0.11));
		float3 acc = 0.0; float wsum = 0.0;
		[unroll] for (int k = 0; k < 16; k++)
		{
			const float2 o = float2(k & 3, k >> 2) - 1.0;
			const float2 t = max(0.0, 1.5 - abs(o - qf));
			const float3 c = tfetch2D(s1_Texture2DDescriptorIndex, s1_SamplerDescriptorIndex, qb + o / qd, float2(0, 0)).xyz;
			const float lt = dot(c, float3(0.3, 0.59, 0.11));
			const float w = t.x * t.y * exp(-3.0 * max(0.0, lt - lp) / (lp + 0.02)) + 1e-6;
			acc += w * c; wsum += w;
		}
		r6.xyz = acc / wsum;
	})");
}

static std::filesystem::path CachePath(const ShaderBlob& blob, const std::filesystem::path& dir)
{
    char name[64];
    snprintf(name, sizeof(name), "%016llx.%s.v%u%s.dxbc", (unsigned long long)blob.hash,
        blob.type == ShaderType::Pixel ? "ps" : "vs", kTranslatorVersion, Patched(blob.hash) ? (DofPatchOn(blob.hash) || blob.hash != kDofCompositePs ? "p2" : "p2n") : "");
    return dir / name;
}

// Loads a cache entry; any mismatch (size, header, checksum, DXBC magic) means "not cached".
static bool LoadCached(const ShaderBlob& blob, const std::filesystem::path& path, std::vector<uint8_t>& out)
{
    std::ifstream f(path, std::ios::binary);
    CacheHeader h{};
    if (!f || !f.read((char*)&h, sizeof(h)))
        return false;
    if (h.magic != kCacheMagic || h.version != kTranslatorVersion || h.type != uint32_t(blob.type) || h.hash != blob.hash ||
        h.size < 4 || h.size > 16u << 20)
        return false;
    out.resize(h.size);
    if (!f.read((char*)out.data(), h.size) || Fnv1a(out.data(), out.size()) != h.checksum || memcmp(out.data(), "DXBC", 4) != 0)
    {
        out.clear();
        return false;
    }
    return true;
}

static void StoreCached(const ShaderBlob& blob, const std::filesystem::path& path, const std::vector<uint8_t>& code)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    CacheHeader h{ kCacheMagic, kTranslatorVersion, uint32_t(blob.type), uint32_t(code.size()), blob.hash, Fnv1a(code.data(), code.size()) };
    // Write to a temp file and rename, so a crash mid-write never leaves a half entry under the real name.
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write((const char*)&h, sizeof(h));
        f.write((const char*)code.data(), code.size());
        if (!f)
            return;
    }
    std::filesystem::rename(tmp, path, ec);
}

// fxc on translated HLSL. A loop fxc cannot unroll because it holds gradient samples (X3511, X3570)
// is compiled again as a real loop with mip-0 samples (SCDA_LOOP_FALLBACK). Three Conviction PS
// (Market, Museum) failed without it (climb/vault prompt drawn as a white box, 2026-11-04); the failed
// attempt takes ~2 s once, then the result is in the disk cache.
static std::vector<uint8_t> CompileTranslated(const ShaderBlob& blob, const std::string& translated, std::string* err)
{
    std::string hlsl = translated;
    PatchHlsl(blob.hash, hlsl); // every compile path (Compile, the batch warm-up) goes through here
    std::vector<uint8_t> code = CompileHlsl(hlsl, blob.type == ShaderType::Pixel, err);
    if (code.empty() && (err->find("X3511") != std::string::npos || err->find("X3570") != std::string::npos))
    {
        std::string err2;
        code = CompileHlsl("#define SCDA_LOOP_FALLBACK\n" + hlsl, blob.type == ShaderType::Pixel, &err2);
        if (!code.empty())
            RuntimeLog("[shader] %016llx.%s: compiled with the loop fallback (mip-0 samples)\n", (unsigned long long)blob.hash,
                blob.type == ShaderType::Pixel ? "ps" : "vs");
        else
            *err += "\nloop fallback: " + err2;
    }
    return code;
}

static void Compile(const ShaderBlob& blob, CompiledShader& out)
{
    BL_ZONE_C("shader compile", BL_COLOR_SHADER);
    g_compileCount++;
    const char* stage = blob.type == ShaderType::Pixel ? "ps" : "vs";
    TranslateResult t = TranslateShader(blob);
    if (!t.ok)
    {
        g_failedCount++;
        printf("[shader] %016llx.%s: translate failed: %s\n", (unsigned long long)blob.hash, stage, t.error.c_str());
        return;
    }
    // SCDA_DUMP_HLSL=<dir>: <hash>.vs.hlsl / <hash>.ps.hlsl for every translated shader.
    if (const char* dir = getenv("SCDA_DUMP_HLSL"))
    {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        char name[64];
        snprintf(name, sizeof(name), "%016llx.%s.hlsl", (unsigned long long)blob.hash, stage);
        std::ofstream(std::filesystem::path(dir) / name, std::ios::binary).write(t.hlsl.data(), t.hlsl.size());
    }
    std::string err;
    out.bytecode = CompileTranslated(blob, t.hlsl, &err);
    out.ok = !out.bytecode.empty();
    if (!out.ok)
    {
        g_failedCount++;
        printf("[shader] %016llx.%s: compile failed: %s\n", (unsigned long long)blob.hash, stage, err.c_str());
    }
}

const CompiledShader& GetCompiledShader(const ShaderBlob& blob, const std::filesystem::path& cacheDir)
{
    std::lock_guard lock(g_mutex);
    auto it = g_compiled.find(blob.hash);
    if (it != g_compiled.end())
        return *it->second;
    auto shader = std::make_unique<CompiledShader>();
    std::filesystem::path path = CachePath(blob, cacheDir);
    // SCDA_HLSL_OVERRIDE=<dir>: a hand-edited <dir>/<hash>.<vs|ps>.hlsl replaces the translation
    // (instrumenting a shader); never cached.
    if (const char* dir = getenv("SCDA_HLSL_OVERRIDE"))
    {
        char name[64];
        snprintf(name, sizeof(name), "%016llx.%s.hlsl", (unsigned long long)blob.hash, blob.type == ShaderType::Pixel ? "ps" : "vs");
        if (std::ifstream f{ std::filesystem::path(dir) / name, std::ios::binary })
        {
            const std::string hlsl((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::string err;
            shader->bytecode = CompileHlsl(hlsl, blob.type == ShaderType::Pixel, &err);
            shader->ok = !shader->bytecode.empty();
            fprintf(stderr, "[shader] %s override: %s %s\n", name, shader->ok ? "ok" : "FAILED", err.c_str());
            if (shader->ok)
                g_readyCount++;
            return *g_compiled.emplace(blob.hash, std::move(shader)).first->second;
        }
    }
    if (LoadCached(blob, path, shader->bytecode))
        shader->ok = true;
    else
    {
        Compile(blob, *shader);
        if (shader->ok)
            StoreCached(blob, path, shader->bytecode);
    }
    if (shader->ok)
        g_readyCount++;
    return *g_compiled.emplace(blob.hash, std::move(shader)).first->second;
}

void PrecompileShaders(const std::vector<const ShaderBlob*>& blobs, const std::filesystem::path& cacheDir)
{
    // Blobs not in memory yet (deduplicated). Overrides go through GetCompiledShader as usual.
    std::vector<const ShaderBlob*> todo;
    {
        std::lock_guard lock(g_mutex);
        std::unordered_set<uint64_t> seen;
        for (const ShaderBlob* b : blobs)
            if (b && !g_compiled.count(b->hash) && seen.insert(b->hash).second)
                todo.push_back(b);
    }
    if (todo.size() < 2 || getenv("SCDA_HLSL_OVERRIDE") || getenv("SCDA_DUMP_HLSL")) // both only in Compile
        return;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::unique_ptr<CompiledShader>> out(todo.size());
    std::atomic<size_t> next{ 0 };
    std::atomic<uint32_t> compiled{ 0 }, failed{ 0 };
    auto worker = [&]
    {
        for (size_t i; (i = next++) < todo.size();)
        {
            auto shader = std::make_unique<CompiledShader>();
            const std::filesystem::path path = CachePath(*todo[i], cacheDir);
            if (LoadCached(*todo[i], path, shader->bytecode))
                shader->ok = true;
            else
            {
                compiled++;
                const char* stage = todo[i]->type == ShaderType::Pixel ? "ps" : "vs";
                TranslateResult t = TranslateShader(*todo[i]);
                std::string err;
                if (t.ok)
                    shader->bytecode = CompileTranslated(*todo[i], t.hlsl, &err);
                shader->ok = !shader->bytecode.empty();
                if (!shader->ok)
                {
                    failed++;
                    printf("[shader] %016llx.%s: %s failed: %s\n", (unsigned long long)todo[i]->hash, stage, t.ok ? "compile" : "translate",
                        t.ok ? err.c_str() : t.error.c_str());
                }
                else
                    StoreCached(*todo[i], path, shader->bytecode);
            }
            out[i] = std::move(shader);
        }
    };
    const size_t threads = std::min<size_t>(todo.size(), std::max(2u, std::thread::hardware_concurrency()) - 1);
    std::vector<std::thread> pool;
    for (size_t i = 1; i < threads; i++)
        pool.emplace_back(worker);
    worker();
    for (auto& t : pool)
        t.join();
    std::lock_guard lock(g_mutex);
    g_compileCount += compiled;
    g_failedCount += failed;
    for (size_t i = 0; i < todo.size(); i++)
    {
        if (out[i]->ok)
            g_readyCount++;
        g_compiled.emplace(todo[i]->hash, std::move(out[i]));
    }
    if (compiled)
        RuntimeLog("[shader] precompiled %u (of %zu new) on %zu threads in %.0f ms\n", compiled.load(), todo.size(), threads,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

std::bitset<96> ShaderVertexFetchSlots(const ShaderBlob& blob)
{
    static std::mutex mutex;
    static std::unordered_map<uint64_t, std::bitset<96>> slots;
    std::lock_guard lock(mutex);
    auto it = slots.find(blob.hash);
    if (it == slots.end())
        it = slots.emplace(blob.hash, VertexFetchSlots(TranslateShader(blob).hlsl)).first;
    return it->second;
}

bool ShaderUsesMemExport(const ShaderBlob& blob)
{
    static std::mutex mutex;
    static std::unordered_map<uint64_t, bool> uses;
    std::lock_guard lock(mutex);
    auto it = uses.find(blob.hash);
    if (it == uses.end())
        it = uses.emplace(blob.hash, blob.type == ShaderType::Vertex && TranslateShader(blob).memexport).first;
    return it->second;
}

uint32_t ShaderTextureFetchSlots(const ShaderBlob& blob)
{
    static std::mutex mutex;
    static std::unordered_map<uint64_t, uint32_t> slots;
    std::lock_guard lock(mutex);
    auto it = slots.find(blob.hash);
    if (it == slots.end())
        it = slots.emplace(blob.hash, TextureFetchSlots(TranslateShader(blob).hlsl)).first;
    return it->second;
}

std::filesystem::path DefaultShaderCacheDir()
{
    if (const char* base = getenv("LOCALAPPDATA"))
        return std::filesystem::path(base) / "BlacklistRecomp" / "shadercache";
    return "shadercache";
}

uint32_t ShaderCompilerCompileCount()
{
    std::lock_guard lock(g_mutex);
    return g_compileCount;
}

uint32_t ShaderCompilerFailedCount()
{
    std::lock_guard lock(g_mutex);
    return g_failedCount;
}

uint32_t ShaderCompilerReadyCount()
{
    std::lock_guard lock(g_mutex);
    return g_readyCount;
}

void ShaderCompilerResetMemory()
{
    std::lock_guard lock(g_mutex);
    g_compiled.clear();
    g_readyCount = 0;
}

// Background compiles (GetCompiledShaderAsync): a queue of blobs not on disk, worked by a few
// threads; finished shaders land in g_compiled like the synchronous path.
namespace
{
std::mutex g_asyncMutex;
std::condition_variable g_asyncWake;
std::condition_variable g_asyncDone; // a background compile finished (WaitShadersPending)
std::vector<const ShaderBlob*> g_asyncQueue;
std::unordered_set<uint64_t> g_asyncPending;
std::filesystem::path g_asyncCacheDir;
bool g_asyncStarted;

void AsyncWorker()
{
    for (;;)
    {
        const ShaderBlob* blob;
        {
            std::unique_lock lock(g_asyncMutex);
            g_asyncWake.wait(lock, [] { return !g_asyncQueue.empty(); });
            blob = g_asyncQueue.back(); // newest first: what the current frame needs
            g_asyncQueue.pop_back();
        }
        auto shader = std::make_unique<CompiledShader>();
        Compile(*blob, *shader);
        if (shader->ok)
            StoreCached(*blob, CachePath(*blob, g_asyncCacheDir), shader->bytecode);
        {
            std::lock_guard lock(g_mutex);
            if (shader->ok)
                g_readyCount++;
            g_compiled.emplace(blob->hash, std::move(shader));
        }
        {
            std::lock_guard lock(g_asyncMutex);
            g_asyncPending.erase(blob->hash);
        }
        g_asyncDone.notify_all();
    }
}
}

bool WaitShadersPending(const std::vector<const ShaderBlob*>& blobs, double maxMs)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(int64_t(maxMs * 1000.0));
    std::unique_lock lock(g_asyncMutex);
    return g_asyncDone.wait_until(lock, until, [&] {
        for (const ShaderBlob* b : blobs)
            if (g_asyncPending.count(b->hash))
                return false;
        return true;
    });
}

const CompiledShader* GetCompiledShaderAsync(const ShaderBlob& blob, const std::filesystem::path& cacheDir)
{
    static const bool sync = getenv("SCDA_SYNC_SHADERS") || getenv("SCDA_HLSL_OVERRIDE") || getenv("SCDA_DUMP_HLSL");
    if (sync)
        return &GetCompiledShader(blob, cacheDir);
    {
        std::lock_guard lock(g_mutex);
        auto it = g_compiled.find(blob.hash);
        if (it != g_compiled.end())
            return it->second.get();
    }
    {
        std::lock_guard lock(g_asyncMutex);
        if (g_asyncPending.count(blob.hash))
            return nullptr;
    }
    // A disk hit is a quick read: load it now.
    auto shader = std::make_unique<CompiledShader>();
    if (LoadCached(blob, CachePath(blob, cacheDir), shader->bytecode))
    {
        shader->ok = true;
        std::lock_guard lock(g_mutex);
        g_readyCount++;
        return g_compiled.emplace(blob.hash, std::move(shader)).first->second.get();
    }
    std::lock_guard lock(g_asyncMutex);
    if (!g_asyncStarted)
    {
        g_asyncStarted = true;
        g_asyncCacheDir = cacheDir;
        const unsigned threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency() / 2));
        for (unsigned i = 0; i < threads; i++)
            std::thread(AsyncWorker).detach();
    }
    if (g_asyncPending.insert(blob.hash).second)
        g_asyncQueue.push_back(&blob);
    g_asyncWake.notify_one();
    return nullptr;
}

uint32_t ShaderCompilerPendingCount()
{
    std::lock_guard lock(g_asyncMutex);
    return uint32_t(g_asyncPending.size());
}
