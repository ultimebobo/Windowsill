// Run CPU work away from the render thread, keeping only the latest queued request.
#pragma once
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

namespace ws
{
class LatestTaskWorker
{
  public:
    // Start the thread that executes submitted tasks.
    LatestTaskWorker() : worker([this] { Run(); }) {}

    // Discard any queued work and let the current task finish before destruction.
    ~LatestTaskWorker()
    {
        {
            std::scoped_lock lock(mutex);
            stopping = true;
            pending = {};
        }
        ready.notify_one();
        worker.join();
    }

    // Return a future whose destruction never waits for the task.
    template <class Work> auto Submit(Work work) -> std::future<std::invoke_result_t<Work>>
    {
        std::packaged_task<std::invoke_result_t<Work>()> task(std::move(work));
        auto result = task.get_future();
        std::packaged_task<void()> request([task = std::move(task)]() mutable { task(); });
        {
            std::scoped_lock lock(mutex);
            pending = std::move(request);
        }
        ready.notify_one();
        return result;
    }

  private:
    // Execute each task outside the lock so polling and submitting work never wait for the solver.
    void Run()
    {
        for (;;)
        {
            std::packaged_task<void()> request;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] { return stopping || pending.valid(); });
                if (stopping)
                {
                    return;
                }
                request = std::move(pending);
            }
            request();
        }
    }

    std::mutex mutex;
    std::condition_variable ready;
    std::packaged_task<void()> pending;
    bool stopping{};
    std::thread worker;
};
} // namespace ws
