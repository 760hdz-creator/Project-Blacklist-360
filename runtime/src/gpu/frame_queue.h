// Frames handed from the command processor (producer) to the renderer (consumer).
// Bounded: when the renderer falls behind the oldest frame is dropped; the CP never blocks.
#pragma once
#include <atomic>
#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <gpu/draw.h>
#include <runtime.h>

// Occlusion query results. D3D marks an issued end with 0xFFFFFEED (a big-endian CPU store) in the
// block's ZPass A/B pair (older D3D: ZFail) and polls until it is replaced. The command processor
// leaves the marker in place; the renderer writes the count when the host query completes, a frame
// or two later (like a GPU running behind the CPU), or the fallback when the host query is lost.
// Block layout (32 bytes at RB_SAMPLE_COUNT_ADDR, counts little-endian GPU writes): Total A/B at
// +0/+4, ZFail A/B +8/+12, ZPass A/B +16/+20, StencilFail A/B +24/+28. ZPass_A, the polled word,
// is written last so a poller never sees a half-written block.
// The title reuses a block every ~39 frames: each begin bumps the block's generation, and a result
// for an older generation is dropped instead of overwriting the newer query. D3D points the begin
// at the second half of a 64-byte query (begin +0x30, end +0x10 in this title), so generations are
// keyed by the 64-byte block.
constexpr uint32_t kOcclusionFallbackSamples = 4096; // fully visible (a 64x64 test quad)
inline std::mutex& OcclusionMutex() { static std::mutex m; return m; }
inline std::unordered_map<uint32_t, uint32_t>& OcclusionGenerations() { static std::unordered_map<uint32_t, uint32_t> m; return m; }
inline uint32_t OcclusionGeneration(uint32_t address)
{
    std::lock_guard lock(OcclusionMutex());
    auto it = OcclusionGenerations().find(address & ~0x3Fu);
    return it == OcclusionGenerations().end() ? 0 : it->second;
}
inline uint32_t BumpOcclusionGeneration(uint32_t address)
{
    std::lock_guard lock(OcclusionMutex());
    return ++OcclusionGenerations()[address & ~0x3Fu];
}
// The newest real host count per 64-byte block, kept on the host: this title's query objects reuse their own
// block every frame, so a count that lands after the next begin cannot be written to the block (older
// generation) and would be lost. The title's blocking query wait reads it instead (fence_trace.cpp).
struct OcclusionCount { uint32_t generation = 0, samples = 0; };
inline std::unordered_map<uint32_t, OcclusionCount>& OcclusionCounts() { static std::unordered_map<uint32_t, OcclusionCount> m; return m; }
inline void RecordOcclusionCount(uint32_t address, uint32_t generation, uint32_t samples)
{
    std::lock_guard lock(OcclusionMutex());
    OcclusionCount& c = OcclusionCounts()[address & ~0x3Fu];
    if (generation >= c.generation)
        c = { generation, samples };
}
inline bool LatestOcclusionCount(uint32_t address, uint32_t& samples)
{
    std::lock_guard lock(OcclusionMutex());
    auto it = OcclusionCounts().find(address & ~0x3Fu);
    if (it == OcclusionCounts().end())
        return false;
    samples = it->second.samples;
    return true;
}
// Writes samples as the block's result; false (nothing written) when a newer query owns the block.
inline bool WriteOcclusionResult(uint32_t address, uint32_t generation, uint32_t samples)
{
    if (OcclusionGeneration(address) != generation)
        return false;
    const uint32_t le = __builtin_bswap32(samples); // GuestStore32 swaps again: little-endian in memory
    for (uint32_t off : { 4u, 8u, 12u, 24u, 28u })
        GuestStore32(address + off, 0);
    GuestStore32(address + 0, le);  // Total_A
    GuestStore32(address + 20, 0);  // ZPass_B
    std::atomic_thread_fence(std::memory_order_release);
    GuestStore32(address + 16, le); // ZPass_A
    return true;
}

