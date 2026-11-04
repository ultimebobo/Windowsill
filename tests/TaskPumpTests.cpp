#include "TestSupport.h"
#include "core/GameTaskPump.h"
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
    void Post(Task task)
    {
        std::scoped_lock lock(mutex);
        queue.push_back(std::move(task));
        ready.notify_one();
    }
    Task Take()
    {
        std::unique_lock lock(mutex);
        Require(ready.wait_for(lock, std::chrono::seconds(2), [&] { return !queue.empty(); }),
                "No game update without a Present callback");
        auto task = std::move(queue.front());
        queue.erase(queue.begin());
        return task;
    }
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
} // namespace
int main()
{
    return test::Run({{"independent bounded game-thread scheduling", CheckIndependentScheduling}});
}
