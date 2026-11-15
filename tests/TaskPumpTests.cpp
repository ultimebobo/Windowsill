// Exercise game-thread scheduling and when capture can resume after a load.
#include "TestSupport.h"
#include "core/GameTaskPump.h"
#include "scene/SceneTransition.h"
#include <condition_variable>
#include <mutex>
#include <vector>

namespace
{
using test::Require;
class GameThreadQueue final
{
  public:
    using Task = ws::GameTaskPump::Task;
    // Add a task without running engine code on the scheduler worker.
    void Post(Task task)
    {
        std::scoped_lock lock(mutex);
        queue.push_back(std::move(task));
        ready.notify_one();
    }
    // Wait for the next scheduled update to run on the simulated game thread.
    Task Take()
    {
        std::unique_lock lock(mutex);
        Require(ready.wait_for(lock, std::chrono::seconds(2), [&] { return !queue.empty(); }),
                "No game update without a Present callback");
        auto task = std::move(queue.front());
        queue.erase(queue.begin());
        return task;
    }
    // Check whether more game updates were queued.
    bool Empty()
    {
        std::scoped_lock lock(mutex);
        return queue.empty();
    }

  private:
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<Task> queue;
};
// Verify that the game task pump is independent and has at most one outstanding task.
void CheckIndependentScheduling()
{
    GameThreadQueue queue;
    const auto gameThread = std::this_thread::get_id();
    unsigned updates = 0;
    const auto post = [&](GameThreadQueue::Task task) { queue.Post(std::move(task)); };
    const auto update = [&]
    {
        Require(std::this_thread::get_id() == gameThread, "Scene ran off the game thread");
        ++updates;
    };
    ws::GameTaskPump pump;
    Require(pump.Start(post, update) && !pump.Start(post, update), "Scheduler start was not idempotent");
    auto first = queue.Take();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    Require(queue.Empty(), "Loading screen accumulated pending game tasks");
    first();
    queue.Take()();
    Require(updates == 2, "Game updates did not resume after pending task completion");
}

// Re-open the same interior after a load only when Skyrim has settled on its attached cell.
void CheckDoorTransition()
{
    ws::SceneTransition transition;
    using State = ws::SceneTransition::State;
    constexpr std::uint32_t interior = 1, exterior = 2;
    const auto sample = [&](std::uint32_t cell, bool loading, bool attached, bool matchesWorld)
    { return transition.Observe(cell, ws::CellAvailable(loading, attached, matchesWorld)); };

    Require(sample(interior, false, true, true) == State::Waiting &&
                sample(interior, false, true, true) == State::Arrived &&
                sample(interior, false, true, true) == State::Stable,
            "initial capture started before the attached cell stabilized");
    Require(sample(interior, true, true, true) == State::Waiting,
            "the old attached cell remained available once engine loading began");
    Require(sample(exterior, false, false, true) == State::Waiting &&
                sample(exterior, false, true, false) == State::Waiting &&
                sample(exterior, false, true, true) == State::Waiting,
            "outdoor capture started while the destination was still changing");
    Require(sample(exterior, true, true, true) == State::Waiting &&
                sample(interior, false, true, true) == State::Waiting &&
                sample(interior, false, true, true) == State::Arrived,
            "returning to the same cell reused the old interior visit");
}
} // namespace
// Run the scheduler and cell transition checks.
int main()
{
    return test::Run({{"independent bounded game-thread scheduling", CheckIndependentScheduling},
                      {"capture waits through an exit and re-entry", CheckDoorTransition}});
}