// SCDA_CP_FENCES: who writes GPU fences (EVENT_WRITE_SHD).
// 2 (default): the command processor, when it parses them, so the title never waits for the renderer to
//    reach a fence (~210 fence waits per frame in Blacklist: CPU and GPU time added up); the open frame is
//    still handed over as a partial frame when the title waits on a query with no earlier result. Query
//    counts then arrive after their fence: the title's blocking query wait answers with the owner's last
//    count (fence_trace.cpp, SCDA_LATE_QUERIES).
// 0: the renderer, when it reaches them and the earlier host queries have answered (old default).
// 1: the command processor, and no partial frames (experiment).
inline int& CpFenceModeRef()
{
    static int mode = getenv("SCDA_CP_FENCES") ? atoi(getenv("SCDA_CP_FENCES")) : 2;
    return mode;
}
inline int CpFenceMode() { return CpFenceModeRef(); }

struct FrameStats
{
    uint32_t draws = 0, resolves = 0, shaders = 0;
    uint64_t frame = 0;
};

// EVENT_WRITE_SHD: a GPU fence. The title takes a written fence as proof that everything before it
// is done, occlusion query counts included (the Okhotsk precache reads a query right after its
// fence and dereferences null when the marker is still there), so the renderer writes fences when
// it reaches them and the earlier host queries have answered, instead of the CP writing them at
// parse time. value is the host-order dword to store (endian swap already applied).
struct Fence
{
    uint32_t drawIndex = 0;
    uint32_t physical = 0;
    uint32_t value = 0;
    uint64_t seq = 0;      // stream order among all fences (FenceOrder)
    bool exported = false; // the first fence behind a memory export draw (ExportFences)
};

// CpFenceMode 2 writes fences at parse time, except behind a memory export draw: the title reads the
// exported bytes (l3d visibility: objects and lights) behind that fence, so the renderer writes it, after the
// write-back (FlushPsExport). Written at parse time the title read the bytes a few frames stale or half
// updated: lights and objects flickered (v0.1.3). While such a fence is queued the fences after it are
// queued too (a later value at the same address would pass the title's wait on the queued one); a queued
// fence the command processor has since overtaken at parse time is not stored (the value never goes back).
struct FenceOrder
{
    std::mutex mutex;
    uint64_t seq = 0;
    std::unordered_map<uint32_t, uint64_t> parseTime; // physical -> seq of the newest parse-time write
};
inline FenceOrder& Fences() { static FenceOrder o; return o; }
inline std::atomic<int32_t>& ExportFences() { static std::atomic<int32_t> n{ 0 }; return n; } // queued, not yet written
inline uint64_t NextFenceSeq()
{
    std::lock_guard lock(Fences().mutex);
    return ++Fences().seq;
}
// The command processor is about to write physical at parse time (it stores after this returns, outside the
// lock: its store takes the queue lock, which the renderer holds around WriteFence). A queued fence checked
// before this has been stored already; one checked after is not stored.
inline void FenceWrittenAtParse(uint32_t physical)
{
    std::lock_guard lock(Fences().mutex);
    Fences().parseTime[physical] = ++Fences().seq;
}

inline void WriteFence(const Fence& f)
{
    TimelineEvent('F', f.physical, f.value);
    {
        std::lock_guard lock(Fences().mutex);
        auto it = Fences().parseTime.find(f.physical);
        if (it == Fences().parseTime.end() || it->second < f.seq)
            *reinterpret_cast<uint32_t*>(GuestPtr(f.physical)) = f.value;
    }
    if (f.exported)
        ExportFences()--;
}

