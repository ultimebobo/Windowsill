// Match interior window openings to measured exterior facades or estimated placements.
#pragma once
#include "windows/WindowAlignment.h"
#include "windows/WindowArcAlignment.h"
#include "windows/WindowFacadeRefinement.h"
#include "windows/WindowNeighborhood.h"
#include "geometry/HostGeometry.h"
#include <optional>
#include <set>
#include <string>

namespace ws
{
// Global assignment accepts an unmatched slot per row. Costs are expressed in
// normalized facade coordinates, independently of entrance distance or scale.
inline std::vector<int> AssignWindowCosts(const std::vector<float>& costs, size_t rows, size_t realColumns,
                                          float unmatchedCost = 20)
{
    const size_t columns = realColumns + rows;
    std::vector<int> result(rows, -1);
    if (!rows || !columns)
    {
        return result;
    }
    const auto cost = [&](size_t i, size_t j) { return costs[i * columns + j]; };
    std::vector<float> u(rows + 1), v(columns + 1);
    std::vector<size_t> p(columns + 1), way(columns + 1);
    for (size_t i = 1; i <= rows; ++i)
    {
        p[0] = i;
        size_t j0 = 0;
        std::vector<float> minimum(columns + 1, std::numeric_limits<float>::infinity());
        std::vector<bool> used(columns + 1);
        do
        {
            used[j0] = true;
            const auto i0 = p[j0];
            size_t j1 = 0;
            float delta = std::numeric_limits<float>::infinity();
            for (size_t j = 1; j <= columns; ++j)
            {
                if (!used[j])
                {
                    const float current = cost(i0 - 1, j - 1) - u[i0] - v[j];
                    if (current < minimum[j])
                    {
                        minimum[j] = current;
                        way[j] = j0;
                    }
                    if (minimum[j] < delta)
                    {
                        delta = minimum[j];
                        j1 = j;
                    }
                }
            }
            for (size_t j = 0; j <= columns; ++j)
            {
                if (used[j])
                {
                    u[p[j]] += delta;
                    v[j] -= delta;
                }
                else
                {
                    minimum[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0]);
        do
        {
            const auto j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0);
    }
    for (size_t j = 1; j <= realColumns; ++j)
    {
        if (p[j] && cost(p[j] - 1, j - 1) < unmatchedCost)
        {
            result[p[j] - 1] = static_cast<int>(j - 1);
        }
    }
    return result;
}
enum class WindowPlacementMethod
{
    Row,
    Curve,
    Neighborhood,
    Projection,
    Stack,
    Corner,
    Entrance,
    Overlay,
    Registration
};
struct MappingSource
{
    std::uint32_t owner{};
    std::string model, shape, texture;
    bool attached{};
};
struct WindowPlacement
{
    Mat4 portal{Mat4::Identity()};
    int exterior{-1};
    bool valid{}, matched{}, estimated{};
    int interiorRow{-1}, exteriorRow{-1}, interiorFloor{}, exteriorFloor{};
    float cost{};
    WindowPlacementMethod method{WindowPlacementMethod::Row};
    Vec3 facadeOffset{}; // World-space shift from the assigned opening to the rendered facade.
    Vec3 slotOffset{}; // Center of this window's slot within a shared exterior opening.
    float facadeClearance{}; // Trim in front of a supported wall, clipped without moving its anchor.
    bool facadeSupported{true};
    bool registeredFacade{}; // Keep the measured slot or inferred bay fixed during facade fitting.
};
// Check that a surface has finite dimensions and an upright facing direction.
inline bool ValidWindowSurface(const WindowSurface& surface)
{
    const auto p = surface.center, n = surface.normal;
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(n.x) &&
           std::isfinite(n.y) && std::isfinite(n.z) && WindowDot(n, n) > .5f && std::abs(n.z) <= .02f &&
           std::isfinite(surface.width) && std::isfinite(surface.height) && surface.width > 0 &&
           surface.height > 0;
}
// Leading and separate glass islands belong to one physical opening. Keep
// original surface indices so all pieces receive one portal without losing draws.
struct WindowOpening
{
    WindowSurface surface;
    std::vector<size_t> pieces;
};
// Identify short lights separated by a narrow horizontal mullion in one upright opening.
inline bool StackedWindowLights(const WindowSurface& a, const WindowSurface& b, float horizontalGap,
                               float verticalGap)
{
    const float height = std::min(a.height, b.height);
    const float width = std::min(a.width, b.width);
    return width >= .7f * height && std::max(a.width, b.width) <= .5f * (a.height + b.height) &&
           std::max(a.height, b.height) <= 1.15f * height &&
           std::max(a.width, b.width) <= 1.15f * width &&
           verticalGap >= 0 && verticalGap <= .15f * height &&
           horizontalGap <= -.9f * width;
}

// Use the projected interior to disambiguate grids that can be joined vertically or horizontally.
inline bool PreferStackedWindowLights(const WindowSurface& exterior,
                                      std::span<const WindowOpening> projectedInterior)
{
    bool upright = false;
    for (const auto& opening : projectedInterior)
    {
        const auto& source = opening.surface;
        if (WindowDot(source.normal, exterior.normal) > -.985f)
        {
            continue;
        }
        if (source.width >= source.height && source.height >= .5f * exterior.height &&
            source.height <= 1.5f * exterior.height)
        {
            return false;
        }
        upright |= source.width <= .65f * source.height && source.height >= 1.6f * exterior.height;
    }
    return upright;
}

// Group glass pieces that belong to the same physical opening.
inline std::vector<WindowOpening> WindowOpenings(std::span<const WindowSurface> surfaces, float scale = 1,
                                                std::span<const std::uint8_t> ignored = {},
                                                std::span<const WindowOpening> projectedInterior = {},
                                                std::span<const std::uint32_t> independentOwners = {})
{
    const auto usable = [&](size_t index)
    { return (ignored.size() != surfaces.size() || !ignored[index]) && ValidWindowSurface(surfaces[index]); };
    // Separately mounted windows are complete references, even when the gap is narrow.
    const auto sameReference = [&](size_t a, size_t b)
    { return independentOwners.size() != surfaces.size() || independentOwners[a] == independentOwners[b]; };
    std::vector<size_t> parents(surfaces.size());
    std::iota(parents.begin(), parents.end(), 0);
    const auto root = [&](size_t i)
    {
        while (parents[i] != i)
        {
            i = parents[i];
        }
        return i;
    };
    std::vector<bool> stacked(surfaces.size());
    for (const bool findLights : {true, false})
    {
        if (findLights && projectedInterior.empty())
        {
            continue;
        }
        for (size_t i = 0; i < surfaces.size(); ++i)
        {
            if (!usable(i) || (findLights && !PreferStackedWindowLights(surfaces[i], projectedInterior)) ||
                (!findLights && stacked[i]))
            {
                continue;
            }
            const auto& a = surfaces[i];
            const Vec3 right{-a.normal.y, a.normal.x, 0};
            for (size_t j = 0; j < i; ++j)
            {
                const auto& b = surfaces[j];
                if (!usable(j) || !sameReference(i, j) || (!findLights && stacked[j]) ||
                    WindowDot(a.normal, b.normal) < .999f ||
                    std::abs(WindowDot(a.center - b.center, a.normal)) > 4 * scale)
                {
                    continue;
                }
                const float horizontal =
                    std::abs(WindowDot(a.center - b.center, right)) - (a.width + b.width) * .5f;
                const float vertical = std::abs(a.center.z - b.center.z) - (a.height + b.height) * .5f;
                if (findLights)
                {
                    if (StackedWindowLights(a, b, horizontal, vertical))
                    {
                        parents[root(i)] = root(j);
                        stacked[i] = stacked[j] = true;
                    }
                }
                else if (horizontal <= std::min(24 * scale, .2f * std::min(a.width, b.width)) &&
                         vertical <= std::min(24 * scale, .1f * std::min(a.height, b.height)))
                {
                    // Wider piers separate complete bays even when their planes nearly agree.
                    parents[root(i)] = root(j);
                }
            }
        }
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        if (usable(i))
        {
            groups[root(i)].push_back(i);
        }
    }
    std::vector<WindowOpening> result;
    for (const auto& [_, pieces] : groups)
    {
        auto surface = surfaces[pieces.front()];
        const Vec3 right{-surface.normal.y, surface.normal.x, 0};
        float low = INFINITY, high = -INFINITY, bottom = INFINITY, top = -INFINITY;
        for (const auto i : pieces)
        {
            const auto& s = surfaces[i];
            const float t = WindowDot(s.center, right);
            low = std::min(low, t - s.width * .5f);
            high = std::max(high, t + s.width * .5f);
            bottom = std::min(bottom, s.center.z - s.height * .5f);
            top = std::max(top, s.center.z + s.height * .5f);
        }
        const float plane = WindowDot(surface.center, surface.normal), t = (low + high) * .5f;
        surface.center = {right.x * t + surface.normal.x * plane, right.y * t + surface.normal.y * plane,
                          (bottom + top) * .5f};
        surface.width = high - low;
        surface.height = top - bottom;
        result.push_back({surface, pieces});
    }
    // A tapered arch cap can be separated from its body by broad leading.
    // Test assembled bodies so a cap spanning several adjacent glass islands
    // is not mistaken for a separate clerestory/storey.
    bool joined = true;
    while (joined)
    {
        joined = false;
        for (size_t i = 0; i < result.size() && !joined; ++i)
        {
            for (size_t j = 0; j < result.size(); ++j)
            {
                const auto& cap = result[i].surface;
                const auto& body = result[j].surface;
                const Vec3 right{-body.normal.y, body.normal.x, 0};
                const float gap = cap.center.z - cap.height * .5f - body.center.z - body.height * .5f;
                if (i == j || !sameReference(result[i].pieces.front(), result[j].pieces.front()) ||
                    cap.height > .4f * body.height || cap.width > 1.15f * body.width ||
                    WindowDot(cap.normal, body.normal) < .999f ||
                    std::abs(WindowDot(cap.center - body.center, body.normal)) > 4 * scale ||
                    std::abs(WindowDot(cap.center - body.center, right)) > .2f * body.width || gap < 0 ||
                    gap > .3f * body.height)
                {
                    continue;
                }
                const float top = cap.center.z + cap.height * .5f;
                const float capT = WindowDot(cap.center, right), bodyT = WindowDot(body.center, right);
                const float low = std::min(capT - cap.width * .5f, bodyT - body.width * .5f);
                const float high = std::max(capT + cap.width * .5f, bodyT + body.width * .5f);
                const float plane = WindowDot(body.center, body.normal), middle = (low + high) * .5f;
                auto& opening = result[j];
                const float bottom = body.center.z - body.height * .5f;
                opening.surface.center = {right.x * middle + body.normal.x * plane,
                                          right.y * middle + body.normal.y * plane, (top + bottom) * .5f};
                opening.surface.width = high - low;
                opening.surface.height = top - bottom;
                opening.surface.radius = .5f * std::hypot(opening.surface.width, opening.surface.height);
                opening.pieces.insert(opening.pieces.end(), result[i].pieces.begin(), result[i].pieces.end());
                result.erase(result.begin() + i);
                joined = true;
                break;
            }
        }
    }
    return result;
}
// Scale the exterior aperture to cover both dimensions of the interior opening.
inline float WindowOpeningScale(const WindowSurface& inside, const WindowSurface& outside)
{
    return std::max(inside.width / outside.width, inside.height / outside.height);
}

struct WindowApertureSlot
{
    float scale;
    Vec3 offset;
};

// Divide one exterior aperture into equal slots in signed facade order.
inline WindowApertureSlot SharedWindowSlot(const WindowSurface& inside, const WindowSurface& outside,
                                           size_t position, size_t count)
{
    const float width = outside.width / static_cast<float>(count);
    const float shift = (static_cast<float>(position) + .5f) * width - .5f * outside.width;
    return {std::max(inside.width / (.94f * width), inside.height / outside.height),
            {-shift * outside.normal.y, shift * outside.normal.x, 0}};
}
// Return the middle sample, or a neutral scale when no samples exist.
inline float WindowMedian(std::vector<float> values)
{
    if (values.empty())
    {
        return 1;
    }
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}
struct WindowLevel
{
    float sill{}, height{};
    int floor{};
    std::vector<size_t> openings;
};
// Agglomerative clustering in sill height. The entrance identifies level zero;
// adding a tower or a basement cannot rescale every window to another storey.
inline std::vector<WindowLevel> WindowLevels(const std::vector<WindowOpening>& openings, float entranceZ,
                                             bool hasEntrance)
{
    std::vector<float> heights;
    std::vector<size_t> order(openings.size());
    std::iota(order.begin(), order.end(), 0);
    for (const auto& o : openings)
    {
        heights.push_back(o.surface.height);
    }
    const float tolerance = std::max(8.f, .35f * WindowMedian(heights));
    const auto sill = [&](size_t i)
    {
        const auto& s = openings[i].surface;
        return s.center.z - s.height * .5f;
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return sill(a) < sill(b); });
    std::vector<WindowLevel> levels;
    float previous = -INFINITY;
    for (const auto i : order)
    {
        const float z = sill(i);
        if (levels.empty() || z - previous > tolerance)
        {
            levels.push_back({});
        }
        previous = z;
        levels.back().openings.push_back(i);
    }
    int ground = 0;
    float best = INFINITY;
    for (size_t l = 0; l < levels.size(); ++l)
    {
        std::vector<float> z, h;
        for (const auto i : levels[l].openings)
        {
            z.push_back(sill(i));
            h.push_back(openings[i].surface.height);
        }
        levels[l].sill = WindowMedian(z);
        levels[l].height = WindowMedian(h);
        const float distance =
            std::abs(levels[l].sill - entranceZ + .4f * levels[l].height) / levels[l].height;
        if (hasEntrance && distance < best)
        {
            best = distance;
            ground = static_cast<int>(l);
        }
    }
    for (size_t l = 0; l < levels.size(); ++l)
    {
        levels[l].floor = static_cast<int>(l) - ground;
    }
    return levels;
}
struct WindowRow
{
    Vec3 center{}, normal{}; // Signed normal: from solid building toward outdoors.
    float low{}, high{}, height{};
    int floor{};
    std::vector<size_t> openings;
    std::array<float, 72> context{};
};
// Order a row's openings along the wall and measure its bounds.
inline void SummarizeWindowRow(WindowRow& row, const std::vector<WindowOpening>& openings)
{
    const Vec3 right{-row.normal.y, row.normal.x, 0};
    std::sort(row.openings.begin(), row.openings.end(),
              [&](size_t a, size_t b)
              {
                  return WindowDot(openings[a].surface.center, right) <
                         WindowDot(openings[b].surface.center, right);
              });
    row.low = INFINITY;
    row.high = -INFINITY;
    float plane = 0, z = 0;
    std::vector<float> heights;
    for (const auto i : row.openings)
    {
        const auto& s = openings[i].surface;
        const float t = WindowDot(s.center, right);
        row.low = std::min(row.low, t - s.width * .5f);
        row.high = std::max(row.high, t + s.width * .5f);
        plane += WindowDot(s.center, row.normal);
        z += s.center.z;
        heights.push_back(s.height);
    }
    plane /= row.openings.size();
    z /= row.openings.size();
    const float t = (row.low + row.high) * .5f;
    row.center = {right.x * t + row.normal.x * plane, right.y * t + row.normal.y * plane, z};
    row.height = WindowMedian(heights);
}
// Assemble facade rows from openings on each level.
inline std::vector<WindowRow> WindowRows(const std::vector<WindowOpening>& openings,
                                         const std::vector<WindowLevel>& levels, bool interior)
{
    std::vector<WindowRow> rows;
    for (const auto& level : levels)
    {
        for (const auto i : level.openings)
        {
            const auto& s = openings[i].surface;
            const auto normal = interior ? Vec3{-s.normal.x, -s.normal.y, 0} : s.normal;
            size_t row = 0;
            for (; row < rows.size(); ++row)
            {
                if (rows[row].floor == level.floor && WindowDot(rows[row].normal, normal) > .996f &&
                    std::abs(WindowDot(s.center - rows[row].center, normal)) < 16)
                {
                    break;
                }
            }
            if (row == rows.size())
            {
                WindowRow r;
                r.floor = level.floor;
                r.normal = normal;
                r.center = s.center;
                rows.push_back(r);
            }
            rows[row].openings.push_back(i);
        }
    }
    for (auto& row : rows)
    {
        SummarizeWindowRow(row, openings);
    }
    // Adjacent non-overlapping segments of a stepped facade form one ordered
    // row. Parallel courtyard/outer rows with overlapping spans stay separate.
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (size_t i = 0; i < rows.size() && !changed; ++i)
        {
            for (size_t j = i + 1; j < rows.size(); ++j)
            {
                const auto& a = rows[i];
                const auto& b = rows[j];
                if (a.floor != b.floor || WindowDot(a.normal, b.normal) < .996f)
                {
                    continue;
                }
                const float gap = std::max(a.low, b.low) - std::min(a.high, b.high);
                const float setback = std::abs(WindowDot(a.center - b.center, a.normal));
                if (gap > 0 && gap < 4 * std::max(a.height, b.height) && setback < std::max(32.f, .5f * gap))
                {
                    rows[i].openings.insert(rows[i].openings.end(), b.openings.begin(), b.openings.end());
                    rows.erase(rows.begin() + j);
                    SummarizeWindowRow(rows[i], openings);
                    changed = true;
                    break;
                }
            }
        }
    }
    // A partly furnished storey may expose only one end of a wall. Measure
    // sequence coordinates against the whole facade, including other storeys,
    // rather than stretching that subset across every exterior window.
    const auto measured = rows;
    for (auto& row : rows)
    {
        for (const auto& other : measured)
        {
            if (WindowDot(row.normal, other.normal) > .996f &&
                std::abs(WindowDot(row.center - other.center, row.normal)) < 16)
            {
                row.low = std::min(row.low, other.low);
                row.high = std::max(row.high, other.high);
            }
        }
    }
    // Shape contexts: log-polar neighbourhood histograms, compared with chi^2
    // and assigned by the Hungarian method (Belongie, Malik & Puzicha, 2002).
    // https://www2.eecs.berkeley.edu/Research/Projects/CS/vision/shape/pami.html
    // Include relative wall orientation so a courtyard is not an outer box.
    for (auto& row : rows)
    {
        std::vector<float> distances;
        for (const auto& other : rows)
        {
            if (other.floor == row.floor)
            {
                const auto delta = other.center - row.center;
                const float d = std::hypot(delta.x, delta.y);
                if (d > 1)
                {
                    distances.push_back(d);
                }
            }
        }
        const float radius = std::max(1.f, WindowMedian(distances));
        const Vec3 right{-row.normal.y, row.normal.x, 0};
        unsigned count = 0;
        for (const auto& other : rows)
        {
            if (other.floor == row.floor)
            {
                const auto delta = other.center - row.center;
                const float d = std::hypot(delta.x, delta.y);
                if (d <= 1)
                {
                    continue;
                }
                const float angle =
                    std::atan2(WindowDot(delta, row.normal), WindowDot(delta, right)) + 3.141592654f;
                const unsigned angular = std::min(7u, static_cast<unsigned>(angle * 8 / 6.283185308f));
                const unsigned radial = d < radius * .5f ? 0 : d < radius * 1.5f ? 1 : 2;
                const float alignment = WindowDot(row.normal, other.normal);
                const unsigned orientation = alignment > .5f ? 0 : alignment < -.5f ? 1 : 2;
                row.context[(orientation * 3 + radial) * 8 + angular] += 1;
                ++count;
            }
        }
        if (count)
        {
            for (auto& value : row.context)
            {
                value /= count;
            }
        }
    }
    return rows;
}
struct WindowSequenceMatch
{
    std::vector<int> matches;
    float cost{};
};
struct WindowRowRegistration
{
    float sourceLow{}, sourceHigh{}, targetLow{}, targetHigh{};
};
inline std::optional<WindowRowRegistration>
EnclosingWindowWalls(const WindowRow& source, const WindowRow& target, const std::vector<WindowRow>& inside,
                     const std::vector<WindowRow>& outside, const std::vector<int>& matches)
{
    const Vec3 right{-source.normal.y, source.normal.x, 0}, targetRight{-target.normal.y, target.normal.x, 0};
    WindowRowRegistration bounds{-INFINITY, INFINITY, 0, 0};
    for (size_t i = 0; i < inside.size(); ++i)
    {
        if (matches[i] < 0 || inside[i].floor != source.floor)
        {
            continue;
        }
        const auto& a = inside[i];
        const auto& b = outside[matches[i]];
        const float alignment = WindowDot(a.normal, right);
        const float x = WindowDot(a.center, right), y = WindowDot(b.center, targetRight);
        if (y < target.low - 2 * target.height || y > target.high + 2 * target.height)
        {
            continue;
        }
        if (alignment < -.985f && x < source.low && x > bounds.sourceLow)
        {
            bounds.sourceLow = x;
            bounds.targetLow = y;
        }
        if (alignment > .985f && x > source.high && x < bounds.sourceHigh)
        {
            bounds.sourceHigh = x;
            bounds.targetHigh = y;
        }
    }
    if (std::isfinite(bounds.sourceLow) && std::isfinite(bounds.sourceHigh) &&
        bounds.targetHigh > bounds.targetLow)
    {
        return bounds;
    }
    return {};
}
// Needleman-Wunsch dynamic programming with insertion/deletion costs. Window
// order cannot cross, and missing/excess windows do not shift the whole row.
inline WindowSequenceMatch AlignWindowRow(const WindowRow& a, const WindowRow& b,
                                          const std::vector<WindowOpening>& inside,
                                          const std::vector<WindowOpening>& outside,
                                          std::optional<WindowRowRegistration> registration = {})
{
    const size_t n = a.openings.size(), m = b.openings.size(), columns = m + 1;
    std::vector<float> cost((n + 1) * columns);
    std::vector<unsigned char> step(cost.size());
    constexpr float gap = .65f;
    for (size_t i = 1; i <= n; ++i)
    {
        cost[i * columns] = i * gap;
        step[i * columns] = 1;
    }
    for (size_t j = 1; j <= m; ++j)
    {
        cost[j] = j * gap;
        step[j] = 2;
    }
    const auto position = [](const WindowRow& row, const WindowSurface& s)
    {
        const Vec3 right{-row.normal.y, row.normal.x, 0};
        return row.high - row.low > 1 ? (WindowDot(s.center, right) - row.low) / (row.high - row.low) : .5f;
    };
    for (size_t i = 1; i <= n; ++i)
    {
        for (size_t j = 1; j <= m; ++j)
        {
            const auto& x = inside[a.openings[i - 1]].surface;
            const auto& y = outside[b.openings[j - 1]].surface;
            const float aspect =
                std::min(2.f, std::abs(std::log((x.width / x.height) / (y.width / y.height))));
            const float distance = std::sqrt(Distance2(x.center, y.center));
            float separation = std::abs(position(a, x) - position(b, y));
            if (registration)
            {
                const auto r = *registration;
                const Vec3 rightA{-a.normal.y, a.normal.x, 0}, rightB{-b.normal.y, b.normal.x, 0};
                separation =
                    std::abs((WindowDot(x.center, rightA) - r.sourceLow) / (r.sourceHigh - r.sourceLow) -
                             (WindowDot(y.center, rightB) - r.targetLow) / (r.targetHigh - r.targetLow));
            }
            const float pair = (m == 1 ? 0.f : 1.5f * separation) + .15f * aspect +
                               .05f * distance / (std::max(x.height, y.height) + distance);
            const size_t index = i * columns + j;
            cost[index] = cost[(i - 1) * columns + j - 1] + pair;
            if (cost[(i - 1) * columns + j] + gap < cost[index])
            {
                cost[index] = cost[(i - 1) * columns + j] + gap;
                step[index] = 1;
            }
            if (cost[i * columns + j - 1] + gap < cost[index])
            {
                cost[index] = cost[i * columns + j - 1] + gap;
                step[index] = 2;
            }
        }
    }
    WindowSequenceMatch result;
    result.matches.assign(n, -1);
    result.cost = cost.back() / std::max(n, m);
    size_t i = n, j = m;
    while (i || j)
    {
        const auto direction = step[i * columns + j];
        if (direction == 1)
        {
            --i;
        }
        else if (direction == 2)
        {
            --j;
        }
        else
        {
            result.matches[i - 1] = static_cast<int>(j - 1);
            --i;
            --j;
        }
    }
    return result;
}
struct WindowMatchReport
{
    std::vector<WindowOpening> interiorOpenings, exteriorOpenings;
    std::vector<WindowLevel> interiorLevels, exteriorLevels;
    std::vector<WindowRow> interiorRows, exteriorRows;
    std::vector<int> rowMatches;
    std::vector<float> rowCosts;
    std::vector<FramedWindowCircle> framedCircles;
    struct EntranceFit
    {
        int interiorRow{}, exteriorRow{};
        float scale{};
        std::vector<size_t> openings;
        int layoutExteriorRow{-1};
        float layoutScale{};
    };
    std::optional<EntranceFit> entranceFit;
};
// Positions live in the host's upright axes, with independent layout extents.
// This preserves which end/wing of a building a partial row occupies without
// assuming that its doorway offset or room spacing matches the exterior.
struct WindowLayout
{
    Mat4 basis{Mat4::Identity()};
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    WindowLayout(const std::vector<WindowOpening>& openings, const HostVolume& host)
    {
        if (host.valid)
        {
            basis = host.worldToBox;
        }
        for (const auto& opening : openings)
        {
            const auto p = Transform(basis, opening.surface.center);
            low.x = std::min(low.x, p.x);
            low.y = std::min(low.y, p.y);
            low.z = std::min(low.z, p.z);
            high.x = std::max(high.x, p.x);
            high.y = std::max(high.y, p.y);
            high.z = std::max(high.z, p.z);
        }
    }
    Vec3 Position(Vec3 center, bool height = false) const
    {
        const auto p = Transform(basis, center);
        return {high.x - low.x > 1e-6f ? (p.x - low.x) / (high.x - low.x) : .5f,
                high.y - low.y > 1e-6f ? (p.y - low.y) / (high.y - low.y) : .5f,
                height && high.z - low.z > 1e-6f ? (p.z - low.z) / (high.z - low.z) : .5f};
    }
};
// Estimate a destination on the host shell when there is no matching exterior row.
inline Vec3 FitWindowBoxFallback(const std::vector<WindowOpening>& raw, const WindowSurface& source,
                                 const HostVolume& host, Vec3 face, const WindowSurface& original,
                                 float& portalScale, std::optional<Vec3> entrance)
{
    Mat4 boxToWorld{};
    Inverse(host.worldToBox, boxToWorld);
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (const auto& opening : raw)
    {
        const auto p = Transform(host.worldToBox, opening.surface.center);
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    auto box = Transform(host.worldToBox, source.center);
    const auto fit = [](float p, float a, float b)
    { return b - a > 1e-5f ? 2 * (p - a) / (b - a) - 1 : 0.f; };
    box = {fit(box.x, low.x, high.x), fit(box.y, low.y, high.y), fit(box.z, low.z, high.z)};
    if (face.x)
    {
        box.x = face.x;
    }
    if (face.y)
    {
        box.y = face.y;
    }
    const auto normal = WindowUnit(TransformDirection(boxToWorld, face));
    const auto tangent = TransformDirection(host.worldToBox, {-normal.y, normal.x, 0});
    const auto up = TransformDirection(host.worldToBox, {0, 0, 1});
    portalScale =
        std::max(portalScale, original.width * std::max(std::abs(tangent.x), std::abs(tangent.y)) / 1.98f);
    portalScale = std::max(portalScale, original.height * std::abs(up.z) / 1.98f);
    const float x = std::abs(tangent.x) * original.width / (2 * portalScale),
                y = std::abs(tangent.y) * original.width / (2 * portalScale),
                z = std::abs(up.z) * original.height / (2 * portalScale);
    // Shell bounds can extend below grade. Near the doorway, use its threshold
    // as a lower bound for an estimated sill that sits above it indoors.
    if (entrance)
    {
        const auto offset = source.center - *entrance;
        // A basement below the captured shell can lift the entrance storey to the roof.
        // Retain its measured rise above the door when that height fits the shell.
        const auto projected = Transform(host.worldToBox, source.center);
        if (low.z < -1 && std::abs(projected.z) + z <= 1 && std::abs(offset.z) <= source.height)
        {
            box.z = projected.z;
        }
        const float sillOffset = offset.z - source.height * .5f;
        if (sillOffset >= 0 && std::hypot(offset.x, offset.y) <= 2 * source.height)
        {
            const float sill = Transform(host.worldToBox, *entrance).z + sillOffset * up.z;
            box.z = std::max(box.z, sill + z);
        }
    }
    box = {std::clamp(box.x, -1 + x, 1 - x), std::clamp(box.y, -1 + y, 1 - y),
           std::clamp(box.z, -1 + z, 1 - z)};
    return Transform(boxToWorld, box);
}
// A recessed entrance must use the courtyard wall encountered from that
// entrance, before a parallel facade farther across the courtyard. The ray
// follows the authored outward normal; it does not assume a convex building.
inline bool FirstDoorwayFacade(const WindowRow& row, const std::vector<WindowRow>& rows, Vec3 entrance)
{
    const auto intersection = [&](const WindowRow& candidate, float& travel)
    {
        const float alignment = WindowDot(candidate.normal, row.normal);
        if (alignment < .996f)
        {
            return false;
        }
        travel = WindowDot(candidate.center - entrance, candidate.normal) / alignment;
        const Vec3 point = entrance + Vec3{row.normal.x * travel, row.normal.y * travel, 0};
        const Vec3 right{-candidate.normal.y, candidate.normal.x, 0};
        const float t = WindowDot(point, right);
        return t >= candidate.low - .5f * candidate.height && t <= candidate.high + .5f * candidate.height;
    };
    float distance{};
    if (!intersection(row, distance) || distance < -.1f * row.height)
    {
        return false;
    }
    for (const auto& other : rows)
    {
        float nearer{};
        if (other.floor != row.floor || !intersection(other, nearer))
        {
            continue;
        }
        if (nearer >= -.1f * other.height && nearer < distance - std::max(16.f, .1f * row.height))
        {
            return false;
        }
    }
    return true;
}
// A row flanking the door can identify its courtyard plane from a single
// exterior opening, even when that opening is offset from the doorway ray.
inline int SparseCourtyardWall(const WindowRow& source, const WindowRow& assigned,
                              const std::vector<WindowRow>& outside, Vec3 entrance)
{
    const Vec3 right{-source.normal.y, source.normal.x, 0};
    const float door = WindowDot(entrance, right);
    if (source.openings.size() < 2 || door < source.low || door > source.high ||
        std::abs(WindowDot(source.center - entrance, source.normal)) > source.height ||
        std::abs(source.center.z - entrance.z) > source.height)
    {
        return -1;
    }
    int wall = -1;
    float nearest = WindowDot(assigned.center - entrance, source.normal) - .1f * source.height;
    for (size_t j = 0; j < outside.size(); ++j)
    {
        const auto& target = outside[j];
        if (target.floor != source.floor || target.openings.size() != 1 ||
            WindowDot(source.normal, target.normal) < .996f)
        {
            continue;
        }
        const float depth = WindowDot(target.center - entrance, source.normal);
        const float position = WindowDot(target.center, right);
        const float halfWidth = (target.high - target.low) * .5f;
        if (depth >= -.1f * target.height && depth <= 2 * target.height && depth < nearest &&
            position + halfWidth >= source.low && position - halfWidth <= source.high)
        {
            wall = static_cast<int>(j);
            nearest = depth;
        }
    }
    return wall;
}
// Recover an isolated chamfered pane when doorway alignment puts it entirely
// beyond a nearby exterior plane. Keep the tighter facing rule for row matches.
inline void RefineAngledEntranceOpenings(const std::vector<WindowOpening>& raw,
                                        const WindowMatchReport& report, Vec3 entrance,
                                        std::vector<WindowPlacement>& placements)
{
    std::set<int> used;
    for (const auto& placement : placements)
    {
        if (placement.matched)
        {
            used.insert(placement.exterior);
        }
    }
    for (size_t i = 0; i < report.interiorRows.size(); ++i)
    {
        const auto& row = report.interiorRows[i];
        if (row.openings.size() != 1 || Distance2(row.center, entrance) > 9 * row.height * row.height)
        {
            continue;
        }
        const auto index = row.openings.front();
        const auto& opening = report.interiorOpenings[index];
        if (placements[opening.pieces.front()].exteriorRow >= 0)
        {
            continue;
        }
        const auto& source = raw[index].surface;
        const Vec3 right{-row.normal.y, row.normal.x, 0};
        int targetRow = -1;
        float nearest = source.height * source.height;
        for (size_t j = 0; j < report.exteriorRows.size(); ++j)
        {
            const auto& target = report.exteriorRows[j];
            const float facing = WindowDot(row.normal, target.normal);
            if (target.floor != row.floor || target.openings.size() != 1 || facing < .866f ||
                facing >= .985f || Distance2(target.center, entrance) > 9 * target.height * target.height)
            {
                continue;
            }
            const auto& other = report.exteriorOpenings[target.openings.front()];
            const auto delta = source.center - other.surface.center;
            const float distance = WindowDot(delta, delta);
            const float halfDepth = .5f * source.width * std::abs(WindowDot(right, target.normal));
            if (distance < nearest && WindowDot(delta, target.normal) > halfDepth &&
                !used.contains(static_cast<int>(other.pieces.front())))
            {
                nearest = distance;
                targetRow = static_cast<int>(j);
            }
        }
        if (targetRow >= 0)
        {
            const auto& target = report.exteriorRows[targetRow];
            const auto& other = report.exteriorOpenings[target.openings.front()];
            const int counterpart = static_cast<int>(other.pieces.front());
            used.insert(counterpart);
            const auto& original = opening.surface;
            const auto& destination = other.surface;
            const auto portal = UprightWindowPortal(
                original.center, destination.center, {-original.normal.x, -original.normal.y, 0},
                destination.normal, WindowOpeningScale(original, destination));
            for (const auto piece : opening.pieces)
            {
                placements[piece] = {portal, counterpart, true, true, false, static_cast<int>(i),
                                     targetRow, row.floor, target.floor, nearest / (source.height * source.height)};
            }
        }
    }
}
// Doorway-local evidence is resolved before the global layout competes for
// those openings. Working rows retain their original descriptors and spans.
inline void RefineEntranceWindows(const std::vector<WindowOpening>& raw, std::vector<WindowRow>& a,
                                  std::vector<WindowRow>& b, std::vector<float>& costs,
                                  std::vector<WindowPlacement>& placements, WindowMatchReport& report,
                                  const WindowLayout& layoutA, const WindowLayout& layoutB, float scale,
                                  std::optional<Vec3> entrance)
{
    const size_t n = a.size(), m = b.size(), columns = n + m;
    constexpr float unmatched = 5;
    std::vector<bool> localized(raw.size()), reserved(report.exteriorOpenings.size());
    if (entrance)
    {
        const auto provisional = AssignWindowCosts(costs, n, m, unmatched);
        int anchor = -1, exteriorAnchor = -1;
        float best = INFINITY, ratio = 1;
        for (size_t i = 0; i < n; ++i)
        {
            if (a[i].openings.size() < 2)
            {
                continue;
            }
            const float d1 = std::sqrt(Distance2(a[i].center, *entrance)) / a[i].height;
            if (d1 > 8)
            {
                continue;
            }
            for (size_t j = 0; j < m; ++j)
            {
                const auto& target = b[j];
                if (target.openings.size() < 2 || target.floor != a[i].floor ||
                    WindowDot(a[i].normal, target.normal) < .985f ||
                    !FirstDoorwayFacade(target, b, *entrance))
                {
                    continue;
                }
                const float d2 = std::sqrt(Distance2(target.center, *entrance)) / target.height;
                if (d2 > 8 || d1 + d2 >= best)
                {
                    continue;
                }
                const auto sequence = AlignWindowRow(a[i], target, raw, report.exteriorOpenings);
                std::vector<float> ratios;
                for (size_t k = 0; k < sequence.matches.size(); ++k)
                {
                    if (sequence.matches[k] >= 0)
                    {
                        ratios.push_back(WindowOpeningScale(
                            raw[a[i].openings[k]].surface,
                            report.exteriorOpenings[target.openings[sequence.matches[k]]].surface));
                    }
                }
                if (ratios.size() >= 2)
                {
                    anchor = static_cast<int>(i);
                    exteriorAnchor = static_cast<int>(j);
                    best = d1 + d2;
                    ratio = WindowMedian(ratios);
                }
            }
        }
        if (anchor >= 0)
        {
            report.entranceFit = WindowMatchReport::EntranceFit{anchor, exteriorAnchor, ratio, {}};
            const auto& sourceAnchor = a[anchor];
            const auto& targetAnchor = b[exteriorAnchor];
            int layoutAnchor = exteriorAnchor;
            float layoutRatio = ratio;
            // The doorway constrains this wall's normal setback. It must not
            // translate every orthogonal wall's tangent layout by that setback.
            // Retain the independently established layout for other wall planes.
            if (provisional[anchor] >= 0)
            {
                const auto& candidate = b[provisional[anchor]];
                const auto sequence = AlignWindowRow(sourceAnchor, candidate, raw, report.exteriorOpenings);
                std::vector<float> ratios;
                for (size_t k = 0; k < sequence.matches.size(); ++k)
                {
                    if (sequence.matches[k] >= 0)
                    {
                        ratios.push_back(WindowOpeningScale(
                            raw[sourceAnchor.openings[k]].surface,
                            report.exteriorOpenings[candidate.openings[sequence.matches[k]]].surface));
                    }
                }
                if (ratios.size() >= 2)
                {
                    layoutAnchor = provisional[anchor];
                    layoutRatio = WindowMedian(ratios);
                }
            }
            report.entranceFit->layoutExteriorRow = layoutAnchor;
            report.entranceFit->layoutScale = layoutRatio;
            const auto onDoorWall = [&](size_t i)
            {
                return WindowDot(a[i].normal, sourceAnchor.normal) > .996f &&
                       std::abs(WindowDot(a[i].center - sourceAnchor.center, sourceAnchor.normal)) < 16;
            };
            std::map<std::pair<size_t, size_t>, WindowRow> groups;
            for (size_t i = 0; i < n; ++i)
            {
                if (a[i].floor != sourceAnchor.floor)
                {
                    continue;
                }
                for (const auto opening : a[i].openings)
                {
                    const auto& s = raw[opening].surface;
                    const auto delta = s.center - sourceAnchor.center;
                    if (std::hypot(delta.x, delta.y) > 8 * sourceAnchor.height)
                    {
                        continue;
                    }
                    const bool doorWall = onDoorWall(i);
                    const float registrationScale = doorWall ? ratio : layoutRatio;
                    const auto& reference = b[doorWall ? exteriorAnchor : layoutAnchor];
                    const Vec3 expected =
                        reference.center + Vec3{delta.x / registrationScale, delta.y / registrationScale,
                                                delta.z / registrationScale};
                    size_t row = doorWall ? static_cast<size_t>(exteriorAnchor) : m;
                    float distance = INFINITY;
                    for (size_t j = 0; !doorWall && j < m; ++j)
                    {
                        if (a[i].floor != b[j].floor || WindowDot(a[i].normal, b[j].normal) < .985f)
                        {
                            continue;
                        }
                        for (const auto other : b[j].openings)
                        {
                            const float d =
                                Distance2(expected, report.exteriorOpenings[other].surface.center);
                            if (d < distance)
                            {
                                row = j;
                                distance = d;
                            }
                        }
                    }
                    if (row < m && (doorWall || distance < 16 * targetAnchor.height * targetAnchor.height))
                    {
                        auto [it, added] = groups.try_emplace({i, row}, a[i]);
                        if (added)
                        {
                            it->second.openings.clear();
                        }
                        it->second.openings.push_back(opening);
                    }
                }
            }
            // Reserve doorway-local correspondences before distant wall rows
            // compete for them. A coplanar interior row may contain both a
            // local segment and a distant wing; only the supported segment is
            // removed. The original descriptors/spans remain unchanged.
            std::vector<std::pair<std::pair<size_t, size_t>, WindowRow>> ordered(groups.begin(),
                                                                                 groups.end());
            const auto distanceToAnchor = [&](const WindowRow& group)
            {
                float distance = INFINITY;
                for (const auto opening : group.openings)
                {
                    distance =
                        std::min(distance, Distance2(raw[opening].surface.center, sourceAnchor.center));
                }
                return distance;
            };
            std::stable_sort(ordered.begin(), ordered.end(),
                             [&](const auto& x, const auto& y)
                             {
                                 const bool anchorX = x.first.first == static_cast<size_t>(anchor);
                                 const bool anchorY = y.first.first == static_cast<size_t>(anchor);
                                 return anchorX != anchorY
                                            ? anchorX
                                            : distanceToAnchor(x.second) < distanceToAnchor(y.second);
                             });
            for (auto& [key, group] : ordered)
            {
                const auto [i, j] = key;
                const bool doorWall = onDoorWall(i);
                const float registrationScale = doorWall ? ratio : layoutRatio;
                const auto& reference = b[doorWall ? exteriorAnchor : layoutAnchor];
                auto target = b[j];
                std::erase_if(target.openings, [&](size_t k) { return reserved[k]; });
                if (target.openings.empty())
                {
                    continue;
                }
                const auto sequence = AlignWindowRow(group, target, raw, report.exteriorOpenings);
                const Vec3 targetRight{-target.normal.y, target.normal.x, 0};
                for (size_t k = 0; k < group.openings.size(); ++k)
                {
                    const auto index = group.openings[k];
                    const auto& original = report.interiorOpenings[index].surface;
                    const auto& source = raw[index].surface;
                    WindowSurface destination;
                    int counterpart = -1;
                    const bool matched = sequence.matches[k] >= 0;
                    float portalScale = scale * registrationScale;
                    if (matched)
                    {
                        const auto otherIndex = target.openings[sequence.matches[k]];
                        reserved[otherIndex] = true;
                        const auto& other = report.exteriorOpenings[otherIndex];
                        destination = other.surface;
                        counterpart = static_cast<int>(other.pieces.front());
                        portalScale = WindowOpeningScale(original, destination);
                    }
                    else
                    {
                        const auto delta = source.center - sourceAnchor.center;
                        const auto expected =
                            reference.center + Vec3{delta.x / registrationScale, delta.y / registrationScale,
                                                    delta.z / registrationScale};
                        const float t = WindowDot(expected, targetRight);
                        const float plane = WindowDot(target.center, target.normal);
                        destination.center = {targetRight.x * t + target.normal.x * plane,
                                              targetRight.y * t + target.normal.y * plane, expected.z};
                        destination.normal = target.normal;
                    }
                    const auto portal = UprightWindowPortal(original.center, destination.center,
                                                            {-original.normal.x, -original.normal.y, 0},
                                                            destination.normal, portalScale);
                    localized[index] = true;
                    report.entranceFit->openings.push_back(index);
                    for (const auto piece : report.interiorOpenings[index].pieces)
                    {
                        auto& p = placements[piece];
                        p.portal = portal;
                        p.exterior = counterpart;
                        p.valid = true;
                        p.matched = matched;
                        p.estimated = !matched;
                        p.interiorRow = static_cast<int>(i);
                        p.exteriorRow = static_cast<int>(j);
                        p.interiorFloor = a[i].floor;
                        p.exteriorFloor = target.floor;
                        p.cost = sequence.cost;
                    }
                }
            }
            for (size_t i = 0; i < n; ++i)
            {
                std::erase_if(a[i].openings, [&](size_t k) { return localized[k]; });
                if (!a[i].openings.empty())
                {
                    const float low = a[i].low, high = a[i].high;
                    SummarizeWindowRow(a[i], raw);
                    a[i].low = low;
                    a[i].high = high;
                }
            }
            for (size_t j = 0; j < m; ++j)
            {
                std::erase_if(b[j].openings, [&](size_t k) { return reserved[k]; });
            }
            for (size_t i = 0; i < n; ++i)
            {
                for (size_t j = 0; j < m; ++j)
                {
                    auto& cost = costs[i * columns + j];
                    if (a[i].openings.empty() || b[j].openings.empty())
                    {
                        cost = 1e6f;
                    }
                    else if (cost < unmatched)
                    {
                        const auto before =
                            layoutA.Position(report.interiorRows[i].center) - layoutB.Position(b[j].center);
                        const auto after = layoutA.Position(a[i].center) - layoutB.Position(b[j].center);
                        cost += AlignWindowRow(a[i], b[j], raw, report.exteriorOpenings).cost -
                                AlignWindowRow(report.interiorRows[i], report.exteriorRows[j], raw,
                                               report.exteriorOpenings)
                                    .cost +
                                4 * (WindowDot(after, after) - WindowDot(before, before));
                    }
                }
            }
        }
    }
}
// Recover the current exterior pose of each physical opening.
inline std::vector<WindowView> CurrentWindowViews(const WindowMatchReport& report,
                                                 std::span<const WindowPlacement> placements)
{
    std::vector<WindowView> views(report.interiorOpenings.size());
    for (size_t i = 0; i < views.size(); ++i)
    {
        const auto& opening = report.interiorOpenings[i];
        const auto& current = placements[opening.pieces.front()];
        Mat4 inverse{};
        if (!current.valid || !Inverse(current.portal, inverse))
        {
            continue;
        }
        auto& view = views[i];
        view.center = Transform(inverse, opening.surface.center);
        const auto n = opening.surface.normal;
        view.normal = WindowUnit(TransformDirection(inverse, {-n.x, -n.y, 0}));
        view.scale = std::sqrt(Distance2(TransformDirection(current.portal, {1, 0, 0}), {}));
        view.valid = true;
        if (current.matched)
        {
            for (size_t j = 0; j < report.exteriorOpenings.size(); ++j)
            {
                const auto& pieces = report.exteriorOpenings[j].pieces;
                if (std::find(pieces.begin(), pieces.end(), static_cast<size_t>(current.exterior)) != pieces.end())
                {
                    view.target = static_cast<int>(j);
                    break;
                }
            }
        }
    }
    return views;
}

// Collect a bounded neighborhood across adjacent rows and storeys without merging distant wings.
inline std::vector<size_t> WindowLocalPatch(size_t seed, std::span<const WindowSurface> inside,
                                          std::span<const WindowNeighbor> neighbors,
                                          const std::vector<bool>& fixed)
{
    constexpr size_t limit = 28;
    std::vector<size_t> patch{seed};
    std::vector<bool> included(inside.size());
    included[seed] = true;
    for (size_t i = 0; i < patch.size() && patch.size() < limit; ++i)
    {
        std::vector<size_t> adjacent;
        for (const auto edge : neighbors)
        {
            if (edge.first == patch[i])
            {
                adjacent.push_back(edge.second);
            }
            if (edge.second == patch[i])
            {
                adjacent.push_back(edge.first);
            }
        }
        const auto origin = inside[seed].center;
        std::sort(adjacent.begin(), adjacent.end(), [&](size_t a, size_t b)
        {
            const auto x = inside[a].center, y = inside[b].center;
            return std::tuple{Distance2(x, origin), x.x, x.y, x.z} <
                   std::tuple{Distance2(y, origin), y.x, y.y, y.z};
        });
        for (const auto index : adjacent)
        {
            if (!fixed[index] && !included[index] && Distance2(inside[index].center, origin) < 750 * 750)
            {
                included[index] = true;
                patch.push_back(index);
                if (patch.size() == limit)
                {
                    break;
                }
            }
        }
    }
    return patch;
}

// Assign distinct measured openings to the fit and carry unmatched panes with it.
inline std::vector<WindowView> PlaceWindowNeighborhood(
    const WindowLocalFit& fit, std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
    std::span<const size_t> patch, const std::vector<std::vector<WindowLocalCandidate>>& candidates, float scale)
{
    const size_t columns = outside.size() + patch.size();
    std::vector<float> costs(patch.size() * columns, UnpairedLocalWindow);
    for (size_t i = 0; i < patch.size(); ++i)
    {
        for (const auto candidate : candidates[i])
        {
            costs[i * columns + candidate.index] =
                WindowLocalCost(inside[patch[i]], outside[candidate.index], fit);
        }
    }
    const auto pairs = AssignWindowCosts(costs, patch.size(), outside.size(), UnpairedLocalWindow);
    std::vector<WindowView> result;
    for (size_t i = 0; i < patch.size(); ++i)
    {
        const auto& source = inside[patch[i]];
        WindowView view{fit.Place(source.center), source.normal, scale / fit.horizontal, pairs[i], true};
        if (pairs[i] >= 0)
        {
            const auto& target = outside[pairs[i]];
            view.center = target.center;
            view.normal = target.normal;
            view.scale = scale * WindowOpeningScale(source, target);
        }
        else
        {
            // Use a nearby measured plane only for depth. Lateral position and
            // height belong to the fit, even where an outside pane is missing.
            float best = 4 * source.height * source.height, depth = 0;
            for (const int pair : pairs)
            {
                if (pair < 0 || WindowDot(source.normal, outside[pair].normal) < .985f)
                {
                    continue;
                }
                const auto delta = outside[pair].center - view.center;
                const float candidateDepth = WindowDot(delta, source.normal);
                const float distance = WindowDot(delta, delta);
                if (std::abs(candidateDepth) <= .5f * source.height && distance < best)
                {
                    best = distance;
                    depth = candidateDepth;
                }
            }
            view.center = view.center + Vec3{source.normal.x * depth, source.normal.y * depth, 0};
        }
        result.push_back(view);
    }
    return result;
}

// Give the two faces of a thin window one exterior anchor without claiming it twice.
inline void UnifyOppositeWindowFaces(std::span<const WindowSurface> inside,
                                     std::span<const WindowSurface> outside,
                                     const std::vector<bool>& curved,
                                     const std::vector<bool>& reserved, std::vector<WindowView>& views,
                                     std::vector<bool>& changed, float scale)
{
    auto occupied = reserved;
    for (const auto& view : views)
    {
        if (view.target >= 0)
        {
            occupied[view.target] = true;
        }
    }
    for (size_t i = 0; i < inside.size(); ++i)
    {
        for (size_t j = 0; j < i; ++j)
        {
            if (curved[i] || curved[j] || !WindowOppositeFaces(inside[i], inside[j]) ||
                (views[i].valid && views[j].valid && Distance2(views[i].center, views[j].center) < 8 * 8 &&
                 WindowDot(views[i].normal, views[j].normal) > .995f))
            {
                continue;
            }
            const auto cost = [&](size_t index)
            {
                const auto delta = views[index].center - inside[index].center;
                return views[index].valid ? std::hypot(delta.x, delta.y) + .45f * std::abs(delta.z) +
                                                (views[index].target < 0 ? 300.f : 0.f) -
                                                (changed[index] ? 300.f : 0.f)
                                          : INFINITY;
            };
            size_t anchor = cost(i) < cost(j) ? i : j;
            float best = std::min(cost(anchor), 1050.f);
            int replacement = -1;
            for (const auto index : {i, j})
            {
                for (const auto candidate : WindowLocalCandidates(inside[index], outside, occupied))
                {
                    if (candidate.rank < best)
                    {
                        best = candidate.rank;
                        anchor = index;
                        replacement = static_cast<int>(candidate.index);
                    }
                }
            }
            if (replacement >= 0)
            {
                const auto& target = outside[replacement];
                views[anchor] = {target.center, target.normal, scale * WindowOpeningScale(inside[anchor], target),
                                 replacement, true};
                changed[anchor] = true;
            }
            if (!views[anchor].valid)
            {
                continue;
            }
            if (views[anchor].target >= 0)
            {
                occupied[views[anchor].target] = true;
            }
            const size_t reverse = anchor == i ? j : i;
            views[reverse] = views[anchor];
            views[reverse].target = -1;
            changed[reverse] = true;
        }
    }
}

// Adjust nearby windows when a measured fit improves their local layout.
inline void RefineWindowNeighborhoods(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
                                      const std::vector<bool>& curved, const std::vector<bool>& reserved,
                                      const WindowMatchReport& report, float scale, std::optional<Vec3> entrance,
                                      std::vector<WindowPlacement>& placements)
{
    auto views = CurrentWindowViews(report, placements);
    const auto neighbors = WindowNeighbors(inside);
    auto fixed = curved;
    std::vector<bool> changed(inside.size());
    std::vector<float> severity(inside.size());
    const auto error = [&](WindowNeighbor edge, const std::vector<WindowView>& poses)
    {
        return WindowSeparationError(inside[edge.first], inside[edge.second],
                                     poses[edge.first], poses[edge.second]);
    };
    for (const auto edge : neighbors)
    {
        const float separation = error(edge, views);
        severity[edge.first] = std::max(severity[edge.first], separation);
        severity[edge.second] = std::max(severity[edge.second], separation);
    }
    std::vector<size_t> seeds(inside.size());
    std::iota(seeds.begin(), seeds.end(), 0);
    std::sort(seeds.begin(), seeds.end(), [&](size_t a, size_t b)
    {
        const auto x = inside[a].center, y = inside[b].center;
        return std::tuple{-severity[a], x.x, x.y, x.z} < std::tuple{-severity[b], y.x, y.y, y.z};
    });
    size_t attempts = 0;
    for (const size_t seed : seeds)
    {
        if (severity[seed] < .65f || attempts == 12)
        {
            break;
        }
        if (fixed[seed])
        {
            continue;
        }
        const auto patch = WindowLocalPatch(seed, inside, neighbors, fixed);
        if (patch.size() < 2)
        {
            fixed[seed] = true;
            continue;
        }
        std::vector<bool> included(inside.size());
        for (const auto i : patch)
        {
            included[i] = true;
        }
        auto occupied = reserved;
        for (size_t i = 0; i < views.size(); ++i)
        {
            if (!included[i] && views[i].target >= 0)
            {
                occupied[views[i].target] = true;
            }
        }
        std::vector<std::vector<WindowLocalCandidate>> candidates;
        for (const auto i : patch)
        {
            candidates.push_back(WindowLocalCandidates(inside[i], outside, occupied));
        }
        ++attempts;
        const auto fit = FitWindowNeighborhood(inside, outside, patch, candidates, entrance);
        if (!fit)
        {
            fixed[seed] = true;
            continue;
        }
        const auto solution = PlaceWindowNeighborhood(*fit, inside, outside, patch, candidates, scale);
        if (std::count_if(solution.begin(), solution.end(), [](auto view) { return view.target >= 0; }) < 2)
        {
            fixed[seed] = true;
            continue;
        }
        auto proposed = views;
        for (size_t i = 0; i < patch.size(); ++i)
        {
            proposed[patch[i]] = solution[i];
        }
        float improvement = 0;
        for (const auto edge : neighbors)
        {
            if (included[edge.first] || included[edge.second])
            {
                improvement += std::min(6.f, error(edge, views)) - std::min(6.f, error(edge, proposed));
            }
        }
        if (improvement > .5f)
        {
            views = std::move(proposed);
            for (const auto index : patch)
            {
                fixed[index] = changed[index] = true;
            }
        }
        else
        {
            fixed[seed] = true;
        }
    }
    RefineSeparatedWindowNeighbors(inside, outside, neighbors, curved, views, changed, scale);
    UnifyOppositeWindowFaces(inside, outside, curved, reserved, views, changed, scale);
    std::fill(severity.begin(), severity.end(), 0.f);
    for (const auto edge : neighbors)
    {
        const float separation = edge.weight * error(edge, views);
        severity[edge.first] = std::max(severity[edge.first], separation);
        severity[edge.second] = std::max(severity[edge.second], separation);
    }
    for (size_t i = 0; i < views.size(); ++i)
    {
        if (!changed[i])
        {
            continue;
        }
        const auto& opening = report.interiorOpenings[i];
        const auto& view = views[i];
        WindowPlacement placement = placements[opening.pieces.front()];
        const auto& s = opening.surface;
        placement.portal = UprightWindowPortal(s.center, view.center, {-s.normal.x, -s.normal.y, 0},
                                                view.normal, view.scale);
        placement.valid = true;
        placement.matched = view.target >= 0;
        placement.estimated = !placement.matched;
        placement.exterior = placement.matched ? static_cast<int>(report.exteriorOpenings[view.target].pieces.front())
                                               : -1;
        placement.exteriorRow = -1;
        placement.method = WindowPlacementMethod::Neighborhood;
        placement.cost = severity[i];
        for (size_t row = 0; placement.matched && row < report.exteriorRows.size(); ++row)
        {
            const auto& r = report.exteriorRows[row];
            if (std::find(r.openings.begin(), r.openings.end(), static_cast<size_t>(view.target)) != r.openings.end())
            {
                placement.exteriorRow = static_cast<int>(row);
                placement.exteriorFloor = r.floor;
                break;
            }
        }
        for (const auto piece : opening.pieces)
        {
            placements[piece] = placement;
        }
    }
}

// Match curves and rows first, then repair inconsistent nearby views.
inline std::vector<WindowPlacement>
AlignWindows(std::span<const WindowSurface> inside, std::span<const WindowSurface> outside,
             const Mat4& doorPortal, const HostVolume& host = {}, std::optional<Vec3> entrance = {},
             WindowMatchReport* output = nullptr, std::span<const FramedWindowCircle> framedCircles = {},
             std::span<const std::uint32_t> exteriorOwners = {},
             std::span<const std::uint8_t> ignoredInterior = {},
             std::span<const std::uint32_t> attachedOwners = {})
{
    std::vector<WindowPlacement> placements(inside.size());
    Mat4 inverse{};
    const float scale = std::sqrt(Distance2(TransformDirection(doorPortal, {1, 0, 0}), {}));
    if (inside.empty() || !std::isfinite(scale) || scale <= 0 || !Inverse(doorPortal, inverse))
    {
        return placements;
    }
    WindowMatchReport report;
    report.interiorOpenings = WindowOpenings(inside, scale, ignoredInterior);
    auto raw = report.interiorOpenings;
    for (auto& opening : raw)
    {
        auto& s = opening.surface;
        s.center = Transform(inverse, s.center);
        s.normal = WindowUnit(TransformDirection(inverse, s.normal));
        s.width /= scale;
        s.height /= scale;
    }
    report.exteriorOpenings = WindowOpenings(outside, 1, {}, raw, attachedOwners);
    const float entranceZ = entrance ? entrance->z : 0;
    report.interiorLevels = WindowLevels(raw, entranceZ, entrance.has_value());
    report.exteriorLevels = WindowLevels(report.exteriorOpenings, entranceZ, entrance.has_value());
    std::vector<WindowSurface> outward;
    for (const auto& o : raw)
    {
        auto s = o.surface;
        s.normal = {-s.normal.x, -s.normal.y, 0};
        outward.push_back(s);
    }
    std::vector<WindowSurface> exteriorGlass;
    for (const auto& opening : report.exteriorOpenings)
    {
        exteriorGlass.push_back(opening.surface);
    }
    const auto circles = CircularWindowFacades(outward, WindowArcCoverage::Partial);
    const auto glazed = circles.empty() ? std::vector<WindowCircle>{} :
                                         CircularWindowFacades(exteriorGlass, WindowArcCoverage::Partial);
    struct CurvedTarget
    {
        const WindowCircle& circle;
        std::span<const WindowSurface> surfaces;
        bool measured;
    };
    std::vector<CurvedTarget> curvedTargets;
    for (const auto& circle : glazed)
    {
        curvedTargets.push_back({circle, exteriorGlass, true});
    }
    const WindowLayout layoutA(raw, host), layoutB(report.exteriorOpenings, host);
    auto structuralOpenings = report.exteriorOpenings;
    for (const auto& framed : framedCircles)
    {
        const auto& circle = framed.circle;
        const bool hasGlazing = std::any_of(glazed.begin(), glazed.end(), [&](const WindowCircle& glass)
        {
            return Distance2(glass.center, circle.center) < .25f * circle.height * circle.height &&
                   std::abs(glass.radius - circle.radius) < .25f * circle.height;
        });
        if (hasGlazing)
        {
            continue;
        }
        curvedTargets.push_back({circle, framed.surfaces, false});
        for (const auto i : framed.circle.openings)
        {
            structuralOpenings.push_back({framed.surfaces[i], {}});
        }
    }
    const WindowLayout structuralLayout(structuralOpenings, host);
    const size_t circleColumns = circles.size() + curvedTargets.size();
    std::vector<float> circleCosts(circles.size() * circleColumns, 5);
    std::vector<WindowArcMatch> arcMatches(circles.size() * curvedTargets.size());
    for (size_t i = 0; i < circles.size(); ++i)
    {
        for (size_t j = 0; j < curvedTargets.size(); ++j)
        {
            const auto& source = circles[i];
            const auto& target = curvedTargets[j];
            const float radiusRatio = target.circle.radius / source.radius;
            const float heightRatio = target.circle.height / source.height;
            if (radiusRatio < .3f || radiusRatio > 3 || heightRatio < .3f || heightRatio > 3.5f)
            {
                continue;
            }
            auto& match = arcMatches[i * curvedTargets.size() + j];
            match = target.measured ? AlignPrincipalWindowArc(source, target.circle, outward, target.surfaces)
                                    : AlignWindowArc(source, target.circle, outward, target.surfaces);
            if (match.paired < 3 || match.paired * 2 < source.openings.size())
            {
                continue;
            }
            // An interior cell can contain only part of the building's vertical range.
            // Use its door-registered elevation when available.
            const auto delta = layoutA.Position(source.center, !entrance) -
                               structuralLayout.Position(target.circle.center, !entrance);
            const auto shift = target.circle.center - source.center;
            // A door places the interior in world space. Distinguish similar
            // drums by that local position, even when city walls enlarge the host bounds.
            const float location = entrance
                ? .85f * std::log1p(std::hypot(shift.x, shift.y) / (source.radius + target.circle.radius)) +
                      .25f * std::log1p(std::abs(shift.z) / (source.height + target.circle.height))
                : .12f * std::min(2.f, std::sqrt(WindowDot(shift, shift)) / target.circle.radius);
            const float layoutWeight = entrance ? 1.5f : 4.f;
            circleCosts[i * circleColumns + j] =
                layoutWeight * WindowDot(delta, delta) + match.cost +
                .15f * std::abs(std::log(radiusRatio)) + location;
        }
    }
    const auto circlePairs = AssignWindowCosts(circleCosts, circles.size(), curvedTargets.size(), 5);
    // Reserve each supported curve before competing for ordinary wall rows.
    std::vector<bool> structural(raw.size());
    std::vector<bool> curvedExterior(exteriorGlass.size());
    for (size_t c = 0; c < circles.size(); ++c)
    {
        if (circlePairs[c] >= 0)
        {
            for (const auto i : circles[c].openings)
            {
                structural[i] = true;
            }
            const auto& target = curvedTargets[circlePairs[c]];
            if (target.measured)
            {
                for (const auto j : target.circle.openings)
                {
                    curvedExterior[j] = true;
                }
            }
        }
    }
    auto rowLevels = report.interiorLevels;
    for (auto& level : rowLevels)
    {
        std::erase_if(level.openings, [&](size_t i) { return structural[i]; });
    }
    report.interiorRows = WindowRows(raw, rowLevels, true);
    auto flatExteriorLevels = report.exteriorLevels;
    for (auto& level : flatExteriorLevels)
    {
        std::erase_if(level.openings, [&](size_t i) { return curvedExterior[i]; });
    }
    report.exteriorRows = WindowRows(report.exteriorOpenings, flatExteriorLevels, false);
    // Keep descriptor geometry stable while a local entrance fit can remove
    // a few openings from the global assignment below.
    auto a = report.interiorRows;
    auto b = report.exteriorRows;
    const size_t n = a.size(), m = b.size(), columns = n + m;
    constexpr float unmatched = 5;
    std::vector<float> costs(n * columns, unmatched);
    std::vector<float> distancesA, distancesB;
    for (const auto& x : a)
    {
        for (const auto& y : a)
        {
            if (x.floor == y.floor && Distance2(x.center, y.center) > 1)
            {
                distancesA.push_back(std::sqrt(Distance2(x.center, y.center)));
            }
        }
    }
    for (const auto& x : b)
    {
        for (const auto& y : b)
        {
            if (x.floor == y.floor && Distance2(x.center, y.center) > 1)
            {
                distancesB.push_back(std::sqrt(Distance2(x.center, y.center)));
            }
        }
    }
    const float radiusA = std::max(1.f, WindowMedian(distancesA)),
                radiusB = std::max(1.f, WindowMedian(distancesB));
    for (size_t i = 0; i < n; ++i)
    {
        for (size_t j = 0; j < m; ++j)
        {
            const float heightError = std::abs(a[i].center.z - b[j].center.z) / (a[i].height + b[j].height);
            const bool sameFloor = a[i].floor == b[j].floor;
            // Exterior dormers and split sills can add levels that have no
            // interior counterpart. A nearby physical height remains eligible.
            if ((!sameFloor && (!entrance || heightError > 1.f)) ||
                WindowDot(a[i].normal, b[j].normal) < .985f)
            {
                costs[i * columns + j] = 1e6f;
                continue;
            }
            float shape = 0;
            for (size_t k = 0; k < a[i].context.size(); ++k)
            {
                const float x = a[i].context[k], y = b[j].context[k];
                if (x + y > 0)
                {
                    shape += (x - y) * (x - y) / (x + y);
                }
            }
            const auto sequence = AlignWindowRow(a[i], b[j], raw, report.exteriorOpenings);
            float location = 0;
            if (entrance)
            {
                const auto x = a[i].center - *entrance, y = b[j].center - *entrance;
                location =
                    std::min(2.f, std::hypot(x.x / radiusA - y.x / radiusB, x.y / radiusA - y.y / radiusB));
            }
            const auto delta = layoutA.Position(a[i].center) - layoutB.Position(b[j].center);
            const float heightCost = entrance ? .4f * std::min(3.f, heightError) + (sameFloor ? 0.f : .15f) : 0;
            costs[i * columns + j] =
                shape + sequence.cost + 4 * WindowDot(delta, delta) + .1f * location + heightCost;
        }
    }
    const auto baseCosts = costs;
    for (size_t i = 0; i < n; ++i)
    {
        for (size_t j = 0; j < m; ++j)
        {
            if (costs[i * columns + j] >= unmatched)
            {
                continue;
            }
            float evidence = 0;
            for (size_t p = 0; p < n; ++p)
            {
                if (a[p].floor == a[i].floor || a[p].openings.size() <= a[i].openings.size() ||
                    WindowDot(a[p].normal, a[i].normal) < .996f ||
                    std::abs(WindowDot(a[p].center - a[i].center, a[i].normal)) >= 16)
                {
                    continue;
                }
                float any = unmatched, same = unmatched;
                for (size_t q = 0; q < m; ++q)
                {
                    any = std::min(any, baseCosts[p * columns + q]);
                    if (WindowDot(b[q].normal, b[j].normal) > .996f &&
                        std::abs(WindowDot(b[q].center - b[j].center, b[j].normal)) < 16)
                    {
                        same = std::min(same, baseCosts[p * columns + q]);
                    }
                }
                // A fuller storey identifies the facade of its partial room
                // row even when the interior exposes only one building wing.
                evidence = std::max(evidence, same - any);
            }
            costs[i * columns + j] += evidence;
        }
    }
    RefineEntranceWindows(raw, a, b, costs, placements, report, layoutA, layoutB, scale, entrance);
    report.rowMatches = AssignWindowCosts(costs, n, m, unmatched);
    report.rowCosts.resize(n, unmatched);
    for (size_t i = 0; i < n; ++i)
    {
        int targetRow = report.rowMatches[i];
        bool pairedRow = targetRow >= 0;
        float best = unmatched;
        if (targetRow < 0)
        {
            for (size_t j = 0; j < m; ++j)
            {
                if (costs[i * columns + j] < best)
                {
                    best = costs[i * columns + j];
                    targetRow = static_cast<int>(j);
                }
            }
        }
        const int courtyardRow = entrance && targetRow >= 0
                                     ? SparseCourtyardWall(a[i], b[targetRow], report.exteriorRows, *entrance)
                                     : -1;
        const WindowRow* target = targetRow >= 0 ? &b[targetRow] : nullptr;
        if (target)
        {
            report.rowCosts[i] = costs[i * columns + targetRow];
        }
        if (courtyardRow >= 0)
        {
            const auto& wall = report.exteriorRows[courtyardRow];
            // The measured opening supplies a plane and height. Keep each
            // estimated view at its own lateral position on that plane.
            for (const auto index : a[i].openings)
            {
                const auto& opening = report.interiorOpenings[index];
                const auto& original = opening.surface;
                const auto center = raw[index].surface.center;
                const float depth = WindowDot(wall.center - center, wall.normal);
                const Vec3 destination{center.x + depth * wall.normal.x, center.y + depth * wall.normal.y,
                                       wall.center.z};
                const auto portal = UprightWindowPortal(original.center, destination,
                                                        {-original.normal.x, -original.normal.y, 0},
                                                        wall.normal, original.height / wall.height);
                for (const auto piece : opening.pieces)
                {
                    placements[piece] = {portal, -1, true, false, true, static_cast<int>(i),
                                         courtyardRow, a[i].floor, wall.floor, costs[i * columns + courtyardRow]};
                }
            }
            continue;
        }
        WindowSequenceMatch sequence;
        sequence.matches.assign(a[i].openings.size(), -1);
        if (target && pairedRow)
        {
            sequence = AlignWindowRow(a[i], *target, raw, report.exteriorOpenings,
                                      EnclosingWindowWalls(a[i], *target, a, b, report.rowMatches));
        }
        const Vec3 right{-a[i].normal.y, a[i].normal.x, 0};
        const Vec3 targetRight = target ? Vec3{-target->normal.y, target->normal.x, 0} : right;
        std::vector<std::pair<float, float>> knots;
        float ratio = 1;
        if (target)
        {
            std::vector<float> ratios;
            for (size_t k = 0; k < a[i].openings.size(); ++k)
            {
                if (sequence.matches[k] >= 0)
                {
                    const auto& x = raw[a[i].openings[k]].surface;
                    const auto& y = report.exteriorOpenings[target->openings[sequence.matches[k]]].surface;
                    knots.emplace_back(WindowDot(x.center, right), WindowDot(y.center, targetRight));
                    ratios.push_back(WindowOpeningScale(x, y));
                }
            }
            ratio = WindowMedian(ratios);
            if (knots.empty())
            {
                knots.emplace_back(WindowDot(a[i].center, right), WindowDot(target->center, targetRight));
            }
        }
        float leftSlope = 1 / ratio, rightSlope = 1 / ratio;
        if (target && host.valid)
        {
            Mat4 box{};
            if (Inverse(host.worldToBox, box))
            {
                float low = INFINITY, high = -INFINITY, half = 0;
                for (unsigned c = 0; c < 8; ++c)
                {
                    const float t = WindowDot(
                        Transform(box, {c & 1 ? 1.f : -1.f, c & 2 ? 1.f : -1.f, c & 4 ? 1.f : -1.f}),
                        targetRight);
                    low = std::min(low, t);
                    high = std::max(high, t);
                }
                for (const auto index : a[i].openings)
                {
                    half = std::max(half, raw[index].surface.width / (2 * ratio));
                }
                const float first = WindowDot(raw[a[i].openings.front()].surface.center, right);
                const float last = WindowDot(raw[a[i].openings.back()].surface.center, right);
                if (knots.front().first > first)
                {
                    leftSlope = std::min(leftSlope, std::max(.001f, (knots.front().second - low - half) /
                                                                        (knots.front().first - first)));
                }
                if (last > knots.back().first)
                {
                    rightSlope = std::min(rightSlope, std::max(.001f, (high - half - knots.back().second) /
                                                                          (last - knots.back().first)));
                }
            }
        }
        for (size_t k = 0; k < a[i].openings.size(); ++k)
        {
            const auto openingIndex = a[i].openings[k];
            const auto& opening = report.interiorOpenings[openingIndex];
            const auto& original = opening.surface;
            const auto& source = raw[openingIndex].surface;
            WindowSurface destination;
            bool matched = false;
            int counterpart = -1;
            float portalScale = scale * ratio;
            if (target)
            {
                destination.normal = target->normal;
                if (sequence.matches[k] >= 0)
                {
                    const auto& other = report.exteriorOpenings[target->openings[sequence.matches[k]]];
                    destination = other.surface;
                    counterpart = static_cast<int>(other.pieces.front());
                    matched = true;
                    portalScale = WindowOpeningScale(original, destination);
                }
                else
                {
                    const float position = WindowDot(source.center, right);
                    auto next = std::upper_bound(knots.begin(), knots.end(), std::pair{position, INFINITY});
                    float t;
                    if (next == knots.begin())
                    {
                        t = next->second + (position - next->first) * leftSlope;
                    }
                    else if (next == knots.end())
                    {
                        t = knots.back().second + (position - knots.back().first) * rightSlope;
                    }
                    else
                    {
                        const auto before = *(next - 1);
                        t = before.second + (position - before.first) / (next->first - before.first) *
                                                (next->second - before.second);
                    }
                    const float plane = WindowDot(target->center, target->normal);
                    destination.center = {targetRight.x * t + target->normal.x * plane,
                                          targetRight.y * t + target->normal.y * plane,
                                          target->center.z + (source.center.z - a[i].center.z) / ratio};
                }
            }
            else
            {
                if (!host.valid)
                {
                    continue;
                }
                Mat4 boxToWorld{};
                if (!Inverse(host.worldToBox, boxToWorld))
                {
                    continue;
                }
                float alignment = -INFINITY;
                Vec3 face{};
                for (const Vec3 axis : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}})
                {
                    const auto normal = WindowUnit(TransformDirection(boxToWorld, axis));
                    const float score = WindowDot(a[i].normal, normal);
                    if (score > alignment)
                    {
                        alignment = score;
                        destination.normal = normal;
                        destination.center = Transform(boxToWorld, axis);
                        face = axis;
                    }
                }
                destination.center = FitWindowBoxFallback(raw, source, host, face, original, portalScale,
                                                          a[i].floor == 0 ? entrance : std::nullopt);
            }
            const Vec3 insideOut{-original.normal.x, -original.normal.y, 0};
            const auto portal = UprightWindowPortal(original.center, destination.center, insideOut,
                                                    destination.normal, portalScale);
            for (const auto piece : opening.pieces)
            {
                auto& p = placements[piece];
                p.portal = portal;
                p.exterior = counterpart;
                p.valid = true;
                p.matched = matched;
                p.estimated = !matched;
                p.interiorRow = static_cast<int>(i);
                p.exteriorRow = targetRow;
                p.interiorFloor = a[i].floor;
                p.exteriorFloor = target ? target->floor : a[i].floor;
                p.cost = report.rowCosts[i];
            }
        }
    }
    if (entrance)
    {
        RefineAngledEntranceOpenings(raw, report, *entrance, placements);
    }
    for (size_t c = 0; c < circles.size(); ++c)
    {
        if (circlePairs[c] < 0)
        {
            continue;
        }
        const auto& circle = circles[c];
        const auto& target = curvedTargets[circlePairs[c]];
        const auto& arc = arcMatches[c * curvedTargets.size() + circlePairs[c]];
        for (size_t i = 0; i < circle.openings.size(); ++i)
        {
            const auto openingIndex = circle.openings[i];
            const auto& opening = report.interiorOpenings[openingIndex];
            const auto& original = opening.surface;
            WindowSurface destination;
            int counterpart = -1;
            if (arc.counterparts[i] >= 0)
            {
                const auto index = target.circle.openings[arc.counterparts[i]];
                destination = target.surfaces[index];
                if (target.measured)
                {
                    counterpart = static_cast<int>(report.exteriorOpenings[index].pieces.front());
                }
            }
            else
            {
                const float angle = FitWindowArcAngle(WindowAzimuth(outward[openingIndex].center, circle.center),
                                                      arc.cut, arc.angularScale) + arc.rotation;
                const Vec3 radial{std::cos(angle), std::sin(angle), 0};
                destination.center = target.circle.center + Vec3{radial.x * target.circle.radius,
                                                                 radial.y * target.circle.radius, 0};
                destination.normal = radial;
                destination.width = original.width * target.circle.radius / (circle.radius * scale);
                destination.height = target.circle.height;
            }
            const auto portal = UprightWindowPortal(
                original.center, destination.center, {-original.normal.x, -original.normal.y, 0},
                destination.normal, WindowOpeningScale(original, destination));
            for (const auto piece : opening.pieces)
            {
                placements[piece] = {};
                placements[piece].portal = portal;
                placements[piece].exterior = counterpart;
                placements[piece].valid = true;
                placements[piece].matched = counterpart >= 0;
                placements[piece].estimated = counterpart < 0;
                placements[piece].cost = arc.cost;
                placements[piece].method = WindowPlacementMethod::Curve;
            }
        }
    }
    RefineWindowNeighborhoods(outward, exteriorGlass, structural, curvedExterior, report, scale, entrance, placements);
    if (entrance)
    {
        RefineProjectedWindowViews(outward, exteriorGlass, inside, *entrance, structural, curvedExterior, report, scale,
                                   placements);
        RefineRegularWindowRuns(outward, exteriorGlass, structural, report, scale, placements);
        if (exteriorOwners.size() == outside.size())
        {
            RefineWindowStackTops(raw, outward, exteriorGlass, exteriorOwners, report, scale, placements);
        }
    }
    OrderWindowFacades(outward, exteriorGlass, report, scale, placements, entrance.has_value());
    if (entrance)
    {
        const auto owners = exteriorOwners.size() == outside.size() ? exteriorOwners
                                                                     : std::span<const std::uint32_t>{};
        RefineFacadeTopology(outward, exteriorGlass, owners, *entrance, report, scale,
                             circles.empty() && glazed.empty(), placements);
    }
    // Keep the entrance transform for windows with no usable exterior anchor.
    for (size_t i = 0; i < inside.size(); ++i)
    {
        auto& placement = placements[i];
        if (ignoredInterior.size() == inside.size() && ignoredInterior[i])
        {
            placement.method = WindowPlacementMethod::Overlay;
        }
        else if (!placement.valid && ValidWindowSurface(inside[i]))
        {
            placement.portal = doorPortal;
            placement.valid = placement.estimated = true;
            placement.facadeSupported = false;
            placement.method = WindowPlacementMethod::Entrance;
        }
    }
    if (output)
    {
        report.framedCircles.assign(framedCircles.begin(), framedCircles.end());
        *output = std::move(report);
    }
    return placements;
}
} // namespace ws
