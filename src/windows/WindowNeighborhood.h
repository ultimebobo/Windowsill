// Fit shared exterior placements for nearby windows that may be visible together.
#pragma once
#include "windows/WindowAlignment.h"
#include <limits>
#include <tuple>

namespace ws
{
struct WindowView
{
    Vec3 center{}, normal{};
    float scale{1};
    int target{-1};
    bool valid{};
};

struct WindowNeighbor
{
    size_t first{}, second{};
    float weight{1};
};

// Narrow return faces carry less independent evidence than the main glazing.
inline bool WindowIsNarrow(const WindowSurface& surface)
{
    return surface.width < .18f * surface.height;
}

// Compare width and height independently of the overall aperture scale.
inline float WindowShapeDifference(const WindowSurface& a, const WindowSurface& b)
{
    return std::abs(std::log(a.width * b.height / (a.height * b.width)));
}

// Recognize the two rendered faces of one thin window, including recess depth.
inline bool WindowOppositeFaces(const WindowSurface& a, const WindowSurface& b)
{
    const auto delta = b.center - a.center;
    const Vec3 tangent{-a.normal.y, a.normal.x, 0};
    const float depth = WindowDot(delta, a.normal);
    return WindowDot(a.normal, b.normal) < -.995f && std::min(a.width, b.width) >= .75f * std::max(a.width, b.width) &&
           std::min(a.height, b.height) >= .8f * std::max(a.height, b.height) &&
           std::abs(delta.z) <= .12f * std::min(a.height, b.height) &&
           std::abs(WindowDot(delta, tangent)) <= .15f * std::min(a.width, b.width) &&
           depth >= -2 && depth <= std::min(40.f, .8f * std::min(a.width, b.width));
}

// Infer potential shared sightlines from local spacing and the room-facing half spaces.
inline std::vector<WindowNeighbor> WindowNeighbors(std::span<const WindowSurface> inside)
{
    std::vector<WindowNeighbor> neighbors;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        const auto& a = inside[i];
        for (size_t j = 0; j < i; ++j)
        {
            const auto& b = inside[j];
            const auto delta = b.center - a.center;
            const float height = std::max(a.height, b.height);
            const float horizontal = std::hypot(delta.x, delta.y);
            const float rise = std::clamp(2.5f * height, 120.f, 510.f);
            const float recess = std::clamp(.3f * height, 22.f, 85.f);
            const bool sameRoomSide = WindowDot(delta, a.normal) <= recess &&
                                      WindowDot(delta, b.normal) >= -recess;
            const float facing = WindowDot(a.normal, b.normal);
            const float reach = std::clamp((sameRoomSide && std::abs(facing) < .35f ? 3.25f : 2.5f) * height,
                                           310.f, 470.f);
            // Windows around a close corner can share an indoor viewpoint
            // even when a reveal puts their centers outside these half spaces.
            const bool corner = horizontal <= std::min(300.f, 2.2f * height) &&
                                std::abs(facing) < .35f;
            if (horizontal <= reach && std::abs(delta.z) <= rise && (sameRoomSide || corner))
            {
                neighbors.push_back({j, i, WindowIsNarrow(a) || WindowIsNarrow(b) ? .12f : 1.f});
            }
        }
    }
    return neighbors;
}

