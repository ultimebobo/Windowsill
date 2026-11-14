// Sample retained animation on the same loop, reverse, or clamp timeline.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ws
{
struct AnimationInterval
{
    std::size_t first{};
    float fraction{};
};

// Locate the two samples that surround the current position on the track.
inline AnimationInterval AnimationSamples(unsigned cycle, float begin, float end, float phase,
                                          float frequency, double elapsed, std::size_t count)
{
    const double duration = end - begin;
    double time = phase + elapsed * frequency - begin;
    if (cycle == 2)
    {
        time = std::clamp(time, 0.0, duration);
    }
    else
    {
        const double period = cycle == 1 ? duration * 2 : duration;
        time = std::fmod(time, period);
        if (time < 0)
        {
            time += period;
        }
        if (time > duration)
        {
            time = period - time;
        }
    }
    if (!std::isfinite(time))
    {
        time = 0;
    }
    const double index = std::clamp(time / duration, 0.0, 1.0) * (count - 1);
    const auto first = std::min(static_cast<std::size_t>(index), count - 2);
    return {first, static_cast<float>(index - first)};
}
} // namespace ws
