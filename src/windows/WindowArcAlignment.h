// Align the openings on two curved facades with a shared rotation and ordered gaps.
#pragma once
#include "windows/WindowCircles.h"
#include <numbers>

namespace ws
{
struct WindowArcMatch
{
    std::vector<int> counterparts;
    float rotation{}, cost{INFINITY};
    size_t paired{};
};

inline constexpr float WindowTurn = 2 * std::numbers::pi_v<float>;

// Measure an opening's azimuth about its fitted facade center.
inline float WindowAzimuth(Vec3 point, Vec3 center)
{
    const auto delta = point - center;
    return std::atan2(delta.y, delta.x);
}

// Measure the unsigned arc swept from a chosen cut.
inline float WindowArcCoordinate(float angle, float cut)
{
    float distance = std::fmod(angle - cut, WindowTurn);
    return distance < 0 ? distance + WindowTurn : distance;
}

// Align one proposed rotation, keeping the source and target in angular order.
inline WindowArcMatch AlignWindowArcAt(const WindowCircle& source, const WindowCircle& target,
                                      std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                                      std::span<const float> sourceAngles, std::span<const float> targetAngles,
                                      float cut, float rotation, float tolerance)
{
    const size_t n = source.openings.size(), m = target.openings.size(), columns = m + 1;
    std::vector<std::pair<float, size_t>> a, b;
    for (size_t i = 0; i < n; ++i)
    {
        a.emplace_back(WindowArcCoordinate(sourceAngles[i], cut), i);
    }
    for (size_t j = 0; j < m; ++j)
    {
        b.emplace_back(WindowArcCoordinate(targetAngles[j], cut + rotation), j);
    }
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    constexpr float missing = 1.f, extra = .08f;
    std::vector<float> costs((n + 1) * columns);
    std::vector<unsigned char> steps(costs.size());
    for (size_t i = 1; i <= n; ++i)
    {
        costs[i * columns] = i * missing;
        steps[i * columns] = 1;
    }
    for (size_t j = 1; j <= m; ++j)
    {
        costs[j] = j * extra;
        steps[j] = 2;
    }
    for (size_t i = 1; i <= n; ++i)
    {
        for (size_t j = 1; j <= m; ++j)
        {
            const size_t index = i * columns + j;
            const float error = std::abs(a[i - 1].first - b[j - 1].first) / tolerance;
            const auto& x = inside[source.openings[a[i - 1].second]];
            const auto& y = outside[target.openings[b[j - 1].second]];
            const float shape = std::min(2.f, std::abs(std::log(x.width * y.height / (x.height * y.width))));
            const float skipSource = costs[index - columns] + missing;
            const float skipTarget = costs[index - 1] + extra;
            const float pair = error <= 1 ? costs[index - columns - 1] + error * error + .12f * shape : INFINITY;
            costs[index] = std::min({pair, skipSource, skipTarget});
            steps[index] = pair == costs[index] ? 0 : skipSource <= skipTarget ? 1 : 2;
        }
    }
    WindowArcMatch result;
    result.counterparts.assign(n, -1);
    result.rotation = rotation;
    result.cost = (costs.back() - m * extra) / n + .32f * std::abs(rotation);
    size_t i = n, j = m;
    while (i || j)
    {
        switch (steps[i * columns + j])
        {
        case 1:
            --i;
            break;
        case 2:
            --j;
            break;
        default:
            result.counterparts[a[--i].second] = static_cast<int>(b[--j].second);
            ++result.paired;
            break;
        }
    }
    return result;
}

// Try plausible shared rotations and allow gaps without reusing an opening.
inline WindowArcMatch AlignWindowArc(const WindowCircle& source, const WindowCircle& target,
                                    std::span<const WindowSurface> inside, std::span<const WindowSurface> outside)
{
    std::vector<float> a, b;
    for (const auto i : source.openings)
    {
        a.push_back(WindowAzimuth(inside[i].center, source.center));
    }
    for (const auto j : target.openings)
    {
        b.push_back(WindowAzimuth(outside[j].center, target.center));
    }
    if (a.empty() || b.empty())
    {
        return {};
    }
    auto ordered = a;
    std::sort(ordered.begin(), ordered.end());
    float largest = 0, cut = 0;
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const float next = i + 1 == ordered.size() ? ordered.front() + WindowTurn : ordered[i + 1];
        const float gap = next - ordered[i];
        if (gap > largest + 1e-5f)
        {
            largest = gap;
            cut = ordered[i] + .5f * gap;
        }
    }
    ordered = b;
    std::sort(ordered.begin(), ordered.end());
    std::vector<float> gaps;
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const float next = i + 1 == ordered.size() ? ordered.front() + WindowTurn : ordered[i + 1];
        gaps.push_back(next - ordered[i]);
    }
    std::sort(gaps.begin(), gaps.end());
    const float tolerance = std::clamp(.72f * gaps[gaps.size() / 2], .07f, .24f);
    // Quantization limits work on large meshes without favoring discovery order.
    constexpr float increment = .008726646f;
    constexpr int limit = 40;
    std::array<bool, 2 * limit + 1> phases{};
    phases[limit] = true;
    for (const float x : a)
    {
        for (const float y : b)
        {
            const int shift = static_cast<int>(std::round(std::remainder(y - x, WindowTurn) / increment));
            if (std::abs(shift) <= limit)
            {
                phases[shift + limit] = true;
            }
        }
    }
    WindowArcMatch best;
    for (int shift = -limit; shift <= limit; ++shift)
    {
        if (phases[shift + limit])
        {
            auto match = AlignWindowArcAt(source, target, inside, outside, a, b, cut, shift * increment, tolerance);
            if (match.cost < best.cost - 1e-6f)
            {
                best = std::move(match);
            }
        }
    }
    return best;
}
} // namespace ws
