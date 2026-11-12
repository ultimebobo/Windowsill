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
    float angularScale{1}, cut{};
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

// Compress or spread a partial arc around the center of its measured span.
inline float FitWindowArcAngle(float angle, float cut, float angularScale)
{
    constexpr float middle = WindowTurn * .5f;
    return cut + middle + angularScale * (WindowArcCoordinate(angle, cut) - middle);
}

// Align one proposed rotation and scale, keeping both sets of bays in angular order.
inline WindowArcMatch AlignWindowArcAt(const WindowCircle& source, const WindowCircle& target,
                                       std::span<const WindowSurface> inside,
                                       std::span<const WindowSurface> outside,
                                       std::span<const float> sourceAngles,
                                       std::span<const float> targetAngles, float cut, float rotation,
                                       float tolerance, float angularScale)
{
    const size_t n = source.openings.size(), m = target.openings.size(), columns = m + 1;
    std::vector<std::pair<float, size_t>> a, b;
    for (size_t i = 0; i < n; ++i)
    {
        a.emplace_back(FitWindowArcAngle(sourceAngles[i], cut, angularScale) - cut, i);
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
            const float pair =
                error <= 1 ? costs[index - columns - 1] + error * error + .35f * shape : INFINITY;
            costs[index] = std::min({pair, skipSource, skipTarget});
            steps[index] = pair == costs[index] ? 0 : skipSource <= skipTarget ? 1 : 2;
        }
    }
    WindowArcMatch result;
    result.counterparts.assign(n, -1);
    result.rotation = rotation;
    result.angularScale = angularScale;
    result.cut = cut;
    result.cost =
        (costs.back() - m * extra) / n + .32f * std::abs(rotation) + .25f * std::abs(std::log(angularScale));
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
                                     std::span<const WindowSurface> inside,
                                     std::span<const WindowSurface> outside)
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
    const bool partial = largest > WindowTurn / 3;
    const float sourceSpacing = (WindowTurn - largest) / std::max(size_t{1}, a.size() - 1);
    const float tolerance =
        std::clamp(std::max(.72f * gaps[gaps.size() / 2], partial ? .27f * sourceSpacing : 0.f), .07f, .24f);
    // Quantization limits work on large meshes without favoring discovery order.
    constexpr float increment = .008726646f;
    constexpr int limit = 40;
    const int range = partial ? 5 : 0;
    WindowArcMatch best;
    for (int step = -range; step <= range; ++step)
    {
        const float angularScale = 1 + .05f * step;
        std::array<bool, 2 * limit + 1> phases{};
        phases[limit] = true;
        for (const float x : a)
        {
            const float expected = FitWindowArcAngle(x, cut, angularScale);
            for (const float y : b)
            {
                const int shift =
                    static_cast<int>(std::round(std::remainder(y - expected, WindowTurn) / increment));
                if (std::abs(shift) <= limit)
                {
                    phases[shift + limit] = true;
                }
            }
        }
        for (int shift = -limit; shift <= limit; ++shift)
        {
            if (phases[shift + limit])
            {
                auto match = AlignWindowArcAt(source, target, inside, outside, a, b, cut, shift * increment,
                                              tolerance, angularScale);
                if (match.cost < best.cost - 1e-6f)
                {
                    best = std::move(match);
                }
            }
        }
    }
    return best;
}

// Prefer the main aperture size on a glazed arc over narrow neighboring bays and reveals.
inline WindowArcMatch AlignPrincipalWindowArc(const WindowCircle& source, const WindowCircle& target,
                                              std::span<const WindowSurface> inside,
                                              std::span<const WindowSurface> outside)
{
    std::vector<float> widths, heights;
    for (const auto index : target.openings)
    {
        widths.push_back(outside[index].width);
        heights.push_back(outside[index].height);
    }
    std::sort(widths.begin(), widths.end());
    std::sort(heights.begin(), heights.end());
    auto principal = target;
    std::erase_if(principal.openings,
                  [&](size_t i)
                  {
                      return outside[i].width < .8f * widths[widths.size() / 2] ||
                             outside[i].height < .9f * heights[heights.size() / 2];
                  });
    if (principal.openings.size() >= 3 && principal.openings.size() < target.openings.size())
    {
        auto match = AlignWindowArc(source, principal, inside, outside);
        if (match.paired >= 3 && match.paired * 2 >= source.openings.size())
        {
            for (auto& index : match.counterparts)
            {
                if (index >= 0)
                {
                    const auto original =
                        std::find(target.openings.begin(), target.openings.end(), principal.openings[index]);
                    index = static_cast<int>(original - target.openings.begin());
                }
            }
            return match;
        }
    }
    return AlignWindowArc(source, target, inside, outside);
}
} // namespace ws
