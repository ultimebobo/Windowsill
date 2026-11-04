#pragma once
#include "environment/Environment.h"
#include <vector>

namespace ws
{
// Numeric copies only: never keep controllers or their scene targets alive.
struct EffectCurve
{
    unsigned variable{}, cycle{};
    float begin{}, end{}, phase{}, frequency{1};
    std::vector<float> samples;
    float Value(double elapsed) const
    {
        if (samples.size() < 2 || end <= begin)
        {
            return samples.empty() ? 0 : samples.front();
        }
        const double duration = end - begin;
        double time = phase + elapsed * frequency - begin;
        if (cycle == 2)
        {
            time = std::clamp(time, 0.0, duration);
        }
        else
        {
            const double period = cycle == 1 ? duration * 2 : duration;
            time = std::fmod(std::fmod(time, period) + period, period);
            if (time > duration)
            {
                time = period - time;
            }
        }
        const double index = std::clamp(time / duration, 0.0, 1.0) * (samples.size() - 1);
        const auto first = std::min(static_cast<size_t>(index), samples.size() - 2);
        return std::lerp(samples[first], samples[first + 1], static_cast<float>(index - first));
    }
};
inline void ApplyEffectCurves(const std::vector<EffectCurve>& curves, double elapsed, RenderParams& params)
{
    for (const auto& curve : curves)
    {
        const float value = curve.Value(elapsed);
        if (!std::isfinite(value))
        {
            continue;
        }
        switch (curve.variable)
        {
        case 0:
            params.effect.w = std::clamp(value, 0.f, 100.f);
            break;
        case 5:
            params.surface.z = std::clamp(value, 0.f, 1.f);
            break;
        case 6:
            params.uvTransform.z = value;
            break;
        case 7:
            params.uvTransform.x = value;
            break;
        case 8:
            params.uvTransform.w = value;
            break;
        case 9:
            params.uvTransform.y = value;
            break;
        }
    }
}
} // namespace ws
