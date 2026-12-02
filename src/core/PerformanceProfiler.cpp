// Export bounded profiling observations without locks, formatting, or disk access on gameplay producers.
#include "core/PerformanceProfiler.h"
#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace ws::profiling
{
namespace
{
std::atomic<Recorder*> activeRecorder{};
constexpr std::size_t phaseCount = static_cast<std::size_t>(Phase::Count);
struct Aggregate
{
    std::uint64_t count{}, total{}, maximum{};
};
struct ThreadData
{
    Record context;
    std::array<Aggregate, phaseCount> timings{}, counters{};
    unsigned callbacks{};
    Recorder* frameRecorder{};
    std::uint64_t frameTime{};
    std::uint32_t previousFrame{}, previousSegment{};
    bool hasFrame{};
};
thread_local ThreadData threadData;

// Return monotonic nanoseconds without heap storage or a platform-dependent tick unit.
std::uint64_t ClockNow() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
// Use OS thread IDs on Windows so external CPU traces can identify the same producer.
std::uint32_t CurrentThread() noexcept
{
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return static_cast<std::uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
#endif
}
// Preserve important boundaries even when they are shorter than the slow-call threshold.
bool AlwaysRecord(Phase phase) noexcept
{
    return phase == Phase::CaptureCoordinator || phase == Phase::CaptureConstruction ||
           phase == Phase::CaptureSlice || phase == Phase::CapturePublication ||
           phase == Phase::Cancellation || phase == Phase::Retirement;
}
// Build one numeric observation using thread-local context; string formatting belongs to the writer.
Record Context(Recorder& recorder, Phase phase, RecordKind kind) noexcept
{
    auto record = threadData.context;
    record.phase = phase;
    record.kind = kind;
    record.segment = recorder.Segment();
    if (!record.thread)
    {
        record.thread = CurrentThread();
    }
    return record;
}
// Flush phase aggregates only at callback boundaries so fast operations produce compact records.
void Flush(Recorder& recorder) noexcept
{
    for (std::size_t index = 0; index < phaseCount; ++index)
    {
        for (bool counter : {false, true})
        {
            auto& aggregate = counter ? threadData.counters[index] : threadData.timings[index];
            if (!aggregate.count)
            {
                continue;
            }
            auto record = Context(recorder, static_cast<Phase>(index),
                                  counter ? RecordKind::Counter : RecordKind::Summary);
            record.timestamp = recorder.Now();
            record.duration = counter ? 0 : aggregate.total;
            record.value = counter ? aggregate.total : aggregate.count;
            record.maximum = counter ? aggregate.count : aggregate.maximum;
            recorder.Push(record);
            aggregate = {};
        }
    }
}
// Escape metadata on the writer thread, including paths with quotes, Unicode, or backslashes.
std::string JsonString(std::string_view text)
{
    std::ostringstream result;
    result << '"';
    for (unsigned char character : text)
    {
        if (character == '"' || character == '\\')
        {
            result << '\\' << static_cast<char>(character);
        }
        else if (character < 32)
        {
            result << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(character)
                   << std::dec;
        }
        else
        {
            result << static_cast<char>(character);
        }
    }
    result << '"';
    return result.str();
}
} // namespace

// Use a supplied monotonic clock for deterministic tests and the steady clock in production.
Recorder::Recorder(Options options) : options(options)
{
    if (!this->options.clock)
    {
        this->options.clock = ClockNow;
    }
    origin = Now();
}
// Read the session's immutable clock adapter.
std::uint64_t Recorder::Now() const noexcept
{
    return options.clock();
}
// Convert absolute producer timestamps to a common session-relative time.
void Recorder::Push(Record record) noexcept
{
    if (stopped.load(std::memory_order_relaxed))
    {
        return;
    }
    record.timestamp = record.timestamp >= origin ? record.timestamp - origin : 0;
    buffer.Push(record);
}
// Drain one observation from the single consumer.
bool Recorder::Pop(Record& record) noexcept
{
    return buffer.Pop(record);
}
// Preserve an explicit transition marker and assign a new segment when gameplay resumes.
void Recorder::SetGameplay(bool enabled) noexcept
{
    if (stopped.load(std::memory_order_relaxed))
    {
        return;
    }
    if (gameplay.exchange(enabled, std::memory_order_relaxed) == enabled)
    {
        return;
    }
    if (enabled)
    {
        segment.fetch_add(1, std::memory_order_relaxed);
    }
    auto record = Context(*this, Phase::SceneState, RecordKind::Instant);
    record.timestamp = Now();
    record.value = enabled ? 1 : 0;
    Push(record);
}
// Keep disabled/menu callbacks cheap while allowing already-started spans to finish after a pause.
bool Recorder::Recording() const noexcept
{
    return gameplay.load(std::memory_order_relaxed) && !stopped.load(std::memory_order_relaxed);
}
// Read the active gameplay section without sharing frame state between producer threads.
std::uint32_t Recorder::Segment() const noexcept
{
    return segment.load(std::memory_order_relaxed);
}
// Generate process-local identities for started and cancelled capture jobs.
std::uint64_t Recorder::NextCapture() noexcept
{
    return captureSequence.fetch_add(1, std::memory_order_relaxed) + 1;
}
// Disable future observations after output failure or the configured disk limit.
void Recorder::Stop() noexcept
{
    stopped.store(true, std::memory_order_relaxed);
}
// Install one recorder before producers start; regression fixtures restore the previous instance.
Recorder* SetRecorder(Recorder* recorder) noexcept
{
    threadData = {};
    return activeRecorder.exchange(recorder, std::memory_order_acq_rel);
}
// Avoid singleton initialization, engine access, and allocation when profiling is disabled.
Recorder* ActiveRecorder() noexcept
{
    return activeRecorder.load(std::memory_order_acquire);
}
// Reflect existing engine availability without changing any engine state.
void SetGameplay(bool enabled) noexcept
{
    if (auto* recorder = ActiveRecorder())
    {
        recorder->SetGameplay(enabled);
    }
}
// Allocate a numeric job label without changing capture scheduling.
std::uint64_t NextCapture() noexcept
{
    auto* recorder = ActiveRecorder();
    return recorder ? recorder->NextCapture() : 0;
}
// Persist only a numeric stage label across a suspended job's individual update slices.
void SetStage(CaptureStage stage) noexcept
{
    threadData.context.stage = stage;
}
// Record sparse job progress and lifecycle observations.
void Observe(Phase phase, std::uint64_t value, std::uint64_t maximum, bool includeInactive) noexcept
{
    auto* recorder = ActiveRecorder();
    if (!recorder || (!includeInactive && !recorder->Recording()))
    {
        return;
    }
    auto record = Context(*recorder, phase, RecordKind::Instant);
    record.timestamp = recorder->Now();
    record.value = value;
    record.maximum = maximum;
    recorder->Push(record);
}
// Accumulate cheap resource counters in producer-local fixed storage.
void Count(Phase phase, std::uint64_t amount) noexcept
{
    auto* recorder = ActiveRecorder();
    if (!recorder || !recorder->Recording())
    {
        return;
    }
    auto& aggregate = threadData.counters[static_cast<std::size_t>(phase)];
    ++aggregate.count;
    aggregate.total += amount;
}
// Observe world-render cadence without counting duplicate calls or menu/loading intervals.
void WorldFrame(std::uint32_t frame) noexcept
{
    auto* recorder = ActiveRecorder();
    if (!recorder || !recorder->Recording())
    {
        return;
    }
    const auto segment = recorder->Segment();
    const bool sameSection =
        threadData.hasFrame && threadData.frameRecorder == recorder && threadData.previousSegment == segment;
    if (sameSection && threadData.previousFrame == frame)
    {
        return;
    }
    const auto now = recorder->Now();
    threadData.context.frame = frame;
    auto record = Context(*recorder, Phase::WorldFrame, RecordKind::Frame);
    record.timestamp = now;
    record.duration = sameSection && now >= threadData.frameTime ? now - threadData.frameTime : 0;
    recorder->Push(record);
    threadData.hasFrame = true;
    threadData.frameRecorder = recorder;
    threadData.frameTime = now;
    threadData.previousFrame = frame;
    threadData.previousSegment = segment;
}
// Map stable phase identifiers to exporter/report names.
std::string_view PhaseName(Phase phase) noexcept
{
    static constexpr std::array names{"game_update",
                                      "glass_preview",
                                      "scene_tick",
                                      "update_lock",
                                      "render_callback",
                                      "world_frame",
                                      "capture_coordinator",
                                      "capture_construction",
                                      "capture_slice",
                                      "capture_publication",
                                      "cancellation",
                                      "retirement",
                                      "retire_draw",
                                      "pane_discovery",
                                      "frame_publication",
                                      "cell_enumeration",
                                      "geometry_capture",
                                      "skinned_geometry",
                                      "material_capture",
                                      "texture_view_creation",
                                      "texture_digest",
                                      "dds_open",
                                      "dds_read",
                                      "dds_hash",
                                      "aperture_map_creation",
                                      "animation_clone",
                                      "animation_sample",
                                      "effect_clone",
                                      "effect_sample",
                                      "resource_accounting",
                                      "capture_counts",
                                      "capture_finished",
                                      "capture_cancelled",
                                      "scene_state",
                                      "texture_views_created",
                                      "dds_bytes_read",
                                      "geometry_draws_captured",
                                      "references_collected"};
    static_assert(names.size() == phaseCount);
    const auto index = static_cast<std::size_t>(phase);
    return index < names.size() ? names[index] : "unknown";
}
// Resolve capture labels only on the writer/report side.
std::string_view StageName(CaptureStage stage) noexcept
{
    static constexpr std::array names{"none",
                                      "references",
                                      "doors",
                                      "skyline",
                                      "water",
                                      "structures",
                                      "details",
                                      "roots",
                                      "shells",
                                      "animation_cleanup",
                                      "sorting",
                                      "budget",
                                      "reference_cleanup",
                                      "complete"};
    const auto index = static_cast<std::size_t>(stage);
    return index < names.size() ? names[index] : "unknown";
}
// Start a synchronous timer only when gameplay profiling is active.
Scope::Scope(Phase phase, std::uint64_t value, bool includeInactive) noexcept : value(value), phase(phase)
{
    recorder = ActiveRecorder();
    if (!recorder || (!includeInactive && !recorder->Recording()))
    {
        recorder = nullptr;
        return;
    }
    context = Context(*recorder, phase, RecordKind::Span);
    start = recorder->Now();
}
// Retain slow detailed spans and aggregate all calls, including ones that completed after recording paused.
Scope::~Scope()
{
    Finish();
}
// Finish once so explicitly timed API calls do not accidentally include later suspended time.
void Scope::Finish() noexcept
{
    if (!recorder)
    {
        return;
    }
    const auto end = recorder->Now();
    const auto duration = end >= start ? end - start : 0;
    auto& aggregate = threadData.timings[static_cast<std::size_t>(phase)];
    ++aggregate.count;
    aggregate.total += duration;
    aggregate.maximum = std::max(aggregate.maximum, duration);
    if (duration >= recorder->SlowThreshold() || AlwaysRecord(phase))
    {
        context.timestamp = start;
        context.duration = duration;
        context.value = value;
        recorder->Push(context);
    }
    recorder = nullptr;
}
// Initialize per-callback context before measuring any plugin work.
Callback::Callback(Phase phase, std::uint32_t frame, bool pauseRecording) noexcept : phase(phase)
{
    recorder = ActiveRecorder();
    if (!recorder)
    {
        return;
    }
    // This gate runs before Scene::Tick can skip a repeated graphics frame.
    if (pauseRecording)
    {
        recorder->SetGameplay(false);
    }
    if (threadData.callbacks++ == 0)
    {
        threadData.context = {};
        threadData.context.thread = CurrentThread();
        threadData.context.frame = frame;
        threadData.context.segment = recorder->Segment();
    }
    timed = recorder->Recording();
    if (timed)
    {
        start = recorder->Now();
    }
}
// Measure the enclosing callback separately from its nested phase totals and flush fixed-storage aggregates.
Callback::~Callback()
{
    if (!recorder)
    {
        return;
    }
    if (timed)
    {
        auto record = threadData.context;
        record.phase = phase;
        record.kind = RecordKind::Span;
        record.timestamp = start;
        const auto end = recorder->Now();
        record.duration = end >= start ? end - start : 0;
        recorder->Push(record);
    }
    if (--threadData.callbacks == 0)
    {
        Flush(*recorder);
    }
}
// Label one executing slice; no timer or engine object survives suspension through this context.
CaptureContext::CaptureContext(std::uint64_t capture, CaptureStage stage) noexcept
    : previousCapture(threadData.context.capture), previousStage(threadData.context.stage)
{
    threadData.context.capture = capture;
    threadData.context.stage = stage;
}
// Restore the surrounding callback's labels after the slice and its cleanup have completed.
CaptureContext::~CaptureContext()
{
    if (auto* recorder = ActiveRecorder())
    {
        Flush(*recorder);
    }
    threadData.context.capture = previousCapture;
    threadData.context.stage = previousStage;
}

struct TraceWriter::Implementation
{
    Recorder& recorder;
    Options options;
    std::filesystem::path path;
    std::string buildId, modulePath, runtime;
    std::mutex mutex;
    std::condition_variable ready;
    bool stopping{};
    std::thread worker;

    // Own exporter metadata before starting the background consumer.
    Implementation(Recorder& recorder, std::filesystem::path path, std::string buildId,
                   std::string modulePath, std::string runtime, Options options)
        : recorder(recorder), options(options), path(std::move(path)), buildId(std::move(buildId)),
          modulePath(std::move(modulePath)), runtime(std::move(runtime)), worker([this] { Run(); })
    {
    }
    // Stop after draining already-published records; joining is confined to tests and orderly shutdown.
    ~Implementation()
    {
        {
            std::scoped_lock lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        worker.join();
    }
    // Serialize numeric observations on the consumer thread, with explicit record kind and nanosecond units.
    std::string Line(const Record& record)
    {
        static constexpr std::array kinds{"span", "summary", "instant", "frame", "counter"};
        std::ostringstream line;
        line << "{\"type\":\"" << kinds[static_cast<std::size_t>(record.kind)] << "\",\"phase\":\""
             << PhaseName(record.phase) << "\",\"ts_ns\":" << record.timestamp
             << ",\"duration_ns\":" << record.duration << ",\"thread\":" << record.thread
             << ",\"frame\":" << record.frame << ",\"segment\":" << record.segment
             << ",\"capture\":" << record.capture << ",\"stage\":\"" << StageName(record.stage)
             << "\",\"value\":" << record.value << ",\"maximum\":" << record.maximum << "}\n";
        return line.str();
    }
    // Drain to a size-limited JSON-lines file; neither a slow nor a failed disk blocks producer callbacks.
    void Run() noexcept
    {
        try
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file)
            {
                recorder.Stop();
                return;
            }
            const auto utcNow = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
            const auto sinceOrigin = recorder.Now() - recorder.Origin();
            std::ostringstream header;
            header << "{\"type\":\"session\",\"schema\":1,\"build_id\":" << JsonString(buildId)
                   << ",\"module_path\":" << JsonString(modulePath) << ",\"runtime\":" << JsonString(runtime)
                   << ",\"steady_origin_ns\":" << recorder.Origin()
                   << ",\"utc_origin_ns\":" << utcNow - sinceOrigin
                   << ",\"slow_span_ns\":" << recorder.SlowThreshold()
                   << ",\"maximum_file_bytes\":" << options.maximumFileBytes
                   << ",\"frame_source\":\"world_to_post_processing_callback\"}\n";
            const auto metadata = header.str();
            if (metadata.size() + 256 > options.maximumFileBytes)
            {
                recorder.Stop();
                return;
            }
            file << metadata;
            std::uint64_t bytes = metadata.size(), records = 0, flushedThrough = 0;
            bool truncated = false;
            auto lastFlush = std::chrono::steady_clock::now();
            for (;;)
            {
                Record record;
                while (recorder.Pop(record))
                {
                    auto line = Line(record);
                    if (bytes + line.size() + 256 > options.maximumFileBytes)
                    {
                        truncated = true;
                        recorder.Stop();
                        break;
                    }
                    file << line;
                    bytes += line.size();
                    ++records;
                    flushedThrough = std::max(flushedThrough, record.timestamp + record.duration);
                }
                const auto now = std::chrono::steady_clock::now();
                std::unique_lock lock(mutex);
                const bool finish = stopping || truncated;
                if (finish || now - lastFlush >= std::chrono::seconds(1))
                {
                    std::ostringstream status;
                    status << "{\"type\":\"status\",\"written_records\":" << records
                           << ",\"dropped_records\":" << recorder.Dropped()
                           << ",\"flushed_through_ns\":" << flushedThrough
                           << ",\"recording\":" << (recorder.Recording() ? "true" : "false")
                           << ",\"truncated\":" << (truncated ? "true" : "false")
                           << ",\"closed\":" << (finish ? "true" : "false") << "}\n";
                    const auto line = status.str();
                    if (bytes + line.size() <= options.maximumFileBytes)
                    {
                        file << line;
                        bytes += line.size();
                    }
                    file.flush();
                    lastFlush = now;
                    if (!file)
                    {
                        recorder.Stop();
                        return;
                    }
                }
                if (finish)
                {
                    break;
                }
                ready.wait_for(lock, options.drainInterval, [this] { return stopping; });
            }
        }
        catch (...)
        {
            recorder.Stop();
        }
    }
};
// Start the optional output worker without borrowing engine resources or producer stack data.
TraceWriter::TraceWriter(Recorder& recorder, const std::filesystem::path& path, std::string buildId,
                         std::string modulePath, std::string runtime, Options options)
    : implementation(std::make_unique<Implementation>(recorder, path, std::move(buildId),
                                                      std::move(modulePath), std::move(runtime), options))
{
}
// Release only through the implementation's orderly drain/join path.
TraceWriter::~TraceWriter() = default;
// Identify the loaded code module rather than assuming the DLL came from the workspace build folder.
std::string ModulePath()
{
#ifdef _WIN32
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ModulePath), &module))
    {
        return {};
    }
    std::wstring path(32768, L'\0');
    const auto count = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    path.resize(count);
    const auto utf8 = std::filesystem::path(path).u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
#else
    return {};
#endif
}
// Retain profiling resources past DLL detach, matching other engine-facing process-lifetime services.
std::filesystem::path Start(const std::filesystem::path& directory, std::string buildId, std::string runtime)
{
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const auto path = directory / ("Windowsill-profile-" + std::to_string(stamp) + ".jsonl");
    auto* recorder = new Recorder;
    // Startup is serialized before scene tasks and render observations can be recorded.
    auto* writer = new TraceWriter(*recorder, path, std::move(buildId), ModulePath(), std::move(runtime));
    static_cast<void>(writer);
    SetRecorder(recorder);
    return path;
}
} // namespace ws::profiling