// Measure excessive separation or reversed ordering after allowing for scale changes.
inline float WindowSeparationError(const WindowSurface& a, const WindowSurface& b,
                                   const WindowView& first, const WindowView& second)
{
    if (!first.valid || !second.valid)
    {
        return 0;
    }
    const auto source = b.center - a.center, target = second.center - first.center;
    const float horizontal = std::hypot(source.x, source.y);
    const float height = std::clamp(std::max(a.height, b.height), 60.f, 250.f);
    const float stretch = std::hypot(target.x, target.y) / (2.1f * horizontal + 1.4f * height);
    const float rise = std::abs(target.z) / (2.7f * std::abs(source.z) + 1.2f * height);
    const float scale = horizontal > 1 ? std::clamp((source.x * target.x + source.y * target.y) /
                                                       (horizontal * horizontal), .55f, 1.9f)
                                       : 1.f;
    const float direction = std::hypot(target.x - source.x * scale, target.y - source.y * scale) /
                            (1.3f * height + .40f * horizontal);
    const float reversal = source.z * target.z < 0 && std::abs(source.z) > .3f * height
                               ? std::abs(target.z) / (.55f * height)
                               : 0;
    float order = 0;
    if (WindowDot(a.normal, b.normal) > .985f && std::abs(source.z) < .65f * height)
    {
        const Vec3 tangent{-a.normal.y, a.normal.x, 0};
        const float insideOrder = WindowDot(source, tangent);
        const float separation = std::abs(insideOrder);
        const float outsideOrder = std::copysign(1.f, insideOrder) * WindowDot(target, tangent);
        const float minimumSpacing = .3f * separation;
        if (separation > std::max(26.f, .4f * std::min(a.width, b.width)) &&
            outsideOrder < minimumSpacing)
        {
            order = .8f + (minimumSpacing - outsideOrder) / (.5f * height);
        }
    }
    return std::max({0.f, stretch - 1, rise - 1, direction - 1, reversal - 1, order});
}

struct WindowLocalFit
{
    Vec3 origin{}, target{};
    float horizontal{1}, vertical{1};

    // Predict positions with one horizontal scale and one height scale for the patch.
    Vec3 Place(Vec3 point) const
    {
        const auto delta = point - origin;
        return target + Vec3{delta.x * horizontal, delta.y * horizontal, delta.z * vertical};
    }
};

// Score a measured opening against the common placement of its neighbors.
inline float WindowLocalCost(const WindowSurface& source, const WindowSurface& target, const WindowLocalFit& fit)
{
    const auto delta = target.center - fit.Place(source.center);
    const float horizontal = std::clamp(.65f * source.height * fit.horizontal, 48.f, 165.f);
    const float vertical = std::clamp(.48f * source.height * fit.vertical, 42.f, 170.f);
    const float width = source.width * fit.horizontal, height = source.height * fit.vertical;
    if ((source.width < .32f * source.height &&
         (target.width > 1.95f * width || width > 1.95f * target.width)) ||
        target.height > 2.25f * height || height > 2.25f * target.height)
    {
        return INFINITY;
    }
    const float aperture = std::abs(target.width - width) / std::max(target.width, width) +
                           std::abs(target.height - height) / std::max(target.height, height);
    return (delta.x * delta.x + delta.y * delta.y) / (horizontal * horizontal) +
           delta.z * delta.z / (vertical * vertical) + .19f * aperture;
}

struct WindowLocalCandidate
{
    size_t index{};
    float rank{};
};

// Shortlist nearby and shape-compatible openings using the door pose as a weak prior.
inline std::vector<WindowLocalCandidate> WindowLocalCandidates(const WindowSurface& source,
                                                               std::span<const WindowSurface> outside,
                                                               const std::vector<bool>& occupied)
{
    std::vector<WindowLocalCandidate> candidates;
    for (size_t i = 0; i < outside.size(); ++i)
    {
        const auto& target = outside[i];
        if (occupied[i] || WindowDot(source.normal, target.normal) < .94f)
        {
            continue;
        }
        const auto delta = target.center - source.center;
        const float shape = WindowShapeDifference(source, target);
        if (shape > 1.1f || target.height < .4f * source.height || target.height > 3.4f * source.height)
        {
            continue;
        }
        candidates.push_back({i, std::hypot(delta.x, delta.y) + .45f * std::abs(delta.z) + 370 * shape});
    }
    std::sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b)
    {
        const auto x = outside[a.index].center, y = outside[b.index].center;
        return std::tie(a.rank, x.x, x.y, x.z) < std::tie(b.rank, y.x, y.y, y.z);
    });
    constexpr size_t limit = 18;
    if (candidates.size() > limit)
    {
        candidates.resize(limit);
    }
    return candidates;
}

