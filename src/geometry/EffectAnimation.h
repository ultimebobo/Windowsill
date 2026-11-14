// Replay sampled shader-property controllers on retained materials.
#pragma once
#include "environment/Environment.h"
#include "geometry/AnimationTiming.h"
#include <vector>

namespace ws
{
// Numeric copies only: never keep controllers or their scene targets alive.
struct EffectCurve
{
    unsigned variable{}, cycle{};
    float begin{}, end{}, phase{}, frequency{1};
    std::vector<float> samples;
    // Interpolate the material parameter at the current animation time.
    float Value(double elapsed) const
    {
        if (samples.size() < 2 || end <= begin)
        {
            return samples.empty() ? 0 : samples.front();
        }
        const auto [first, fraction] = AnimationSamples(cycle, begin, end, phase, frequency, elapsed, samples.size());
        return std::lerp(samples[first], samples[first + 1], fraction);
    }
};
// Apply each captured channel to the renderer's material constants.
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
