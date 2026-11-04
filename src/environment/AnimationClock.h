#pragma once
#include "environment/Environment.h"
#include <chrono>

namespace ws
{
class AnimationClock final
{
  public:
    using TimePoint = std::chrono::steady_clock::time_point;
    explicit AnimationClock(TimePoint start) : last(start) {}
    double Advance(TimePoint now, bool paused, bool frozen, float multiplier)
    {
        if (!paused && !frozen)
        {
            seconds += std::chrono::duration<double>(now - last).count() * SafeFloat(multiplier, 1, 0, 100);
        }
        last = now;
        return seconds;
    }

  private:
    TimePoint last;
    double seconds{};
};
} // namespace ws