inline constexpr float UnpairedLocalWindow = 1.05f;

// Fit the patch using aperture evidence at separated positions and heights.
inline std::optional<WindowLocalFit> FitWindowNeighborhood(std::span<const WindowSurface> inside,
                                                           std::span<const WindowSurface> outside,
                                                           std::span<const size_t> patch,
                                                           const std::vector<std::vector<WindowLocalCandidate>>& candidates,
                                                           std::optional<Vec3> entrance)
{
    std::vector<size_t> anchors;
    std::vector<bool> selected(patch.size());
    for (size_t round = 0; round < 5; ++round)
    {
        size_t best = patch.size();
        float bestScore = -1;
        for (size_t i = 0; i < patch.size(); ++i)
        {
            if (selected[i] || candidates[i].empty())
            {
                continue;
            }
            const auto& source = inside[patch[i]];
            float spread = 850;
            for (const auto anchor : anchors)
            {
                spread = std::min(spread, std::sqrt(Distance2(source.center, inside[patch[anchor]].center)));
            }
            const float score = (spread + 60) * std::min(1.f, source.width / 50) *
                                std::min(1.f, source.height / 100) / (1 + .12f * candidates[i].front().rank / 500);
            if (score > bestScore)
            {
                best = i;
                bestScore = score;
            }
        }
        if (best == patch.size())
        {
            break;
        }
        selected[best] = true;
        anchors.push_back(best);
    }
    std::optional<WindowLocalFit> best;
    float bestCost = INFINITY;
    for (const auto anchor : anchors)
    {
        const auto source = inside[patch[anchor]].center;
        for (const auto candidate : candidates[anchor])
        {
            const auto target = outside[candidate.index].center;
            const auto shift = target - source;
            const float location = .13f * std::min(4.f, std::hypot(shift.x, shift.y) / 650) +
                                   .06f * std::min(4.f, std::abs(shift.z) / 475);
            for (const float horizontal : {.7f, .85f, 1.f, 1.2f, 1.45f, 1.7f})
            {
                for (const float vertical : {.8f, 1.f, 1.25f, 1.55f, 1.9f, 2.25f, 2.65f})
                {
                    const WindowLocalFit fit{source, target, horizontal, vertical};
                    float cost = patch.size() * (location + .10f * std::abs(std::log(horizontal)) +
                                                  .05f * std::abs(std::log(vertical)));
                    size_t supported = 0;
                    for (size_t i = 0; i < patch.size(); ++i)
                    {
                        const auto& window = inside[patch[i]];
                        if (entrance && window.center.z - .5f * window.height >= entrance->z &&
                            std::hypot(window.center.x - entrance->x, window.center.y - entrance->y) < 500 &&
                            fit.Place(window.center).z - .5f * window.height * vertical < entrance->z - 20)
                        {
                            // An above-threshold stack cannot slide below its own entry.
                            cost = INFINITY;
                            break;
                        }
                        float lowest = UnpairedLocalWindow;
                        for (const auto option : candidates[i])
                        {
                            lowest = std::min(lowest, WindowLocalCost(window, outside[option.index], fit));
                        }
                        supported += lowest < UnpairedLocalWindow;
                        cost += lowest;
                    }
                    if (supported >= std::max(size_t{2}, (patch.size() + 3) / 4) && cost < bestCost)
                    {
                        best = fit;
                        bestCost = cost;
                    }
                }
            }
        }
    }
    return best;
}