struct Frame
{
    std::vector<DrawCall> draws;
    std::vector<Resolve> resolves; // in stream order; Resolve::drawIndex places each among draws
    std::vector<OcclusionQuery> queries; // in stream order, like resolves
    std::vector<Fence> fences;           // in stream order, like resolves
    // Register writes in stream order; DrawCall::regWritesEnd says how many precede each draw. The
    // renderer replays them into its own RegisterFile (state carries over from frame to frame).
    std::vector<RegisterWrite> regWrites;
    uint32_t frontbuffer = 0;      // guest physical address of the surface this frame's swap shows
    uint32_t frontbufferSize = 0;  // its fetch constant size_2d (0 = unknown: show the whole resolve)
    int64_t inputQpc = 0;          // QPC of the first input poll of this guest frame (0 = none; SCDA_TRACE_LATENCY)
    int64_t swapWaitQpc = 0, swapQpc = 0; // VdSwap: pacing wait start / end (QPC; SCDA_TRACE_LATENCY)
    int64_t endQpc = 0;            // when the command processor closed this frame (QPC; SCDA_TRACE_LATENCY)
    // Guest vertex and DMA index ranges the draws read, copied when the draw was submitted: the
    // CPU reuses its buffers long before the renderer gets here. A range gets a new snapshot only
    // when its bytes changed since the last one; DrawCall::memory / indexSnapshot index this.
    struct Snapshot
    {
        uint64_t key; // MemoryRangeKey
        std::shared_ptr<const std::vector<uint8_t>> data; // as in guest memory; frames share unchanged ones
        uint64_t id = 0; // unique per copy: the same id = the same bytes (renderer upload skip)
        const std::vector<uint8_t>& Bytes() const { return *data; }
    };
    std::vector<Snapshot> memory;
    FrameStats stats;
    // The guest frame continues in the next Frame (FlushOpenIfWaiting): execute, do not present.
    bool partial = false;
};

class FrameQueue
{
public:
    static constexpr size_t kMaxDrawsPerFrame = 65536;

    explicit FrameQueue(size_t maxFrames = 3) : m_max(maxFrames ? maxFrames : 1) {}

    // Visible writes the command processor made to guest memory (fences, scratch mirrors, read
    // pointer, interrupts, swaps). The CPU can only observe that a draw is done through one, so a
    // range read before and after the same epoch cannot have been legally rewritten in between.
    void SetEpoch(uint64_t epoch)
    {
        std::lock_guard lock(m_mutex);
        m_epoch = epoch;
    }
    // The epoch now: CP writes and renderer writes (VisibleWrite) both change it.
    uint64_t Epoch() const
    {
        std::lock_guard lock(m_mutex);
        return m_epoch;
    }
    // A CPU-visible write from the renderer thread (an occlusion result, a fence): done under the
    // queue lock together with an epoch the CP never issues. A snapshot either precedes the write
    // (the CPU cannot have reacted to it yet) or sees the new epoch and compares bytes again.
    template <class F> auto VisibleWrite(F&& write)
    {
        std::lock_guard lock(m_mutex);
        auto result = write();
        TouchEpochLocked();
        return result;
    }

