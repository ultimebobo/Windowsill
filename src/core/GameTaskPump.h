// Post bounded game-thread capture steps without accumulating work during loads.
#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>

namespace ws
{
// Only post from this worker. All engine/scene access stays in the game task.
// At most one task is outstanding, including during long loading screens.
class GameTaskPump
{
  public:
    using Task = std::function<void()>;
    using Post = std::function<void(Task)>;
    bool Start(Post post, Task update)
    {
        if (worker.joinable())
        {
            return false;
        }
        auto pending = std::make_shared<std::atomic_bool>(false);
        worker = std::jthread(
            [post = std::move(post), update = std::move(update), pending](std::stop_token stop)
            {
                while (!stop.stop_requested())
                {
                    if (!pending->exchange(true))
                    {
                        post(
                            [pending, update]
                            {
                                // Release the pending flag even if a caller's update throws.
                                struct Complete
                                {
                                    std::atomic_bool& value;
                                    ~Complete()
                                    {
                                        value = false;
                                    }
                                } complete{*pending};
                                update();
                            });
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            });
        return true;
    }

  private:
    std::jthread worker;
};
} // namespace ws