// Carry a nearby opening with a supported window while keeping its own facing.
inline WindowView CarryWindowView(const WindowSurface& source, const WindowSurface& anchor,
                                  const WindowView& view, std::span<const WindowSurface> outside, float scale)
{
    const float ratio = std::clamp(scale / view.scale, .75f, 1.7f);
    const auto delta = source.center - anchor.center;
    WindowView result{view.center + Vec3{delta.x * ratio, delta.y * ratio, delta.z * ratio},
                      source.normal, scale / ratio, -1, true};
    float best = INFINITY, depth = 0;
    for (const auto& wall : outside)
    {
        if (WindowDot(wall.normal, source.normal) < .985f)
        {
            continue;
        }
        const auto offset = wall.center - result.center;
        const float normalDistance = WindowDot(offset, source.normal);
        const float distance = WindowDot(offset, offset);
        if (std::abs(normalDistance) < .45f * source.height &&
            distance < 9 * source.height * source.height && distance < best)
        {
            best = distance;
            depth = normalDistance;
        }
    }
    result.center = result.center + Vec3{source.normal.x * depth, source.normal.y * depth, 0};
    return result;
}

// Use an adjacent view when the geometry cannot support a fit to two real apertures.
inline void RefineSeparatedWindowNeighbors(std::span<const WindowSurface> inside,
                                          std::span<const WindowSurface> outside,
                                          std::span<const WindowNeighbor> neighbors,
                                          const std::vector<bool>& curved, std::vector<WindowView>& views,
                                          std::vector<bool>& changed, float scale)
{
    if (outside.empty())
    {
        return;
    }
    std::vector<std::vector<std::pair<size_t, float>>> adjacent(inside.size());
    for (const auto edge : neighbors)
    {
        adjacent[edge.first].emplace_back(edge.second, edge.weight);
        adjacent[edge.second].emplace_back(edge.first, edge.weight);
    }
    std::vector<bool> carried(inside.size());
    // Re-evaluate the largest layout errors, keeping established curves fixed.
    for (size_t round = 0; round < std::min(inside.size(), size_t{32}); ++round)
    {
        size_t bestWindow = inside.size();
        float bestGain = .8f;
        WindowView bestView;
        for (size_t i = 0; i < inside.size(); ++i)
        {
            if (curved[i] || carried[i] || !views[i].valid)
            {
                continue;
            }
            const auto localError = [&](size_t neighbor, const WindowView& proposed)
            {
                return WindowSeparationError(inside[i], inside[neighbor], proposed, views[neighbor]);
            };
            for (const auto [anchor, weight] : adjacent[i])
            {
                if (localError(anchor, views[i]) < 1.2f || !views[anchor].valid ||
                    (weight < 1 && !changed[anchor]) ||
                    (WindowIsNarrow(inside[anchor]) && !WindowIsNarrow(inside[i])))
                {
                    continue;
                }
                const auto proposal = CarryWindowView(inside[i], inside[anchor], views[anchor], outside, scale);
                const auto oldShift = views[i].center - inside[i].center;
                const auto newShift = proposal.center - inside[i].center;
                float gain = .15f * std::clamp((std::hypot(oldShift.x, oldShift.y) -
                                                 std::hypot(newShift.x, newShift.y)) / 700, -2.f, 2.f);
                gain -= views[i].target >= 0 ? 1.f : 0;
                gain += curved[anchor] || views[anchor].target >= 0 ? .25f : 0;
                for (const auto [neighbor, influence] : adjacent[i])
                {
                    const float evidence = WindowIsNarrow(inside[i]) ? 1.f : influence;
                    gain += evidence * (std::min(8.f, localError(neighbor, views[i])) -
                                        std::min(8.f, localError(neighbor, proposal)));
                }
                const auto center = inside[i].center;
                const auto oldCenter = bestWindow < inside.size() ? inside[bestWindow].center : Vec3{};
                if (gain > bestGain + 1e-5f ||
                    (bestWindow < inside.size() && std::abs(gain - bestGain) <= 1e-5f &&
                     std::tie(center.x, center.y, center.z) < std::tie(oldCenter.x, oldCenter.y, oldCenter.z)))
                {
                    bestGain = gain;
                    bestWindow = i;
                    bestView = proposal;
                }
            }
        }
        if (bestWindow == inside.size())
        {
            break;
        }
        views[bestWindow] = bestView;
        carried[bestWindow] = changed[bestWindow] = true;
    }
}
} // namespace ws
