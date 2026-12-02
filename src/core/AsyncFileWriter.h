// Write diagnostic snapshots off the render thread with one active and one pending output.
#pragma once
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace ws
{
class AsyncFileWriter
{
  public:
    // Start a worker that owns only file paths and text, never engine or graphics resources.
    AsyncFileWriter() : worker([this] { Run(); }) {}
    // Drain the latest pending output and join outside production DLL teardown.
    ~AsyncFileWriter()
    {
        {
            std::scoped_lock lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        worker.join();
    }
    // Replace queued stale output without blocking a producer on disk I/O.
    std::future<bool> Submit(std::filesystem::path path, std::string content)
    {
        Job job{std::move(path), std::move(content), {}};
        auto result = job.completed.get_future();
        {
            std::scoped_lock lock(mutex);
            if (pending)
            {
                pending->completed.set_value(false);
            }
            pending = std::move(job);
        }
        ready.notify_one();
        return result;
    }

  private:
    struct Job
    {
        std::filesystem::path path;
        std::string content;
        std::promise<bool> completed;
    };
    // Publish completion after the entire file is written, then accept the newest queued snapshot.
    void Run()
    {
        for (;;)
        {
            std::optional<Job> job;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] { return stopping || pending.has_value(); });
                if (!pending)
                {
                    return;
                }
                job = std::move(pending);
                pending.reset();
            }
            bool success = false;
            try
            {
                std::ofstream file(job->path, std::ios::binary | std::ios::trunc);
                file.write(job->content.data(), static_cast<std::streamsize>(job->content.size()));
                file.flush();
                success = static_cast<bool>(file);
            }
            catch (...)
            {
                // A failed diagnostic write must never stop capture or rendering.
            }
            job->completed.set_value(success);
        }
    }
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<Job> pending;
    bool stopping{};
    std::thread worker;
};
} // namespace ws
