// Collect bounded, allocation-free gameplay timing records and write them off the game/render threads.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace ws::profiling
{
enum class Phase : std::uint16_t
{
    GameUpdate,
    GlassPreview,
    SceneTick,
    UpdateLock,
    RenderCallback,
    WorldFrame,
    CaptureCoordinator,
    CaptureConstruction,
    CaptureSlice,
    CapturePublication,
    Cancellation,
    Retirement,
    RetireDraw,
    PaneDiscovery,
    FramePublication,
    CellEnumeration,
    GeometryCapture,
    SkinnedGeometry,
    MaterialCapture,
    TextureViewCreation,
    TextureDigest,
    DdsOpen,
    DdsRead,
    DdsHash,
    ApertureMapCreation,
    AnimationClone,
    AnimationSample,
    EffectClone,
    EffectSample,
    ResourceAccounting,
    CaptureCounts,
    CaptureFinished,
    CaptureCancelled,
    SceneState,
    TextureViewsCreated,
    DdsBytesRead,
    GeometryDrawsCaptured,
    ReferencesCollected,
    Count
};
enum class CaptureStage : std::uint16_t
{
    None,
    References,
    Doors,
    Skyline,
    Water,
    Structures,
    Details,
    Roots,
    Shells,
    AnimationCleanup,
    Sorting,
    Budget,
    ReferenceCleanup,
    Complete
};
enum class RecordKind : std::uint16_t
{
    Span,
    Summary,
    Instant,
    Frame,
    Counter
};
enum class CancelReason : std::uint16_t
{
    Unspecified,
    SaveReset,
    SettingsChanged,
    UnstableScene,
    CellChanged,
    Disabled,
    Failure
};

struct Record
{
    std::uint64_t timestamp{}, duration{}, capture{}, value{}, maximum{};
    std::uint32_t thread{}, frame{}, segment{};
    Phase phase{};
    CaptureStage stage{};
    RecordKind kind{};
};

// Fixed-capacity multi-producer/single-consumer queue; contention drops records instead of blocking gameplay.
template <std::size_t Capacity> class RecordBuffer
{
  public:
    // Initialize slot sequence numbers before producers can publish any records.
    RecordBuffer()
    {
        for (std::size_t index = 0; index < Capacity; ++index)
        {
            slots[index].sequence = index;
        }
    }
    // Publish in a bounded number of attempts with no allocation or wait for the consumer.
    bool Push(const Record& record) noexcept
    {
        auto position = write.load(std::memory_order_relaxed);
        for (unsigned attempt = 0; attempt < 4; ++attempt)
        {
            auto& slot = slots[position % Capacity];
            const auto sequence = slot.sequence.load(std::memory_order_acquire);
            const auto difference = static_cast<std::intptr_t>(sequence - position);
            if (difference < 0)
            {
                break;
            }
            if (difference == 0 &&
                write.compare_exchange_weak(position, position + 1, std::memory_order_relaxed))
            {
                slot.record = record;
                slot.sequence.store(position + 1, std::memory_order_release);
                return true;
            }
            position = write.load(std::memory_order_relaxed);
        }
        dropped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Read the next completely published slot from the single writer thread.
    bool Pop(Record& record) noexcept
    {
        auto& slot = slots[read % Capacity];
        if (slot.sequence.load(std::memory_order_acquire) != read + 1)
        {
            return false;
        }
        record = slot.record;
        slot.sequence.store(read + Capacity, std::memory_order_release);
        ++read;
        return true;
    }
    // Expose loss so reports never mistake an incomplete capture for a clean performance result.
    std::uint64_t Dropped() const noexcept
    {
        return dropped.load(std::memory_order_relaxed);
    }

  private:
    struct Slot
    {
        std::atomic<std::size_t> sequence{};
        Record record;
    };
    std::array<Slot, Capacity> slots;
    std::atomic<std::size_t> write{};
    std::size_t read{};
    std::atomic<std::uint64_t> dropped{};
};

struct Options
{
    using Clock = std::uint64_t (*)() noexcept;
    Clock clock{};
    std::uint64_t slowSpanNanoseconds{250000};
    std::uint64_t maximumFileBytes{128ull * 1024 * 1024};
    std::chrono::milliseconds drainInterval{100};
};

class Recorder
{
  public:
    // Accept a deterministic clock in fixtures; production uses the process monotonic clock.
    explicit Recorder(Options options = {});
    // Read the same monotonic clock used for records and session correlation.
    std::uint64_t Now() const noexcept;
    // Bound trace memory independently of disk speed and report any lost records.
    void Push(Record record) noexcept;
    // Drain queued observations from one writer or a component fixture.
    bool Pop(Record& record) noexcept;
    // Enable gameplay recording without changing capture or rendering policy.
    void SetGameplay(bool active) noexcept;
    // Report whether new timing scopes should be measured.
    bool Recording() const noexcept;
    // Identify separate gameplay sections so loading/menu gaps are not reported as frame stalls.
    std::uint32_t Segment() const noexcept;
    // Generate capture identities without depending on cell or building identifiers.
    std::uint64_t NextCapture() noexcept;
    // Expose the session epoch for external timing correlation.
    std::uint64_t Origin() const noexcept
    {
        return origin;
    }
    // Expose loss and the configured slow-call threshold to the exporter and fixtures.
    std::uint64_t Dropped() const noexcept
    {
        return buffer.Dropped();
    }
    std::uint64_t SlowThreshold() const noexcept
    {
        return options.slowSpanNanoseconds;
    }
    // Stop collecting when the writer reaches its output limit or fails.
    void Stop() noexcept;

  private:
    Options options;
    std::uint64_t origin{};
    RecordBuffer<8192> buffer;
    std::atomic<bool> gameplay{}, stopped{};
    std::atomic<std::uint32_t> segment{};
    std::atomic<std::uint64_t> captureSequence{};
};

// Install a recorder at startup or substitute one for a scoped regression fixture.
Recorder* SetRecorder(Recorder* recorder) noexcept;
// Read the recorder without initializing a singleton or allocating in a hot path.
Recorder* ActiveRecorder() noexcept;
// Select recording state after the existing game availability checks have run.
void SetGameplay(bool active) noexcept;
// Allocate an observation identity only when profiling is configured.
std::uint64_t NextCapture() noexcept;
// Label resumed capture work; this stores no engine pointers and never spans a suspended timer.
void SetStage(CaptureStage stage) noexcept;
// Append a numeric observation within the current callback context.
void Observe(Phase phase, std::uint64_t value = 0, std::uint64_t maximum = 0,
             bool includeInactive = false) noexcept;
// Aggregate cheap operation/byte counters instead of enqueueing one event per resource.
void Count(Phase phase, std::uint64_t amount = 1) noexcept;
// Record world-render callback cadence; this is deliberately not labelled as DXGI Present timing.
void WorldFrame(std::uint32_t frame) noexcept;
// Resolve stable exporter names without allocating producer-side strings.
std::string_view PhaseName(Phase phase) noexcept;
// Resolve capture-stage names while exporting records.
std::string_view StageName(CaptureStage stage) noexcept;

class Scope
{
  public:
    // Time only a synchronous operation; never place this scope across a coroutine suspension.
    explicit Scope(Phase phase, std::uint64_t value = 0, bool includeInactive = false) noexcept;
    // Close a single API-call measurement before later work or a coroutine suspension.
    void Finish() noexcept;
    // Aggregate every measured call and retain detailed spans for slow operations.
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

  private:
    Recorder* recorder{};
    std::uint64_t start{}, value{};
    Phase phase{};
    Record context;
};

class Callback
{
  public:
    // Measure the complete callback, including nested work, cancellation, and scope destruction.
    Callback(Phase phase, std::uint32_t frame, bool pauseRecording = false) noexcept;
    // Export compressed per-phase counts and timings without writing files on the caller's thread.
    ~Callback();
    Callback(const Callback&) = delete;
    Callback& operator=(const Callback&) = delete;

  private:
    Recorder* recorder{};
    std::uint64_t start{};
    bool timed{};
    Phase phase{};
};

class CaptureContext
{
  public:
    // Associate this update slice with a job while keeping context local to its executing thread.
    CaptureContext(std::uint64_t capture, CaptureStage stage = CaptureStage::None) noexcept;
    // Restore the caller's labels before another job or frame callback executes.
    ~CaptureContext();

  private:
    std::uint64_t previousCapture{};
    CaptureStage previousStage{};
};

class TraceWriter
{
  public:
    // Start the file writer before gameplay; only this worker performs profiling output I/O.
    TraceWriter(Recorder& recorder, const std::filesystem::path& path, std::string buildId,
                std::string modulePath, std::string runtime, Options options = {});
    // Drain records and join in tests; production retains the writer until process exit.
    ~TraceWriter();
    TraceWriter(const TraceWriter&) = delete;
    TraceWriter& operator=(const TraceWriter&) = delete;

  private:
    struct Implementation;
    std::unique_ptr<Implementation> implementation;
};

// Start an optional process-lifetime capture and report its path during startup.
std::filesystem::path Start(const std::filesystem::path& directory, std::string buildId, std::string runtime);
// Report the actual module containing the profiling code for loaded-build verification.
std::string ModulePath();
} // namespace ws::profiling
