// Run nested capture operations cooperatively on the calling thread, with bounded update slices.
#pragma once
#include <algorithm>
#include <chrono>
#include <coroutine>
#include <exception>
#include <utility>
#include <vector>

namespace ws
{
class IncrementalTask
{
  public:
    struct promise_type;
    using Handle = std::coroutine_handle<promise_type>;
    using Pause = std::suspend_always;

    struct promise_type
    {
        promise_type* root{this};
        Handle active, parent;
        std::exception_ptr failure;

        // Start suspended so constructing a task never walks engine objects.
        IncrementalTask get_return_object()
        {
            active = Handle::from_promise(*this);
            return IncrementalTask(active);
        }
        // Defer all work until the scene scheduler supplies a slice.
        Pause initial_suspend() noexcept
        {
            return {};
        }
        struct Completion
        {
            // Always return control through the parent or the outer scheduler.
            bool await_ready() const noexcept
            {
                return false;
            }
            // Return the completed child's caller to the scheduler without recursive resume calls.
            void await_suspend(Handle task) const noexcept
            {
                auto& promise = task.promise();
                promise.root->active = promise.parent;
            }
            // Completion carries no value.
            void await_resume() const noexcept {}
        };
        // Preserve the coroutine frame until its owner releases it.
        Completion final_suspend() noexcept
        {
            return {};
        }
        // A completed capture operation has no return value.
        void return_void() noexcept {}
        // Deliver failures to the game-thread caller instead of terminating it.
        void unhandled_exception() noexcept
        {
            failure = std::current_exception();
        }
    };

    // Represent an idle capture operation.
    IncrementalTask() = default;
    // Own the suspended operation returned by its promise.
    explicit IncrementalTask(Handle task) : task(task) {}
    // Transfer a task without moving any suspended engine references.
    IncrementalTask(IncrementalTask&& other) noexcept : task(std::exchange(other.task, {})) {}
    // Cancel previous work before taking ownership of another operation.
    IncrementalTask& operator=(IncrementalTask&& other) noexcept
    {
        if (this != &other)
        {
            if (task)
            {
                task.destroy();
            }
            task = std::exchange(other.task, {});
        }
        return *this;
    }
    // Destroy nested suspended operations on the owning thread.
    ~IncrementalTask()
    {
        if (task)
        {
            task.destroy();
        }
    }
    IncrementalTask(const IncrementalTask&) = delete;
    IncrementalTask& operator=(const IncrementalTask&) = delete;

    // Report whether this operation still owns unfinished work.
    explicit operator bool() const
    {
        return task && !task.done();
    }
    // Resume exactly one cooperative step and propagate any capture failure.
    bool Resume()
    {
        // Dispatch nested calls iteratively; a deliberate pause leaves the active handle unchanged.
        while (*this)
        {
            const auto active = task.promise().active;
            active.resume();
            if (task.promise().active == active)
            {
                break;
            }
        }
        if (task && task.done() && task.promise().failure)
        {
            std::rethrow_exception(task.promise().failure);
        }
        return static_cast<bool>(*this);
    }
    // Stop between work units when the CPU slice or defensive step limit is exhausted.
    template <class Clock>
    void RunSlice(Clock now, std::chrono::steady_clock::duration budget, unsigned maxSteps = 65536)
    {
        const auto deadline = now() + budget;
        for (unsigned step = 0; step < maxSteps && *this; ++step)
        {
            Resume();
            if (now() >= deadline)
            {
                break;
            }
        }
    }

    struct Awaiter
    {
        Handle child;
        // Take sole ownership of the child frame until its caller resumes.
        explicit Awaiter(Handle child) : child(child) {}
        // Transfer awaiter ownership without duplicating a coroutine handle.
        Awaiter(Awaiter&& other) noexcept : child(std::exchange(other.child, {})) {}
        Awaiter(const Awaiter&) = delete;
        Awaiter& operator=(const Awaiter&) = delete;
        // Release nested coroutine locals when the caller resumes or is cancelled.
        ~Awaiter()
        {
            if (child)
            {
                child.destroy();
            }
        }
        // Empty tasks have no work to schedule.
        bool await_ready() const noexcept
        {
            return !child || child.done();
        }
        // Select the child for iterative dispatch while retaining its current leaf across slices.
        void await_suspend(Handle parent) const noexcept
        {
            child.promise().parent = parent;
            child.promise().root = parent.promise().root;
            child.promise().root->active = child;
        }
        // Propagate nested failures into the parent's normal exception handling.
        void await_resume() const
        {
            if (child && child.promise().failure)
            {
                std::rethrow_exception(child.promise().failure);
            }
        }
    };
    // Transfer ownership of a child operation to its suspended caller.
    Awaiter operator co_await() && noexcept
    {
        return Awaiter(std::exchange(task, {}));
    }

  private:
    Handle task;
};

// Batch inexpensive index comparisons but yield before each move of an owning value.
template <class Value, class Compare>
IncrementalTask SortIncrementally(std::vector<Value>& values, Compare before)
{
    std::vector<std::size_t> order, merged;
    constexpr std::size_t indicesPerStep = 16;
    order.reserve(values.size());
    merged.reserve(values.size());
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        if (index % indicesPerStep == 0)
        {
            co_await IncrementalTask::Pause{};
        }
        order.push_back(index);
    }
    for (std::size_t width = 1; width < order.size(); width *= 2)
    {
        for (std::size_t begin = 0; begin < order.size(); begin += width * 2)
        {
            const auto middle = std::min(begin + width, order.size());
            const auto end = std::min(begin + width * 2, order.size());
            auto left = begin, right = middle;
            while (left < middle || right < end)
            {
                if (merged.size() % indicesPerStep == 0)
                {
                    co_await IncrementalTask::Pause{};
                }
                const bool takeLeft =
                    right == end || (left < middle && !before(values[order[right]], values[order[left]]));
                merged.push_back(order[takeLeft ? left++ : right++]);
            }
        }
        order.swap(merged);
        merged.clear();
    }
    // All owning values stay in the caller's vector, including when a task is cancelled mid-sort.
    merged.resize(order.size());
    for (std::size_t position = 0; position < order.size(); ++position)
    {
        if (position % indicesPerStep == 0)
        {
            co_await IncrementalTask::Pause{};
        }
        merged[order[position]] = position;
    }
    for (std::size_t position = 0; position < merged.size(); ++position)
    {
        while (merged[position] != position)
        {
            co_await IncrementalTask::Pause{};
            const auto target = merged[position];
            std::swap(values[position], values[target]);
            std::swap(merged[position], merged[target]);
        }
    }
}
} // namespace ws
