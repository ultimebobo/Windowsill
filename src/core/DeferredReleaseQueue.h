// Transfer capture collections out of cancelled coroutines and release their entries in bounded slices.
#pragma once
#include <chrono>
#include <cstddef>
#include <memory>
#include <utility>

namespace ws
{
template <class Collection> class DeferredContainer;

class DeferredReleaseQueue
{
  private:
    struct Work
    {
        std::unique_ptr<Work> next;
        // Destroy one collection after its entries have been released.
        virtual ~Work() = default;
        // Release one entry and report whether the collection is now empty.
        virtual bool ReleaseOne() = 0;
    };

    template <class Collection> struct CollectionWork final : Work
    {
        Collection values;
        // Release one owner or associative entry without walking the rest of the collection.
        bool ReleaseOne() override
        {
            if (!values.empty())
            {
                if constexpr (requires { values.pop_back(); })
                {
                    values.pop_back();
                }
                else
                {
                    values.erase(values.begin());
                }
            }
            return values.empty();
        }
    };

    // Link preallocated cleanup work without allocating or destroying any retained entries.
    void Enqueue(std::unique_ptr<Work> work) noexcept
    {
        auto* appended = work.get();
        if (tail)
        {
            tail->next = std::move(work);
        }
        else
        {
            head = std::move(work);
        }
        tail = appended;
    }

    template <class Collection> friend class DeferredContainer;

  public:
    // Start with no pending resource ownership.
    DeferredReleaseQueue() = default;
    DeferredReleaseQueue(const DeferredReleaseQueue&) = delete;
    DeferredReleaseQueue& operator=(const DeferredReleaseQueue&) = delete;
    // Drain iteratively in fixtures; production keeps the scene alive until process exit.
    ~DeferredReleaseQueue()
    {
        while (ReleaseOne())
        {
        }
    }

    // Transfer an output collection without releasing its entries on the cancellation path.
    template <class Collection> void Retire(Collection& values)
    {
        if (!values.empty())
        {
            auto work = std::make_unique<CollectionWork<Collection>>();
            work->values.swap(values);
            Enqueue(std::move(work));
        }
    }

    // Release at most one collection entry on the calling thread.
    bool ReleaseOne()
    {
        if (!head)
        {
            return false;
        }
        if (head->ReleaseOne())
        {
            auto finished = std::move(head);
            head = std::move(finished->next);
            if (!head)
            {
                tail = nullptr;
            }
        }
        return true;
    }

    // Share an absolute deadline with snapshot retirement and stop between individual releases.
    template <class Clock>
    void ReleaseUntil(Clock now, std::chrono::steady_clock::time_point deadline,
                      std::size_t maximumSteps = 65536)
    {
        for (std::size_t step = 0; step < maximumSteps && head && now() < deadline; ++step)
        {
            ReleaseOne();
        }
    }

    // Report whether cleanup remains without inspecting any retained engine objects.
    bool Empty() const noexcept
    {
        return !head;
    }

  private:
    std::unique_ptr<Work> head;
    Work* tail{};
};

template <class Collection> class DeferredContainer
{
  public:
    // Allocate the cleanup node before capture begins so coroutine destruction only transfers ownership.
    explicit DeferredContainer(DeferredReleaseQueue* retirement = nullptr)
        : retirement(retirement), work(std::make_unique<DeferredReleaseQueue::CollectionWork<Collection>>())
    {
    }
    DeferredContainer(const DeferredContainer&) = delete;
    DeferredContainer& operator=(const DeferredContainer&) = delete;
    // Queue remaining entries on cancellation or completion without resuming suspended scene reads.
    ~DeferredContainer()
    {
        if (retirement && !work->values.empty())
        {
            retirement->Enqueue(std::move(work));
        }
    }
    // Expose the collection only while its capture scope is alive.
    Collection& Get() noexcept
    {
        return work->values;
    }
    // Invalidate a persistent cache immediately while retiring its former entries gradually.
    void Clear()
    {
        auto replacement = std::make_unique<DeferredReleaseQueue::CollectionWork<Collection>>();
        if (retirement && !work->values.empty())
        {
            retirement->Enqueue(std::move(work));
        }
        work = std::move(replacement);
    }

  private:
    DeferredReleaseQueue* retirement;
    std::unique_ptr<DeferredReleaseQueue::CollectionWork<Collection>> work;
};
} // namespace ws
