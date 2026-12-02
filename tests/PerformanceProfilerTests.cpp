// Verify real timing attribution, bounded recording, cancellation cleanup coverage, and background export.
#include "TestSupport.h"
#include "core/PerformanceProfiler.h"
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace
{
std::atomic<std::uint64_t> trackedAllocations{};
std::atomic<bool> trackAllocations{};
} // namespace
// Count standard allocations in an explicitly selected producer-only regression section.
void* operator new(std::size_t size)
{
    if (trackAllocations.load(std::memory_order_relaxed))
    {
        ++trackedAllocations;
    }
    if (void* allocation = std::malloc(size ? size : 1))
    {
        return allocation;
    }
    throw std::bad_alloc();
}
// Release memory allocated by the fixture's standard allocation hook.
void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}
// Preserve sized deallocation when the compiler selects it for fixture containers.
void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

namespace
{
using namespace ws::profiling;
using test::Require;
std::atomic<std::uint64_t> fakeTime{}, clockReads{};

// Supply elapsed time independently of recorder call counts, including long indivisible work.
std::uint64_t FakeClock() noexcept
{
    ++clockReads;
    return fakeTime.load();
}
// Restore global producer routing before the fixture recorder is destroyed.
class RecordingFixture
{
  public:
    std::unique_ptr<Recorder> recorder;
    Recorder* previous;
    // Install a heap-owned recorder so its fixed buffer does not consume the Windows test stack.
    RecordingFixture()
        : recorder(std::make_unique<Recorder>(Options{.clock = FakeClock})),
          previous(SetRecorder(recorder.get()))
    {
    }
    // Restore the preceding installation after all test producers have stopped.
    ~RecordingFixture()
    {
        SetRecorder(previous);
    }
    // Drain numeric observations for direct assertions against the production recorder.
    std::vector<Record> Drain()
    {
        std::vector<Record> records;
        Record record;
        while (recorder->Pop(record))
        {
            records.push_back(record);
        }
        return records;
    }
};

// Verify a slow operation is measured as slow even when it contains no cooperative yield.
void CheckRealElapsedAttribution()
{
    fakeTime = 100;
    RecordingFixture fixture;
    SetGameplay(true);
    {
        Callback callback(Phase::GameUpdate, 17);
        CaptureContext job(4, CaptureStage::Structures);
        {
            Scope capture(Phase::CaptureSlice);
            {
                Scope api(Phase::TextureViewCreation);
                fakeTime += 12000000;
                Count(Phase::TextureViewsCreated);
            }
            fakeTime += 100000;
        }
        // Model the destructor work that the earlier slice-only tests did not time.
        {
            Scope cancellation(Phase::Cancellation);
            fakeTime += 9000000;
        }
    }
    bool slowApi = false, callbackIncludesCleanup = false, slowCleanup = false, counter = false;
    for (const auto& record : fixture.Drain())
    {
        if (record.kind == RecordKind::Span && record.phase == Phase::TextureViewCreation)
        {
            slowApi = record.duration == 12000000 && record.capture == 4 && record.frame == 17;
        }
        if (record.kind == RecordKind::Span && record.phase == Phase::Cancellation)
        {
            slowCleanup = record.duration == 9000000;
        }
        if (record.kind == RecordKind::Span && record.phase == Phase::GameUpdate)
        {
            callbackIncludesCleanup = record.duration == 21100000;
        }
        if (record.kind == RecordKind::Counter && record.phase == Phase::TextureViewsCreated)
        {
            counter = record.value == 1 && record.capture == 4;
        }
    }
    Require(slowApi && slowCleanup && callbackIncludesCleanup && counter,
            "profiling hid indivisible work, destruction time, or resource creation behind the slice budget");
}
// Prove fast calls aggregate without emitting one detailed event per sample.
void CheckFastAggregationAndDisabledPath()
{
    fakeTime = 0;
    RecordingFixture fixture;
    const auto initialReads = clockReads.load();
    {
        Callback callback(Phase::GameUpdate, 0);
        Scope ignored(Phase::AnimationSample);
    }
    Require(clockReads == initialReads, "inactive gameplay profiling queried its clock");
    SetGameplay(true);
    {
        Callback callback(Phase::GameUpdate, 3);
        for (unsigned sample = 0; sample < 2048; ++sample)
        {
            Scope animation(Phase::AnimationSample);
            fakeTime += 100;
        }
        Scope opened(Phase::DdsOpen);
        fakeTime += 500;
        opened.Finish();
        fakeTime += 1000000000;
    }
    unsigned summaries = 0, detailedSamples = 0;
    bool explicitFinish = false;
    for (const auto& record : fixture.Drain())
    {
        if (record.phase == Phase::AnimationSample && record.kind == RecordKind::Summary)
        {
            ++summaries;
            Require(record.value == 2048 && record.duration == 204800 && record.maximum == 100,
                    "fast sample aggregation changed counts or timing units");
        }
        if (record.phase == Phase::AnimationSample && record.kind == RecordKind::Span)
        {
            ++detailedSamples;
        }
        if (record.phase == Phase::DdsOpen && record.kind == RecordKind::Summary)
        {
            explicitFinish = record.duration == 500 && record.value == 1;
        }
    }
    Require(summaries == 1 && detailedSamples == 0 && explicitFinish,
            "fast operations flooded the trace or an explicitly closed timer included suspended time");
    SetGameplay(false);
    const auto pausedReads = clockReads.load();
    {
        Callback callback(Phase::GameUpdate, 4);
        Scope ignored(Phase::GeometryCapture);
    }
    Require(clockReads == pausedReads, "menu/paused callbacks continued collecting timings");
}
// Pause observation must precede the scene frame gate, and pending teardown must remain measurable.
void CheckPausedFrameAndCleanup()
{
    fakeTime = 0;
    RecordingFixture fixture;
    SetGameplay(true);
    {
        Callback pause(Phase::GameUpdate, 9, true);
    }
    const auto pausedReads = clockReads.load();
    for (unsigned repeat = 0; repeat < 20; ++repeat)
    {
        Callback paused(Phase::GameUpdate, 9, true);
        Scope ignored(Phase::SceneTick);
    }
    Require(clockReads == pausedReads, "a frozen graphics frame kept idle menu callbacks recording");
    {
        Callback loading(Phase::GameUpdate, 9, true);
        CaptureContext job(7, CaptureStage::References);
        Scope cleanup(Phase::Cancellation, 0, true);
        fakeTime += 8000000;
        Observe(Phase::CaptureCancelled, static_cast<std::uint64_t>(CancelReason::UnstableScene), 25, true);
    }
    bool measured = false, identified = false;
    for (const auto& record : fixture.Drain())
    {
        if (record.kind == RecordKind::Span && record.phase == Phase::Cancellation)
        {
            measured = record.duration == 8000000 && record.capture == 7;
        }
        if (record.kind == RecordKind::Instant && record.phase == Phase::CaptureCancelled)
        {
            identified = record.value == static_cast<std::uint64_t>(CancelReason::UnstableScene) &&
                         record.maximum == 25;
        }
    }
    Require(measured && identified, "menu/load pausing hid pending job destruction");
}
// Keep menu gaps separate from world-frame cadence while preserving contiguous gameplay observations.
void CheckWorldCadence()
{
    fakeTime = 0;
    RecordingFixture fixture;
    SetGameplay(true);
    WorldFrame(10);
    fakeTime += 16000000;
    WorldFrame(11);
    WorldFrame(11);
    SetGameplay(false);
    fakeTime += 5000000000;
    SetGameplay(true);
    WorldFrame(12);
    fakeTime += 17000000;
    WorldFrame(13);
    std::vector<std::uint64_t> intervals;
    for (const auto& record : fixture.Drain())
    {
        if (record.kind == RecordKind::Frame)
        {
            intervals.push_back(record.duration);
        }
    }
    Require(intervals == std::vector<std::uint64_t>({0, 16000000, 0, 17000000}),
            "world cadence counted duplicate calls or reported menu time as a gameplay stall");
}
// Stress production queue publication with simultaneous producers and a deliberately delayed consumer.
void CheckBoundedQueue()
{
    auto queue = std::make_unique<RecordBuffer<128>>();
    std::vector<std::thread> producers;
    for (unsigned thread = 0; thread < 4; ++thread)
    {
        producers.emplace_back(
            [&, thread]
            {
                for (unsigned index = 0; index < 2000; ++index)
                {
                    Record record;
                    record.thread = thread + 1;
                    record.timestamp = index;
                    record.value = record.timestamp ^ record.thread;
                    queue->Push(record);
                }
            });
    }
    for (auto& producer : producers)
    {
        producer.join();
    }
    Record record;
    unsigned read = 0;
    while (queue->Pop(record))
    {
        Require(record.value == (record.timestamp ^ record.thread),
                "queue published a partially written observation");
        ++read;
    }
    Require(read <= 128 && read + queue->Dropped() == 8000,
            "full queue blocked, grew, or lost its drop accounting");
    Require(queue->Push(Record{}) && queue->Pop(record), "bounded queue did not recover after being drained");
    const auto initialDrops = queue->Dropped();
    std::atomic<unsigned> finished{};
    producers.clear();
    for (unsigned thread = 0; thread < 4; ++thread)
    {
        producers.emplace_back(
            [&, thread]
            {
                for (unsigned index = 0; index < 2000; ++index)
                {
                    Record next;
                    next.thread = thread + 1;
                    next.timestamp = index;
                    next.value = next.timestamp ^ next.thread;
                    queue->Push(next);
                }
                finished.fetch_add(1, std::memory_order_release);
            });
    }
    read = 0;
    for (;;)
    {
        if (queue->Pop(record))
        {
            Require(record.value == (record.timestamp ^ record.thread),
                    "concurrent drain observed torn data");
            ++read;
        }
        else if (finished.load(std::memory_order_acquire) == 4)
        {
            break;
        }
        else
        {
            std::this_thread::yield();
        }
    }
    for (auto& producer : producers)
    {
        producer.join();
    }
    while (queue->Pop(record))
    {
        ++read;
    }
    Require(read + queue->Dropped() - initialDrops == 8000,
            "concurrent drain lost a reservation or observation");
}
// Verify the actual producer implementation does not allocate and print its per-scope CPU overhead.
void CheckProducerOverhead()
{
    auto recorder = std::make_unique<Recorder>();
    auto* previous = SetRecorder(recorder.get());
    SetGameplay(true);
    trackedAllocations = 0;
    const auto begin = std::chrono::steady_clock::now();
    trackAllocations = true;
    {
        Callback callback(Phase::GameUpdate, 1);
        for (unsigned sample = 0; sample < 100000; ++sample)
        {
            Scope timing(Phase::AnimationSample);
            Count(Phase::TextureViewsCreated);
        }
    }
    trackAllocations = false;
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    SetRecorder(previous);
    Require(trackedAllocations == 0, "profiling producers allocated while measuring gameplay work");
    std::cout << "Profiler producer: " << std::chrono::duration<double, std::nano>(elapsed).count() / 100000
              << " ns per scope/counter pair, zero standard allocations\n";
}
// Verify writer metadata, loss reporting, output caps, and failure handling on the actual background path.
void CheckWriter(const std::filesystem::path& directory)
{
    fakeTime = 0;
    RecordingFixture fixture;
    SetGameplay(true);
    const auto output = directory / "profiling-fixture.jsonl";
    {
        TraceWriter writer(*fixture.recorder, output, "fixture-build", "C:\\mods\\quoted\"module.dll",
                           "fixture-runtime");
        Callback callback(Phase::GameUpdate, 7);
        {
            Scope capture(Phase::CaptureSlice);
            fakeTime += 1200000;
        }
    }
    std::ifstream file(output);
    const std::string content((std::istreambuf_iterator<char>(file)), {});
    Require(content.find("\"build_id\":\"fixture-build\"") != std::string::npos &&
                content.find("quoted\\\"module.dll") != std::string::npos &&
                content.find("\"phase\":\"capture_slice\"") != std::string::npos &&
                content.find("\"closed\":true") != std::string::npos,
            "background exporter lost metadata, escaped paths, queued records, or completion status");
    file.close();
    fixture.recorder = std::make_unique<Recorder>(Options{.clock = FakeClock});
    SetRecorder(fixture.recorder.get());
    SetGameplay(true);
    for (unsigned index = 0; index < 500; ++index)
    {
        Observe(Phase::CaptureCounts, index);
    }
    const auto capped = directory / "profiling-capped.jsonl";
    {
        TraceWriter writer(*fixture.recorder, capped, "fixture", "module", "runtime",
                           Options{.maximumFileBytes = 2048});
    }
    Require(std::filesystem::file_size(capped) <= 2048 && !fixture.recorder->Recording(),
            "exporter ignored its disk limit or continued recording after truncation");
    std::ifstream cappedFile(capped);
    const std::string cappedContent((std::istreambuf_iterator<char>(cappedFile)), {});
    Require(cappedContent.find("\"truncated\":true") != std::string::npos,
            "truncated output was reported as complete");
    cappedFile.close();
    fixture.recorder = std::make_unique<Recorder>(Options{.clock = FakeClock});
    SetRecorder(fixture.recorder.get());
    SetGameplay(true);
    {
        TraceWriter failure(*fixture.recorder, directory / "absent" / "output.jsonl", "fixture", "module",
                            "runtime");
    }
    Require(!fixture.recorder->Recording(), "failed output left profiling producers running");
    std::filesystem::remove(output);
    std::filesystem::remove(capped);
}
} // namespace

// Run profiler correctness checks independently of Skyrim, engine objects, or graphics hardware.
int main(int argc, char** argv)
{
    const auto root = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::current_path();
    const auto directory =
        root /
        ("profiling-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(directory);
    const auto result = test::Run(
        {{"elapsed API time and cancellation inside complete callbacks", CheckRealElapsedAttribution},
         {"fast aggregation and disabled producer path", CheckFastAggregationAndDisabledPath},
         {"world cadence excludes menu gaps", CheckWorldCadence},
         {"paused frozen frame and pending cancellation", CheckPausedFrameAndCleanup},
         {"bounded multi-producer observations", CheckBoundedQueue},
         {"allocation-free producer overhead", CheckProducerOverhead},
         {"background export and output limit", [&] { CheckWriter(directory); }}});
    std::filesystem::remove(directory);
    return result;
}
