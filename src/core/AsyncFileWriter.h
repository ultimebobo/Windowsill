// Write diagnostic snapshots off the render thread with one active and one pending output.
#pragma once
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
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
    // Start a worker that owns file paths and plain diagnostic data.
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
        return Submit(std::move(path), [content = std::move(content)]() mutable { return std::move(content); });
    }

    // Defer formatting as well as writing. The formatter must own all its inputs.
    std::future<bool> Submit(std::filesystem::path path, std::function<std::string()> format,
                             bool skipIdentical = false)
    {
        Job job{std::move(path), std::move(format), skipIdentical, {}};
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
        std::function<std::string()> format;
        bool skipIdentical;
        std::promise<bool> completed;
    };
    // Publish completion after the entire file is written, then accept the newest queued snapshot.
    void Run()
    {
        std::optional<std::pair<std::filesystem::path, std::size_t>> lastWrite;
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
                const auto content = job->format();
                const auto digest = job->skipIdentical ? std::hash<std::string>{}(content) : 0;
                if (job->skipIdentical && lastWrite && lastWrite->first == job->path &&
                    lastWrite->second == digest)
                {
                    success = true;
                }
                else
                {
                    lastWrite.reset();
                    std::ofstream file(job->path, std::ios::binary | std::ios::trunc);
                    file.write(content.data(), static_cast<std::streamsize>(content.size()));
                    file.flush();
                    success = static_cast<bool>(file);
                    if (success && job->skipIdentical)
                    {
                        lastWrite.emplace(std::move(job->path), digest);
                    }
                }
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
