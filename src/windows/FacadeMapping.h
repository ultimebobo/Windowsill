#pragma once
#include "windows/WindowAlignment.h"
#include "geometry/HostGeometry.h"
#include <optional>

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
struct WindowPlacement
{
    Mat4 portal{Mat4::Identity()};
    int exterior{-1};
    bool valid{}, matched{}, estimated{};
    int interiorRow{-1}, exteriorRow{-1}, interiorFloor{}, exteriorFloor{};
    float cost{};
};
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
inline std::vector<WindowOpening> WindowOpenings(std::span<const WindowSurface> surfaces, float scale = 1)
{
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
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        if (!ValidWindowSurface(surfaces[i]))
        {
            continue;
        }
        const auto& a = surfaces[i];
        const Vec3 right{-a.normal.y, a.normal.x, 0};
        for (size_t j = 0; j < i; ++j)
        {
            const auto& b = surfaces[j];
            if (!ValidWindowSurface(b) || WindowDot(a.normal, b.normal) < .999f ||
                std::abs(WindowDot(a.center - b.center, a.normal)) > 4 * scale)
            {
                continue;
            }
            const float horizontal =
                std::abs(WindowDot(a.center - b.center, right)) - (a.width + b.width) * .5f;
            const float vertical = std::abs(a.center.z - b.center.z) - (a.height + b.height) * .5f;
            const float horizontalGap = std::min(24 * scale, .5f * std::min(a.width, b.width));
            const float verticalGap = std::min(24 * scale, .1f * std::min(a.height, b.height));
            if (horizontal <= horizontalGap && vertical <= verticalGap)
            {
                parents[root(i)] = root(j);
            }
        }
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        if (ValidWindowSurface(surfaces[i]))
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
    return result;
}
inline float WindowOpeningScale(const WindowSurface& inside, const WindowSurface& outside)
{
    return std::max(inside.width / outside.width, inside.height / outside.height);
}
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
// Needleman-Wunsch dynamic programming with insertion/deletion costs. Window
// order cannot cross, and missing/excess windows do not shift the whole row.
inline WindowSequenceMatch AlignWindowRow(const WindowRow& a, const WindowRow& b,
                                          const std::vector<WindowOpening>& inside,
                                          const std::vector<WindowOpening>& outside)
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
            const float pair = (m == 1 ? 0.f : 1.5f * std::abs(position(a, x) - position(b, y))) +
                               .15f * aspect + .05f * distance / (std::max(x.height, y.height) + distance);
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
};
inline Vec3 FitWindowBoxFallback(const std::vector<WindowOpening>& raw, Vec3 source, const HostVolume& host,
                                 Vec3 face, const WindowSurface& original, float& portalScale)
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
    auto box = Transform(host.worldToBox, source);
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
    box = {std::clamp(box.x, -1 + x, 1 - x), std::clamp(box.y, -1 + y, 1 - y),
           std::clamp(box.z, -1 + z, 1 - z)};
    return Transform(boxToWorld, box);
}
inline std::vector<WindowPlacement> AlignWindows(std::span<const WindowSurface> inside,
                                                 std::span<const WindowSurface> outside,
                                                 const Mat4& doorPortal, const HostVolume& host = {},
                                                 std::optional<Vec3> entrance = {},
                                                 WindowMatchReport* output = nullptr)
{
    std::vector<WindowPlacement> placements(inside.size());
    Mat4 inverse{};
    const float scale = std::sqrt(Distance2(TransformDirection(doorPortal, {1, 0, 0}), {}));
    if (inside.empty() || inside.size() > 256 || outside.size() > 256 || !std::isfinite(scale) ||
        scale <= 0 || !Inverse(doorPortal, inverse))
    {
        return placements;
    }
    WindowMatchReport report;
    report.interiorOpenings = WindowOpenings(inside, scale);
    report.exteriorOpenings = WindowOpenings(outside);
    auto raw = report.interiorOpenings;
    for (auto& opening : raw)
    {
        auto& s = opening.surface;
        s.center = Transform(inverse, s.center);
        s.normal = WindowUnit(TransformDirection(inverse, s.normal));
        s.width /= scale;
        s.height /= scale;
    }
    const float entranceZ = entrance ? entrance->z : 0;
    report.interiorLevels = WindowLevels(raw, entranceZ, entrance.has_value());
    report.exteriorLevels = WindowLevels(report.exteriorOpenings, entranceZ, entrance.has_value());
    report.interiorRows = WindowRows(raw, report.interiorLevels, true);
    report.exteriorRows = WindowRows(report.exteriorOpenings, report.exteriorLevels, false);
    const auto& a = report.interiorRows;
    const auto& b = report.exteriorRows;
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
            if (a[i].floor != b[j].floor || WindowDot(a[i].normal, b[j].normal) < .985f)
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
            costs[i * columns + j] = 2 * shape + sequence.cost + .25f * location;
        }
    }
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
        const WindowRow* target = targetRow >= 0 ? &b[targetRow] : nullptr;
        if (target)
        {
            report.rowCosts[i] = costs[i * columns + targetRow];
        }
        WindowSequenceMatch sequence;
        sequence.matches.assign(a[i].openings.size(), -1);
        if (target && pairedRow)
        {
            sequence = AlignWindowRow(a[i], *target, raw, report.exteriorOpenings);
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
                destination.center =
                    FitWindowBoxFallback(raw, source.center, host, face, original, portalScale);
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
    if (output)
    {
        *output = std::move(report);
    }
    return placements;
}
} // namespace ws
