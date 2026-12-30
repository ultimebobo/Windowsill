// Reassemble repeated glass lights into one view per leaded window opening.
#pragma once
#include "windows/WindowAlignment.h"

namespace ws
{
namespace leaded_window
{
struct Column
{
    std::vector<size_t> lights;
};

// Test for equally wide lights in the same flat glazing layer.
inline bool SameGlazing(const WindowSurface& a, const WindowSurface& b)
{
    const float width = std::min(a.width, b.width);
    const auto offset = b.center - a.center;
    return std::max(a.width, b.width) <= 1.15f * width && WindowDot(a.normal, b.normal) >= .99999f &&
           std::abs(WindowDot(offset, a.normal)) <= .025f * width &&
           std::abs(WindowDot(offset, b.normal)) <= .025f * width;
}

// Find vertical runs of narrow lights divided by lead or a horizontal bar.
inline std::vector<Column> FindColumns(std::span<const WindowSurface> surfaces)
{
    std::vector<size_t> order;
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        const auto& light = surfaces[i];
        if (!light.estimatedAperture && light.height >= 2 * light.width)
        {
            order.push_back(i);
        }
    }
    std::ranges::stable_sort(order, {}, [&](size_t i) { return surfaces[i].center.z; });
    std::vector<Column> columns;
    for (const auto i : order)
    {
        const auto& upper = surfaces[i];
        const auto column = std::ranges::find_if(columns, [&](const Column& candidate)
        {
            const auto& lower = surfaces[candidate.lights.back()];
            const auto offset = upper.center - lower.center;
            const float gap = offset.z - .5f * (upper.height + lower.height);
            const float barLimit = std::min(.45f * std::min(lower.height, upper.height),
                                           1.25f * std::min(lower.width, upper.width));
            return gap >= 0 && gap <= barLimit &&
                   SameGlazing(surfaces[candidate.lights.front()], upper) && SameGlazing(lower, upper) &&
                   std::abs(WindowDot(offset, {-lower.normal.y, lower.normal.x, 0})) <= .1f * lower.width;
        });
        if (column == columns.end())
        {
            columns.push_back({{i}});
        }
        else
        {
            column->lights.push_back(i);
        }
    }
    std::erase_if(columns, [](const Column& column) { return column.lights.size() < 3; });
    return columns;
}

// Join equally segmented columns across narrow mullions while leaving wider piers intact.
inline bool NeighboringColumns(const Column& a, const Column& b, std::span<const WindowSurface> surfaces)
{
    const auto& first = surfaces[a.lights.front()];
    const auto& second = surfaces[b.lights.front()];
    if (a.lights.size() != b.lights.size() || !SameGlazing(first, second))
    {
        return false;
    }
    const Vec3 right{-first.normal.y, first.normal.x, 0};
    const float gap = std::abs(WindowDot(second.center - first.center, right)) -
                      .5f * (first.width + second.width);
    const auto& aTop = surfaces[a.lights.back()];
    const auto& bTop = surfaces[b.lights.back()];
    const float aBottom = first.center.z - .5f * first.height;
    const float bBottom = second.center.z - .5f * second.height;
    const float aUpper = aTop.center.z + .5f * aTop.height;
    const float bUpper = bTop.center.z + .5f * bTop.height;
    const float overlap = std::min(aUpper, bUpper) - std::max(aBottom, bBottom);
    return gap >= 0 && gap <= 1.25f * std::min(first.width, second.width) &&
           overlap >= .7f * std::max(aUpper - aBottom, bUpper - bBottom);
}

// Enclose the original glass and retain only its existing triangle ranges.
inline WindowSurface CombineLights(std::span<const WindowSurface> surfaces, std::span<const size_t> lights)
{
    const auto& first = surfaces[lights.front()];
    WindowSurface opening;
    opening.normal = first.normal;
    const Vec3 right{-first.normal.y, first.normal.x, 0};
    float left = std::numeric_limits<float>::infinity(), bottom = left;
    float rightEdge = -left, top = -left;
    for (const auto i : lights)
    {
        const auto& light = surfaces[i];
        const auto offset = light.center - first.center;
        const Vec3 lightRight{-light.normal.y, light.normal.x, 0};
        const float side = WindowDot(offset, right);
        const float halfWidth = .5f * light.width;
        const float horizontal = halfWidth * std::abs(WindowDot(lightRight, right)) +
                                 light.frontDepth * std::abs(WindowDot(light.normal, right));
        left = std::min(left, side - horizontal);
        rightEdge = std::max(rightEdge, side + horizontal);
        bottom = std::min(bottom, offset.z - .5f * light.height);
        top = std::max(top, offset.z + .5f * light.height);
        const float depth = std::abs(WindowDot(offset, opening.normal)) +
                            halfWidth * std::abs(WindowDot(lightRight, opening.normal)) +
                            light.frontDepth * std::abs(WindowDot(light.normal, opening.normal));
        opening.frontDepth = std::max(opening.frontDepth, depth);
        opening.ranges.insert(opening.ranges.end(), light.ranges.begin(), light.ranges.end());
    }
    const float middle = .5f * (left + rightEdge);
    opening.center = first.center + Vec3{right.x * middle, right.y * middle, .5f * (bottom + top)};
    opening.width = rightEdge - left;
    opening.height = top - bottom;
    opening.radius = std::hypot(.5f * opening.width, .5f * opening.height, opening.frontDepth);
    std::ranges::sort(opening.ranges, {}, &IndexRange::first);
    return opening;
}
} // namespace leaded_window

// Reassemble lights within one interior mesh before facade matching and draw scheduling.
inline void CombineLeadedWindowLights(std::vector<WindowSurface>& surfaces)
{
    const auto columns = leaded_window::FindColumns(surfaces);
    if (columns.size() < 2)
    {
        return;
    }
    std::vector<size_t> parents(columns.size());
    std::iota(parents.begin(), parents.end(), 0);
    // Find the representative of an opening assembled from adjacent columns.
    const auto root = [&](size_t i)
    {
        while (parents[i] != i)
        {
            i = parents[i];
        }
        return i;
    };
    for (size_t i = 0; i < columns.size(); ++i)
    {
        for (size_t j = 0; j < i; ++j)
        {
            if (leaded_window::NeighboringColumns(columns[i], columns[j], surfaces))
            {
                parents[root(i)] = root(j);
            }
        }
    }
    std::vector<std::vector<size_t>> openings(columns.size());
    for (size_t i = 0; i < columns.size(); ++i)
    {
        auto& lights = openings[root(i)];
        lights.insert(lights.end(), columns[i].lights.begin(), columns[i].lights.end());
    }
    std::vector<bool> absorbed(surfaces.size());
    for (size_t i = 0; i < openings.size(); ++i)
    {
        auto& lights = openings[i];
        if (lights.size() > columns[i].lights.size())
        {
            const auto first = *std::ranges::min_element(lights);
            surfaces[first] = leaded_window::CombineLights(surfaces, lights);
            for (const auto light : lights)
            {
                absorbed[light] = light != first;
            }
        }
    }
    std::vector<WindowSurface> retained;
    retained.reserve(surfaces.size());
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        if (!absorbed[i])
        {
            retained.push_back(std::move(surfaces[i]));
        }
    }
    surfaces = std::move(retained);
}
} // namespace ws
