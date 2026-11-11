// Fit curved facades from the positions and outward normals of their openings.
#pragma once
#include "windows/WindowAlignment.h"

namespace ws
{
struct WindowCircle
{
    Vec3 center{};
    float radius{}, height{};
    std::vector<size_t> openings;
};
enum class WindowArcCoverage
{
    Complete,
    Partial
};
// Complete drums can be inferred from framing alone. Glazed arcs can also be
// partial when several separated openings agree on an outward-facing curve.
inline std::vector<WindowCircle> CircularWindowFacades(
    std::span<const WindowSurface> surfaces, WindowArcCoverage coverage = WindowArcCoverage::Complete)
{
    const bool partial = coverage == WindowArcCoverage::Partial;
    const size_t minimum = partial ? 5 : 8;
    std::vector<size_t> candidates;
    for (size_t i = 0; i < surfaces.size(); ++i)
    {
        const auto& s = surfaces[i];
        if (s.width >= (partial ? .13f : .3f) * s.height && s.width <= 1.5f * s.height && s.height >= 16)
        {
            candidates.push_back(i);
        }
    }
    // Use the taller opening as the reference height of each seed pair.
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](size_t a, size_t b) { return surfaces[a].height > surfaces[b].height; });
    std::vector<WindowCircle> result;
    while (candidates.size() >= minimum)
    {
        WindowCircle best;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            const auto& a = surfaces[candidates[i]];
            for (size_t j = 0; j < i; ++j)
            {
                const auto& b = surfaces[candidates[j]];
                const float cross = WindowCross(a.normal, b.normal).z;
                if (std::abs(cross) < .5f || std::abs(a.center.z - b.center.z) > .2f * a.height)
                {
                    continue;
                }
                const float t = WindowCross(b.center - a.center, b.normal).z / cross;
                const Vec3 center{a.center.x + t * a.normal.x, a.center.y + t * a.normal.y, a.center.z};
                const float radius = std::hypot(a.center.x - center.x, a.center.y - center.y);
                if (t >= 0 || radius < (partial ? .65f : 1.f) * a.height || radius > 20 * a.height)
                {
                    continue;
                }
                WindowCircle circle{center, radius, a.height, {}};
                unsigned quadrants = 0;
                Vec3 sum{};
                std::vector<Vec3> directions;
                for (const auto k : candidates)
                {
                    const auto& s = surfaces[k];
                    const Vec3 delta{s.center.x - center.x, s.center.y - center.y, 0};
                    const float distance = std::hypot(delta.x, delta.y);
                    if (std::abs(s.height - a.height) > .2f * a.height ||
                        std::abs(s.center.z - a.center.z) > .2f * a.height ||
                        std::abs(distance - radius) > .12f * a.height ||
                        WindowDot(WindowUnit(delta), s.normal) < .98f)
                    {
                        continue;
                    }
                    circle.openings.push_back(k);
                    sum = sum + s.normal;
                    if (std::none_of(directions.begin(), directions.end(),
                                     [&](Vec3 n) { return WindowDot(n, s.normal) > .996f; }))
                    {
                        directions.push_back(s.normal);
                    }
                    quadrants |= 1u << ((delta.x > 0 ? 1 : 0) + (delta.y > 0 ? 2 : 0));
                }
                if (directions.size() < minimum || circle.openings.size() <= best.openings.size())
                {
                    continue;
                }
                bool wide = quadrants == 15 &&
                            WindowDot(sum, sum) < .16f * circle.openings.size() * circle.openings.size();
                if (partial)
                {
                    // Require a span of at least 100 degrees, independent of
                    // compass orientation and without counting repeated normals.
                    wide = std::any_of(directions.begin(), directions.end(), [&](Vec3 normal)
                    {
                        return std::any_of(directions.begin(), directions.end(),
                                           [&](Vec3 other) { return WindowDot(normal, other) <= -.174f; });
                    });
                }
                if (wide)
                {
                    best = std::move(circle);
                }
            }
        }
        if (best.openings.size() < minimum)
        {
            break;
        }
        // Refine the intersection of the normal lines in coordinates local to
        // the seed. This avoids loss of precision at large world offsets.
        double xx = 0, xy = 0, yy = 0, bx = 0, by = 0, z = 0;
        for (const auto i : best.openings)
        {
            const auto& s = surfaces[i];
            const Vec3 tangent{-s.normal.y, s.normal.x, 0};
            const auto delta = s.center - best.center;
            const double plane = WindowDot(delta, tangent);
            xx += tangent.x * tangent.x;
            xy += tangent.x * tangent.y;
            yy += tangent.y * tangent.y;
            bx += tangent.x * plane;
            by += tangent.y * plane;
            z += s.center.z;
        }
        const double determinant = xx * yy - xy * xy;
        if (determinant > 1e-6)
        {
            best.center.x += static_cast<float>((bx * yy - by * xy) / determinant);
            best.center.y += static_cast<float>((by * xx - bx * xy) / determinant);
        }
        best.center.z = static_cast<float>(z / best.openings.size());
        float radius = 0;
        for (const auto i : best.openings)
        {
            radius += std::hypot(surfaces[i].center.x - best.center.x, surfaces[i].center.y - best.center.y);
        }
        best.radius = radius / best.openings.size();
        std::erase_if(
            candidates, [&](size_t i)
            { return std::find(best.openings.begin(), best.openings.end(), i) != best.openings.end(); });
        result.push_back(std::move(best));
    }
    return result;
}
struct FramedWindowCircle
{
    WindowCircle circle;
    std::vector<WindowSurface> surfaces;
};
} // namespace ws