    // Submits d after the register writes in pending (moved into the frame's log).
    void AddDraw(DrawCall d, std::vector<RegisterWrite>& pending)
    {
        std::lock_guard lock(m_mutex);
        m_lastActivity = std::chrono::steady_clock::now();
        m_open.regWrites.insert(m_open.regWrites.end(), pending.begin(), pending.end());
        pending.clear();
        d.regWritesEnd = uint32_t(m_open.regWrites.size());
        if (m_open.draws.size() >= kMaxDrawsPerFrame)
        {
            m_droppedDraws++;
            return;
        }
        m_open.draws.push_back(std::move(d));
    }
    // AddDraw only if no frame was handed over since HandOvers() returned handOvers: the draw's
    // Frame::memory indices (AddVertexData) belong to that open frame. A partial hand-over from the
    // renderer thread between the snapshots and the add put the draw in the next frame with indices
    // into the old one (07_LincolnMemorial: index snapshot of another range, read past its end).
    // False: nothing added, d untouched; snapshot again and retry.
    bool AddDrawIfSameFrame(DrawCall& d, std::vector<RegisterWrite>& pending, uint32_t handOvers)
    {
        std::lock_guard lock(m_mutex); // m_open is replaced only under this lock, with m_handOvers bumped
        if (m_handOvers.load(std::memory_order_relaxed) != handOvers)
            return false;
        m_lastActivity = std::chrono::steady_clock::now();
        m_open.regWrites.insert(m_open.regWrites.end(), pending.begin(), pending.end());
        pending.clear();
        d.regWritesEnd = uint32_t(m_open.regWrites.size());
        if (m_open.draws.size() >= kMaxDrawsPerFrame)
        {
            m_droppedDraws++;
            return true;
        }
        m_open.draws.push_back(std::move(d));
        return true;
    }
    // Snapshots a guest range into the open frame; returns the index in Frame::memory. Reuses the
    // range's latest snapshot when the bytes are unchanged, also one from an earlier frame (static
    // geometry: newyork_02 re-copied ~24 MB per frame), which also lets the renderer skip the upload.
    uint32_t AddVertexData(uint64_t key, const uint8_t* data, uint32_t bytes)
    {
        // SCDA_SNAP_COMPARE=1: always compare bytes (ignore the epoch).
        static const bool alwaysCompare = getenv("SCDA_SNAP_COMPARE") != nullptr;
        // SCDA_NO_SNAP_PERSIST=1: every frame copies its ranges again (and re-uploads them).
        static const bool noPersist = getenv("SCDA_NO_SNAP_PERSIST") != nullptr;
        std::lock_guard lock(m_mutex);
        auto [it, added] = m_latest.try_emplace(key, Latest{ uint32_t(m_open.memory.size()), m_epoch });
        if (!added)
        {
            if (it->second.epoch == m_epoch && !alwaysCompare)
            {
                statSkip++;
                return it->second.index;
            }
            const auto& last = m_open.memory[it->second.index].Bytes();
            statCmp++; statCmpBytes += bytes;
            if (last.size() == bytes && !memcmp(last.data(), data, bytes))
            {
                it->second.epoch = m_epoch;
                return it->second.index;
            }
            statDiff++; statDiffBytes += bytes;
            it->second = { uint32_t(m_open.memory.size()), m_epoch };
        }
        else if (!noPersist)
        {
            auto p = m_persist.find(key);
            if (p != m_persist.end())
            {
                p->second.lastFrame = m_next;
                statKeepCmp++; statKeepCmpBytes += bytes;
                const auto& last = p->second.snapshot.Bytes();
                if (last.size() == bytes && !memcmp(last.data(), data, bytes))
                {
                    m_open.memory.push_back(p->second.snapshot);
                    return it->second.index;
                }
            }
        }
        statCopy++; statCopyBytes += bytes;
        Frame::Snapshot s{ key, std::make_shared<const std::vector<uint8_t>>(data, data + bytes), ++m_snapshotId };
        if (!noPersist)
            m_persist[key] = { s, m_next };
        m_open.memory.push_back(std::move(s));
        return it->second.index;
    }
    // A begin starts a new generation of its block; the end carries the same one. Every end is
    // answered exactly once (result, fallback, or dropped as an older generation): QueryAnswered.
    void AddQuery(uint32_t address, bool end)
    {
        const uint32_t generation = end ? OcclusionGeneration(address) : BumpOcclusionGeneration(address);
        std::lock_guard lock(m_mutex);
        m_lastActivity = std::chrono::steady_clock::now();
        m_openSync += end;
        m_unanswered += end;
        m_open.queries.push_back({ uint32_t(m_open.draws.size()), address, end, generation });
        if (end)
            m_provisional.push_back({ address, generation, m_next });
    }
    void AddFence(uint32_t physical, uint32_t value, bool exported = false)
    {
        const uint64_t seq = NextFenceSeq();
        std::lock_guard lock(m_mutex);
        m_lastActivity = std::chrono::steady_clock::now();
        m_openSync++;
        m_open.fences.push_back({ uint32_t(m_open.draws.size()), physical, value, seq, exported });
    }
    // The value the newest fence not yet written (open frame, then frames waiting for the renderer)
    // will store at physical, host order like Fence::value; false when none is queued. The renderer
    // runs in stream order, so a CP wait on that address is met by then (SCDA_VIRTUAL_WAIT).
    bool PendingFenceValue(uint32_t physical, uint32_t& value) const
    {
        std::lock_guard lock(m_mutex);
        for (auto it = m_open.fences.rbegin(); it != m_open.fences.rend(); ++it)
            if (it->physical == physical)
                return value = it->value, true;
        for (auto f = m_done.rbegin(); f != m_done.rend(); ++f)
            for (auto it = f->fences.rbegin(); it != f->fences.rend(); ++it)
                if (it->physical == physical)
                    return value = it->value, true;
        return false;
    }
    // Fences in the open frame (the CP stalled on a memory wait may need them written).
    bool OpenHasFences() const
    {
        std::lock_guard lock(m_mutex);
        return !m_open.fences.empty();
    }
    void QueryAnswered() { m_unanswered--; }
    // Ends issued whose block still holds the title's marker. A GPU fence must not complete while
    // one exists: the title takes a fence as proof that the counts are in memory (the Okhotsk
    // precache retries, then dereferences a null shader set, when a fence passes a pending query).
    uint32_t UnansweredQueries() const { return m_unanswered; }
    // Hands the open frame over as a partial frame now (the CP itself waits on memory a fence in
    // the open frame writes); false when it holds nothing.
    bool FlushOpenNow()
    {
        const bool cpFences = CpFenceMode() == 1;
        if (cpFences)
            return false;
        std::lock_guard lock(m_mutex);
        if (m_open.draws.empty() && m_open.queries.empty() && m_open.resolves.empty() && m_open.fences.empty())
            return false;
        HandOverPartial(std::chrono::steady_clock::now());
        return true;
    }
    // The command processor has consumed the whole ring (it is not stalled in a wait, the title
    // has submitted nothing more): the title may be spinning on a query result.
    void SetCpIdle(bool idle) { m_cpIdle = idle; }
    // The title polls some query results and fences inside the frame (the first in-game Jail frame
    // issues 151 ends, then spins before its swap). While the renderer is idle, the ring is empty,
    // the open frame holds ends or fences and the CP has added nothing for 2 ms, the open frame is
    // handed over as a partial frame so the host queries and fences run; the rest of the guest frame
    // follows as the next Frame with the same number (its stats count the partial's draws too).
    bool FlushOpenIfWaiting()
    {
        const bool cpFences = CpFenceMode() == 1;
        if (cpFences)
            return false;
        std::lock_guard lock(m_mutex);
        const auto now = std::chrono::steady_clock::now();
        if (!m_done.empty() || !m_openSync || !m_cpIdle || now - m_lastActivity < std::chrono::milliseconds(2))
            return false;
        HandOverPartial(now);
        return true;
    }
    void AddResolve(Resolve r)
    {
        std::lock_guard lock(m_mutex);
        r.drawIndex = uint32_t(m_open.draws.size());
        m_open.resolves.push_back(r);
    }
    // Closes the current frame (called at the swap marker, in stream order); frontbuffer is the
    // guest physical address VdSwap presents (0 = unknown).
    void EndFrame(uint32_t frontbuffer = 0, uint32_t frontbufferSize = 0, int64_t inputQpc = 0, int64_t swapWaitQpc = 0, int64_t swapQpc = 0)
    {
        std::lock_guard lock(m_mutex);
        TimelineEvent('E', uint32_t(m_open.draws.size()));
        m_open.frontbuffer = frontbuffer;
        m_open.frontbufferSize = frontbufferSize;
        m_open.inputQpc = inputQpc;
        m_open.swapWaitQpc = swapWaitQpc;
        m_open.swapQpc = swapQpc;
        if (inputQpc)
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            m_open.endQpc = now.QuadPart;
        }
        m_open.stats.draws = uint32_t(m_open.draws.size()) + m_partialDraws;
        m_open.stats.resolves = uint32_t(m_open.resolves.size()) + m_partialResolves;
        m_partialDraws = m_partialResolves = 0;
        m_open.stats.shaders = uint32_t(ShaderCacheSize());
        m_open.stats.frame = m_next++;
        AnswerLateQueriesLocked();
        static const bool traceSnap = getenv("SCDA_TRACE_SNAP") != nullptr;
        if (traceSnap && m_open.stats.frame % 100 == 0)
            RuntimeLog("[snap] frame %llu: skip %llu cmp %llu (%llu KB) diff %llu (%llu KB) keep-cmp %llu (%llu KB) copy %llu (%llu KB) "
                       "persisted %zu regs %zu draws %zu\n",
                (unsigned long long)m_open.stats.frame, statSkip, statCmp, statCmpBytes >> 10, statDiff, statDiffBytes >> 10, statKeepCmp,
                statKeepCmpBytes >> 10, statCopy, statCopyBytes >> 10, m_persist.size(), m_open.regWrites.size(), m_open.draws.size());
        statSkip = statCmp = statCmpBytes = statDiff = statDiffBytes = statCopy = statCopyBytes = statKeepCmp = statKeepCmpBytes = 0;
        if (m_next % 32 == 0) // ranges unused for a while (a level change) free their copies
            std::erase_if(m_persist, [&](const auto& p) { return p.second.lastFrame + kPersistFrames < m_next; });
        m_handOvers++;
        m_done.push_back(std::move(m_open));
        m_open = Frame{};
        m_latest.clear();
        m_openSync = 0;
        m_lastActivity = std::chrono::steady_clock::now();
        m_frameReady.notify_one();
        // SCDA_DROP_FRAMES=<n>: drop every n-th finished frame (reproduces a renderer that falls
        // behind): its register writes lead the next frame, like a frame dropped below.
        static const long dropEvery = getenv("SCDA_DROP_FRAMES") ? atol(getenv("SCDA_DROP_FRAMES")) : 0;
        if (dropEvery > 0 && m_next % uint64_t(dropEvery) == 0)
        {
            Frame dropped = std::move(m_done.back());
            m_done.pop_back();
            Drop(dropped, m_open);
        }
        // A guest frame may be split into partial Frames + its rest: drop all of it or nothing
        // (presenting the rest without its partials would show a frame with whole passes missing).
        // The cap counts guest frames, not queue entries: a frame split into ~70 partials (Blacklist
        // prologue gameplay) counted as 70 and dropped whole frames as soon as a few partials were
        // queued; their queries got the fallback, so the title ran further ahead and split more: at
        // 60 fps 3 of 100 frames were shown. SCDA_DROP_BY_ENTRIES=1: old rule.
        static const bool byEntries = getenv("SCDA_DROP_BY_ENTRIES") != nullptr;
        while (byEntries ? m_done.size() > m_max : QueuedGuestFramesLocked() > m_max)
        {
            const uint64_t n = m_done.front().stats.frame;
            do
            {
                Frame dropped = std::move(m_done.front());
                m_done.pop_front();
                Drop(dropped, m_done.empty() ? m_open : m_done.front());
            } while (!m_done.empty() && m_done.front().stats.frame == n);
        }
    }
    // Renderer idle wait: returns once a Frame is queued or after timeout (no Sleep(1) latency).
    void WaitForFrame(std::chrono::microseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        m_frameReady.wait_for(lock, timeout, [&] { return !m_done.empty(); });
    }
    // The renderer thread's only way to get work: asking for the next frame means the last one is finished.
    bool PopFrame(Frame& out)
    {
        std::lock_guard lock(m_mutex);
        if (m_done.empty())
        {
            if (m_rendering)
            {
                m_rendering = false;
                m_frameTaken.notify_all();
            }
            return false;
        }
        m_rendering = true;
        out = std::move(m_done.front());
        m_done.pop_front();
        m_renderingFrame = out.stats.frame;
        m_frameTaken.notify_all();
        return true;
    }
    // Swap pacing (VdSwap) when the title does not wait on fences (CpFenceMode): returns once the renderer has
    // taken every finished guest frame, or after timeout. The title then runs at most one frame ahead of the
    // renderer (one being rendered, one being built); unpaced it ran far ahead on a slow GPU and whole frames
    // were dropped unshown.
    void WaitForRenderer(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        m_frameTaken.wait_for(lock, timeout, [&]
        {
            for (const Frame& f : m_done)
                if (!f.partial)
                    return false;
            return true;
        });
    }
    // Returns true once the renderer has finished every guest frame closed before this call, false after timeout. It
    // reads guest textures while it runs, so memory those frames use must keep its bytes until then
    // (WaitForFreedPhysical). Later frames do not count: while another thread keeps submitting it is never idle.
    bool WaitForClosedFrames(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        const uint64_t end = m_next;
        return m_frameTaken.wait_for(lock, timeout, [&]
        {
            return (m_done.empty() || m_done.front().stats.frame >= end) && (!m_rendering || m_renderingFrame >= end);
        });
    }
    // Frames closed so far: the next frame's FrameStats::frame (SCDA_DUMP_FRAME / SCDA_AUTOPRESS clock).
    uint64_t FramesEnded() const
    {
        std::lock_guard lock(m_mutex);
        return m_next;
    }
    uint64_t Dropped() const
    {
        std::lock_guard lock(m_mutex);
        return m_dropped;
    }
    // Partial frames handed over so far (FlushOpenIfWaiting).
    uint64_t Partials() const
    {
        std::lock_guard lock(m_mutex);
        return m_partials;
    }
    // Frames and partial frames closed so far (lock-free; changes when the open frame starts over).
    uint32_t HandOvers() const { return m_handOvers.load(std::memory_order_relaxed); }
    uint64_t DroppedDraws() const
    {
        std::lock_guard lock(m_mutex);
        return m_droppedDraws;
    }

