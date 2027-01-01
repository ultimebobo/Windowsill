// Exercise cooperative capture slices, cancellation, ownership, and asynchronous diagnostic output.
#include "TestSupport.h"
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"
#include "core/AsyncFileWriter.h"
#include "core/FrameUpdateGate.h"
#include "core/IncrementalHash.h"
#include "core/IncrementalRead.h"
#include "config/ApertureProfiles.h"
#include <algorithm>
#include <array>
#include <memory>
#include <numeric>
#include <random>
#include <thread>
#include <unordered_map>

namespace
{
using test::Require;
using ws::IncrementalTask;

struct CancellationState
{
    std::thread::id owner{std::this_thread::get_id()};
    unsigned reads{}, released{}, wrongThreadReleases{};
    std::chrono::steady_clock::time_point now{};
};

struct RetainedInput
{
    CancellationState& state;
    // Keep an observable owner whose destruction contributes deterministic cleanup time.
    explicit RetainedInput(CancellationState& state) : state(state) {}
    // Model an engine release without consulting mutable scene state.
    ~RetainedInput()
    {
        ++state.released;
        state.wrongThreadReleases += std::this_thread::get_id() != state.owner;
        state.now += std::chrono::microseconds(25);
    }
};

// Suspend a large nested reference/track capture before it can publish its result.
IncrementalTask RetainCancellationInputs(ws::DeferredReleaseQueue& retirement, CancellationState& state,
                                         bool& published, unsigned count, bool associative,
                                         bool failAfterSuspension = false)
{
    ws::DeferredContainer<std::vector<std::unique_ptr<RetainedInput>>> references(&retirement);
    ws::DeferredContainer<std::unordered_map<unsigned, std::unique_ptr<RetainedInput>>> tracks(&retirement);
    for (unsigned index = 0; index < count; ++index)
    {
        ++state.reads;
        if (associative)
        {
            tracks.Get().emplace(index, std::make_unique<RetainedInput>(state));
        }
        else
        {
            references.Get().push_back(std::make_unique<RetainedInput>(state));
        }
    }
    co_await IncrementalTask::Pause{};
    if (associative && failAfterSuspension)
    {
        throw std::runtime_error("retained capture failure");
    }
    if (!associative)
    {
        co_await RetainCancellationInputs(retirement, state, published, count, true, failAfterSuspension);
    }
    ++state.reads;
    published = true;
}

// Cancel the production coroutine/collection ownership path without releasing a large scene in one callback.
void CheckDeferredCancellation()
{
    for (unsigned count : {1u, 4096u, 32768u})
    {
        CancellationState state;
        ws::DeferredReleaseQueue retirement;
        bool published = false;
        auto capture = RetainCancellationInputs(retirement, state, published, count, false);
        Require(capture.Resume() && capture.Resume(), "fixture did not suspend inside nested capture");
        const auto reads = state.reads;
        capture = {};
        Require(!published && state.released == 0 && !retirement.Empty(),
                "cancellation published partial output or synchronously released retained inputs");
        Require(!capture.Resume(), "cancelled scene reads remained runnable");

        // The same retirement path continues independently of capture, pause, or loading state.
        unsigned updates = 0;
        while (!retirement.Empty())
        {
            const auto before = state.released;
            const auto deadline = state.now + std::chrono::microseconds(500);
            retirement.ReleaseUntil([&] { return state.now; }, deadline);
            Require(state.released > before && state.released - before <= 20,
                    "cancelled capture cleanup exceeded its per-update release budget");
            Require(state.reads == reads && !published, "retirement resumed stale scene reads");
            Require(++updates <= count * 2, "cancelled capture retirement failed to drain");
        }
        Require(state.released == count * 2 && state.wrongThreadReleases == 0,
                "retirement leaked inputs or released them on a background thread");
        Require(count == 1 || updates > 1, "large cancellation was drained in one update");
    }

    // Exception unwinding must transfer the same nested owners before the caller handles failure.
    {
        CancellationState state;
        ws::DeferredReleaseQueue retirement;
        bool published = false, caught = false;
        auto capture = RetainCancellationInputs(retirement, state, published, 256, false, true);
        try
        {
            while (capture.Resume())
            {
            }
        }
        catch (const std::runtime_error&)
        {
            caught = true;
        }
        Require(caught && !capture && !published && state.released == 0 && !retirement.Empty(),
                "failed capture destroyed retained owners inline or lost its error");
        capture = {};
        const auto deadline = state.now + std::chrono::microseconds(500);
        retirement.ReleaseUntil([&] { return state.now; }, deadline);
        Require(state.released == 20, "failure cleanup bypassed the cooperative release budget");
        while (retirement.ReleaseOne())
        {
        }
        Require(state.released == 512, "failed capture leaked nested owners");
    }

    // A frozen clock must still respect the defensive step bound, and an expired deadline releases nothing.
    CancellationState state;
    ws::DeferredReleaseQueue retirement;
    std::vector<std::unique_ptr<RetainedInput>> partialPanes;
    for (unsigned index = 0; index < 64; ++index)
    {
        partialPanes.push_back(std::make_unique<RetainedInput>(state));
    }
    retirement.Retire(partialPanes);
    Require(partialPanes.empty() && state.released == 0, "partial pane transfer released owners inline");
    const auto frozenClock = [] { return std::chrono::steady_clock::time_point{}; };
    retirement.ReleaseUntil(frozenClock, {}, 7);
    Require(state.released == 0, "an exhausted shared deadline still released cancelled inputs");
    retirement.ReleaseUntil(frozenClock, std::chrono::steady_clock::time_point{} + std::chrono::seconds(1), 7);
    Require(state.released == 7, "a frozen clock bypassed the retirement step limit");
    while (retirement.ReleaseOne())
    {
    }
    Require(state.released == 64 && retirement.Empty(), "partial pane retirement leaked owners");
}

// Ensure a faster task pump cannot spend several capture slices in the same game frame.
void CheckFrameBudgetGate()
{
    ws::FrameUpdateGate gate;
    std::vector<unsigned> admitted;
    for (unsigned frame : std::array<unsigned, 11>{0, 0, 0, 1, 1, 2, 2, UINT32_MAX, UINT32_MAX, 0, 0})
    {
        if (gate.Enter(frame))
        {
            admitted.push_back(frame);
        }
    }
    Require(admitted == std::vector<unsigned>({0, 1, 2, UINT32_MAX, 0}),
            "duplicate scheduler callbacks multiplied the per-frame capture budget");
    gate.Reset();
    Require(gate.Enter(0) && !gate.Enter(0), "save reset did not restart frame admission safely");
}

// Execute nested work on its owner thread, publishing only a complete replacement.
IncrementalTask CaptureValues(std::vector<unsigned>& values, std::thread::id owner)
{
    for (unsigned index = 0; index < 100; ++index)
    {
        co_await IncrementalTask::Pause{};
        Require(std::this_thread::get_id() == owner, "capture accessed inputs from a worker thread");
        values.push_back(100 - index);
    }
}
// Compose a multi-stage capture while preserving the previous published snapshot.
IncrementalTask PublishCapture(std::shared_ptr<const std::vector<unsigned>>& published, unsigned& destroyed)
{
    struct Lifetime
    {
        unsigned& destroyed;
        // Verify suspended nested resources are released on cancellation.
        ~Lifetime()
        {
            ++destroyed;
        }
    } lifetime{destroyed};
    auto next = std::make_shared<std::vector<unsigned>>();
    co_await CaptureValues(*next, std::this_thread::get_id());
    co_await ws::SortIncrementally(*next, std::less<unsigned>{});
    published = next;
}
// Check deterministic slice limits and atomic publication across nested resumptions.
void CheckSlicesAndPublication()
{
    const auto previous = std::make_shared<const std::vector<unsigned>>(std::initializer_list<unsigned>{7});
    std::shared_ptr<const std::vector<unsigned>> published = previous;
    unsigned destroyed = 0;
    auto task = PublishCapture(published, destroyed);
    unsigned clockReads = 0, updates = 0;
    const auto clock = [&]
    { return std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(clockReads++); };
    while (task)
    {
        task.RunSlice(clock, std::chrono::milliseconds(2));
        ++updates;
        if (task)
        {
            Require(published == previous, "a partial exterior snapshot replaced the completed one");
        }
        Require(updates < 2000, "nested capture failed to finish");
    }
    Require(updates > 50 && destroyed == 1, "capture ignored its CPU slice or leaked nested ownership");
    Require(published->size() == 100 && published->front() == 1 && published->back() == 100,
            "incremental traversal or sorting changed captured results");
    auto cancelled = PublishCapture(published, destroyed);
    for (unsigned step = 0; step < 20; ++step)
    {
        cancelled.Resume();
    }
    const auto completed = published;
    cancelled = {};
    Require(destroyed == 2 && published == completed, "cancelled capture published or retained old work");
    unsigned reads = 0;
    std::vector<unsigned> values;
    auto limited = CaptureValues(values, std::this_thread::get_id());
    limited.RunSlice(
        [&]
        {
            ++reads;
            return std::chrono::steady_clock::time_point{};
        },
        std::chrono::seconds(1), 5);
    Require(values.size() == 4 && reads == 6, "fixed-clock input bypassed the defensive step bound");
}
// Raise an error after yielding inside a nested capture.
IncrementalTask FailCapture()
{
    co_await IncrementalTask::Pause{};
    throw std::runtime_error("capture fixture failure");
}
// Propagate nested errors through the same coroutine composition used by production capture.
IncrementalTask NestedFailure()
{
    co_await FailCapture();
}
// Ensure failures return to the game-thread handler and cancellation stays safe afterwards.
void CheckFailures()
{
    auto task = NestedFailure();
    bool caught = false;
    try
    {
        while (task.Resume())
        {
        }
    }
    catch (const std::runtime_error&)
    {
        caught = true;
    }
    Require(caught && !task, "nested capture error was lost or left a runnable coroutine");
}
// Confirm sorting is stable and retains all caller-owned resources even when interrupted.
void CheckSortOwnership()
{
    struct Value
    {
        unsigned key, order;
        std::unique_ptr<unsigned> resource;
    };
    std::mt19937 random(17);
    for (unsigned count : {0, 1, 2, 31, 256})
    {
        std::vector<Value> values;
        for (unsigned index = 0; index < count; ++index)
        {
            values.push_back({static_cast<unsigned>(random() % 9), index, std::make_unique<unsigned>(index)});
        }
        std::vector<std::pair<unsigned, unsigned>> expected;
        for (const auto& value : values)
        {
            expected.emplace_back(value.key, value.order);
        }
        std::stable_sort(expected.begin(), expected.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        auto task =
            ws::SortIncrementally(values, [](const Value& a, const Value& b) { return a.key < b.key; });
        while (task.Resume())
        {
            for (const auto& value : values)
            {
                Require(value.resource != nullptr, "sort stranded an owning draw between updates");
            }
        }
        for (unsigned index = 0; index < count; ++index)
        {
            Require(std::pair(values[index].key, values[index].order) == expected[index],
                    "incremental sorting changed priority order");
        }
    }
    std::vector<std::unique_ptr<unsigned>> resources;
    for (unsigned index = 0; index < 64; ++index)
    {
        resources.push_back(std::make_unique<unsigned>(64 - index));
    }
    auto task = ws::SortIncrementally(resources, [](const auto& a, const auto& b) { return *a < *b; });
    for (unsigned step = 0; step < 15; ++step)
    {
        task.Resume();
    }
    Require(static_cast<bool>(task), "the cancellation test missed the suspended sort");
    task = {};
    for (const auto& resource : resources)
    {
        Require(resource != nullptr, "cancelled sort released captured resources");
    }
}
// Check the scheduler can interrupt large sorts without a clock query for every comparison.
void CheckDenseCaptureSort()
{
    std::vector<unsigned> values(12000);
    std::iota(values.rbegin(), values.rend(), 0);
    unsigned comparisons = 0;
    auto task = ws::SortIncrementally(values, [&](unsigned a, unsigned b)
    {
        ++comparisons;
        return a < b;
    });
    unsigned steps = 0;
    while (task)
    {
        const auto before = comparisons;
        task.Resume();
        Require(comparisons - before <= 16, "a merge monopolized a capture step");
        ++steps;
    }
    Require(std::ranges::is_sorted(values) && steps < 3 * values.size(),
            "dense capture sorting lost priority or resumed for every index");
}

// Verify optional map uploads receive complete bytes, even with a short final block.
void CheckIncrementalMapRead()
{
    constexpr unsigned size = 3 * 65536 + 13;
    std::unique_ptr<std::uint8_t[]> output;
    unsigned reads = 0, offset = 0;
    const auto reader = [&](std::uint8_t* bytes, unsigned count)
    {
        Require(count <= 65536 && offset + count <= size, "map read exceeded its block or file size");
        ++reads;
        for (unsigned index = 0; index < count; ++index)
        {
            bytes[index] = static_cast<std::uint8_t>(offset++ % 251);
        }
        return true;
    };
    auto task = ws::ReadIncrementally(output, size, reader);
    while (task)
    {
        const auto before = reads;
        task.Resume();
        Require(reads - before <= 1 && (!task || !output), "a map read blocked or published partial data");
    }
    Require(output && reads == 4 && offset == size, "the map lost its last block");
    for (unsigned index = 0; index < size; ++index)
    {
        Require(output[index] == index % 251, "map data changed across capture slices");
    }
    reads = offset = 0;
    {
        auto cancelled = ws::ReadIncrementally(output, size, reader);
        Require(cancelled.Resume() && cancelled.Resume() && reads == 1, "map read did not suspend");
    }
    Require(!output && reads == 1, "cancelled map became available for upload");
    auto failed = ws::ReadIncrementally(output, size, [](std::uint8_t*, unsigned) { return false; });
    while (failed.Resume())
    {
    }
    Require(!output, "failed map read exposed uninitialized bytes");
}

// Verify background writes publish the latest snapshot and report failures without blocking the producer.
void CheckDiagnosticWrites(const std::filesystem::path& root)
{
    const auto directory =
        root /
        ("incremental-output-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(directory);
    const auto output = directory / "mapping.json";
    {
        ws::AsyncFileWriter writer;
        auto first = writer.Submit(output, "first");
        Require(first.wait_for(std::chrono::seconds(5)) == std::future_status::ready && first.get(),
                "diagnostic worker did not write output");
        std::vector<std::future<bool>> writes;
        for (unsigned index = 0; index < 100; ++index)
        {
            writes.push_back(writer.Submit(output, std::to_string(index)));
        }
        Require(writes.back().wait_for(std::chrono::seconds(5)) == std::future_status::ready &&
                    writes.back().get(),
                "latest diagnostic write was lost");
        std::ifstream file(output);
        std::string content;
        file >> content;
        Require(content == "99", "stale queued diagnostics overwrote the latest mapping");
        file.close();
        const auto producer = std::this_thread::get_id();
        // A numeric mapping snapshot must be formatted on the writer and skipped when identical.
        const auto format = [producer]
        {
            Require(std::this_thread::get_id() != producer, "snapshot formatting blocked the producer");
            return std::string{"formatted mapping"};
        };
        auto formatted = writer.Submit(output, format, true);
        Require(formatted.wait_for(std::chrono::seconds(5)) == std::future_status::ready && formatted.get(),
                "deferred diagnostic formatting failed");
        std::filesystem::last_write_time(output, std::filesystem::last_write_time(output) - std::chrono::hours(1));
        const auto timestamp = std::filesystem::last_write_time(output);
        auto identical = writer.Submit(output, format, true);
        Require(identical.wait_for(std::chrono::seconds(5)) == std::future_status::ready && identical.get() &&
                    std::filesystem::last_write_time(output) == timestamp,
                "unchanged diagnostic snapshot was rewritten");
        auto failure = writer.Submit(directory / "missing" / "mapping.json", "fixture");
        Require(failure.wait_for(std::chrono::seconds(5)) == std::future_status::ready && !failure.get(),
                "failed diagnostic output was reported as successful");
    }
    std::filesystem::remove(output);
    std::filesystem::remove(directory);
}
// Frozen captures share their authored mask pixels, while explicit catalog changes stay isolated.
void CheckSharedApertureProfiles()
{
    ws::ApertureProfile profile;
    profile.mask.assign(1024 * 1024, 255);
    ws::ApertureProfiles original;
    original.push_back(profile);
    std::vector<ws::ApertureProfiles> captures(128, original);
    for (const auto& capture : captures)
    {
        Require(&capture[0] == &original[0] && capture[0].mask.data() == original[0].mask.data(),
                "capture startup copied the authored profiles or their mask storage");
    }
    auto replacement = original;
    replacement.push_back(profile);
    Require(replacement.size() == 2 && original.size() == 1 && captures.front().size() == 1,
            "editing a profile catalog mutated an in-flight capture");
    original.clear();
    Require(original.size() == 0 && captures.front()[0].mask.size() == 1024 * 1024,
            "clearing startup settings invalidated a frozen capture's aperture mask");
}
// Exercise the exact production hash pipeline with a known million-byte SHA-256 vector.
void CheckIncrementalHash()
{
    std::optional<ws::Sha256Digest> digest;
    unsigned reads = 0;
    std::uint32_t total = 0;
    auto hash = ws::HashIncrementally(digest, 1000000,
                                      [&](std::uint8_t* bytes, std::uint32_t count)
                                      {
                                          Require(count > 0 && count <= 64 * 1024,
                                                  "hashing requested an unbounded DDS read");
                                          std::fill_n(bytes, count, static_cast<std::uint8_t>('a'));
                                          ++reads;
                                          total += count;
                                          return true;
                                      });
    unsigned before = 0;
    while (hash.Resume())
    {
        Require(reads - before <= 1, "one hash step consumed multiple DDS chunks");
        Require(!digest, "an incomplete DDS published a usable digest");
        before = reads;
    }
    Require(reads == 16 && total == 1000000 &&
                digest ==
                    ws::ReadTextureDigest("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"),
            "cooperative hashing changed the complete-file SHA-256 digest");
    reads = 0;
    digest.reset();
    {
        auto canceled = ws::HashIncrementally(digest, 1000000,
                                              [&](std::uint8_t* bytes, std::uint32_t count)
                                              {
                                                  ++reads;
                                                  std::fill_n(bytes, count, 0);
                                                  return true;
                                              });
        Require(canceled.Resume() && canceled.Resume() && reads == 1 && !digest,
                "cancellation fixture did not stop after a partial DDS read");
    }
    Require(reads == 1 && !digest, "cancellation read or published the rest of the DDS");
    auto failed = ws::HashIncrementally(digest, 1000000, [](std::uint8_t*, std::uint32_t) { return false; });
    while (failed.Resume())
    {
    }
    Require(!digest, "a failed resource read published a partial digest");
}
} // namespace

// Run capture scheduling checks without a game process or GPU.
int main(int argc, char** argv)
{
    const auto root = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::current_path();
    return test::Run({{"shared immutable aperture masks", CheckSharedApertureProfiles},
                      {"bounded optional texture reads", CheckIncrementalMapRead},
                      {"dense scene sort scheduling", CheckDenseCaptureSort},
                      {"bounded cancellation of retained scene inputs", CheckDeferredCancellation},
                      {"bounded complete DDS hashing and cancellation", CheckIncrementalHash},
                      {"one capture slice per game frame", CheckFrameBudgetGate},
                      {"bounded nested capture and complete publication", CheckSlicesAndPublication},
                      {"nested capture failures", CheckFailures},
                      {"incremental sort ownership and cancellation", CheckSortOwnership},
                      {"asynchronous latest diagnostic output", [&] { CheckDiagnosticWrites(root); }}});
}