private:
    // Guest frames in m_done (entries of one guest frame are adjacent: its partials, then its rest).
    size_t QueuedGuestFramesLocked() const
    {
        size_t n = 0;
        for (size_t i = 0; i < m_done.size(); i++)
            n += i == 0 || m_done[i].stats.frame != m_done[i - 1].stats.frame;
        return n;
    }
    void HandOverPartial(std::chrono::steady_clock::time_point now)
    {
        TimelineEvent('P', uint32_t(m_open.draws.size()));
        m_open.partial = true;
        m_open.stats.draws = uint32_t(m_open.draws.size());
        m_open.stats.resolves = uint32_t(m_open.resolves.size());
        m_open.stats.frame = m_next;
        m_partialDraws += m_open.stats.draws;
        m_partialResolves += m_open.stats.resolves;
        m_partials++;
        m_handOvers++;
        m_done.push_back(std::move(m_open));
        m_open = Frame{};
        m_latest.clear();
        m_openSync = 0;
        m_lastActivity = now;
        m_frameReady.notify_one();
    }
    void TouchEpochLocked() { m_epoch = (m_epoch | 1ull << 63) + (1ull << 32); }
    // Query latency cap: an end issued in guest frame F whose block still holds the title's marker
    // when frame F+1 closes gets the fully-visible fallback now; the host result, when it lands for
    // the same generation, overwrites it. The renderer can run 2-3 frames behind the CP (4K, Scale
    // 3); the title keeps a mesh hidden until a new count says visible, so meshes turning into view
    // flashed black for those frames (JBA HQ). A 360 GPU trails by about one frame. A late "visible"
    // only costs drawing something hidden. SCDA_QUERY_STRICT=1: wait for host results (old behaviour).
    void AnswerLateQueriesLocked()
    {
        static const bool strict = getenv("SCDA_QUERY_STRICT") != nullptr;
        static const bool trace = getenv("SCDA_TRACE_QUERY") != nullptr;
        if (strict)
        {
            m_provisional.clear();
            return;
        }
        size_t keep = 0;
        bool wrote = false;
        for (size_t i = 0; i < m_provisional.size(); i++)
        {
            const Provisional& p = m_provisional[i];
            if (p.frame + 2 > m_next)
            {
                m_provisional[keep++] = p;
                continue;
            }
            constexpr uint32_t kMarker = 0xFFFFFEED;
            const bool pending = (GuestLoad32(p.address + 16) == kMarker && GuestLoad32(p.address + 20) == kMarker) ||
                                 (GuestLoad32(p.address + 8) == kMarker && GuestLoad32(p.address + 12) == kMarker);
            if (pending && WriteOcclusionResult(p.address, p.generation, kOcclusionFallbackSamples))
            {
                wrote = true;
                if (trace)
                    RuntimeLog("[query] frame %llu late: end %08X gen %u provisional visible\n", (unsigned long long)(m_next - 1), p.address,
                        p.generation);
            }
        }
        m_provisional.resize(keep);
        if (wrote)
            TouchEpochLocked();
    }
    // A dropped Frame still happened for the title: its query ends get the fallback, its register
    // writes and fences lead the next Frame (fences stay behind queries the renderer still runs).
    void Drop(Frame& f, Frame& next)
    {
        static const bool traceFb = getenv("SCDA_TRACE_FB") != nullptr;
        if (traceFb)
            RuntimeLog("[fb] drop frame %llu%s (%zu resolves)\n", (unsigned long long)f.stats.frame, f.partial ? " partial" : "", f.resolves.size());
        FailQueries(f);
        next.regWrites.insert(next.regWrites.begin(), f.regWrites.begin(), f.regWrites.end());
        for (auto& d : next.draws)
            d.regWritesEnd += uint32_t(f.regWrites.size());
        for (auto& fence : f.fences)
            fence.drawIndex = 0;
        next.fences.insert(next.fences.begin(), f.fences.begin(), f.fences.end());
        m_openSync += uint32_t(f.fences.size()) * (&next == &m_open);
        m_dropped += !f.partial;
    }
    // A dropped frame's query ends never reach the renderer, but the title still polls their blocks.
    void FailQueries(const Frame& f)
    {
        static const bool trace = getenv("SCDA_TRACE_QUERY") != nullptr;
        for (const auto& q : f.queries)
            if (q.end)
            {
                const bool written = WriteOcclusionResult(q.address, q.generation, kOcclusionFallbackSamples);
                TouchEpochLocked(); // under m_mutex (EndFrame)
                QueryAnswered();
                if (trace)
                    RuntimeLog("[query] frame %llu dropped: end %08X gen %u fallback %s\n", (unsigned long long)f.stats.frame, q.address, q.generation,
                        written ? "written" : "dropped (older generation)");
            }
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_frameReady; // m_done got a Frame (WaitForFrame)
    std::condition_variable m_frameTaken; // the renderer took a Frame (WaitForRenderer) or ran out of them (WaitForClosedFrames)
    bool m_rendering = false;             // the renderer works on the frame it took last
    uint64_t m_renderingFrame = 0;        // that frame's FrameStats::frame
    size_t m_max;
    Frame m_open;
    struct Latest
    {
        uint32_t index;  // Frame::memory
        uint64_t epoch;  // CP epoch the bytes were last seen in
    };
    std::unordered_map<uint64_t, Latest> m_latest; // open frame: range key -> latest snapshot
    struct Persisted
    {
        Frame::Snapshot snapshot;
        uint64_t lastFrame; // m_next when last used: unused for kPersistFrames = dropped
    };
    static constexpr uint64_t kPersistFrames = 30;
    std::unordered_map<uint64_t, Persisted> m_persist; // range key -> its latest copy, across frames
    uint64_t m_snapshotId = 0;
    uint64_t m_epoch = 0;
    std::deque<Frame> m_done;
    uint64_t m_next = 0, m_dropped = 0, m_droppedDraws = 0;
    uint32_t m_openSync = 0; // query ends + fences in the open frame
    uint32_t m_partialDraws = 0, m_partialResolves = 0; // of this guest frame's partial Frames
    uint64_t m_partials = 0;
    std::atomic<bool> m_cpIdle = false;
    std::atomic<uint32_t> m_unanswered = 0;
    std::atomic<uint32_t> m_handOvers = 0; // frames + partial frames closed (HandOvers)
    struct Provisional
    {
        uint32_t address, generation;
        uint64_t frame; // guest frame the end was issued in
    };
    std::vector<Provisional> m_provisional; // ends not yet past the latency cap (AnswerLateQueriesLocked)
    std::chrono::steady_clock::time_point m_lastActivity{}; // last draw, query or swap added
    // SCDA_TRACE_SNAP=1: per-100-frame snapshot counters.
    unsigned long long statSkip = 0, statCmp = 0, statCmpBytes = 0, statDiff = 0, statDiffBytes = 0, statCopy = 0, statCopyBytes = 0;
    unsigned long long statKeepCmp = 0, statKeepCmpBytes = 0;
};

FrameQueue& Frames();

class Renderer
{
public:
    virtual ~Renderer() = default;
    virtual void Present(const Frame& frame) = 0;
};
