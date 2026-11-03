#pragma once
#include "PortalMath.h"
#include "GeometryRanges.h"
#include "Aperture.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <span>
#include <vector>

namespace ws
{
struct WindowSurface
{
    Vec3 center{}, normal{};
    float width{}, height{}, radius{};
    std::vector<IndexRange> ranges;
};
inline float WindowDot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 WindowCross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 WindowUnit(Vec3 v)
{
    const float length = std::sqrt(WindowDot(v, v));
    return length > 1e-6f && std::isfinite(length) ? Vec3{v.x / length, v.y / length, v.z / length} : Vec3{};
}
inline Mat4 CropWindowClip(const Mat4& clip, float left, float bottom, float right, float top)
{
    if (right <= left || top <= bottom)
    {
        return clip;
    }
    auto crop = Mat4::Identity();
    crop.m[0][0] = 2 / (right - left);
    crop.m[0][3] = -(right + left) / (right - left);
    crop.m[1][1] = 2 / (top - bottom);
    crop.m[1][3] = -(top + bottom) / (top - bottom);
    return crop * clip;
}
inline float WindowUVHalf(std::uint16_t bits)
{
    const unsigned exponent = (bits >> 10) & 31, fraction = bits & 1023;
    if (exponent == 31)
    {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const float value =
        std::ldexp(float(exponent ? 1024 + fraction : fraction), exponent ? int(exponent) - 25 : -24);
    return bits & 32768 ? -value : value;
}
template <class Contains>
std::vector<std::uint8_t> WindowGlassTriangles(std::span<const UVPoint> uv,
                                               std::span<const std::uint16_t> indices, Contains contains)
{
    std::vector<std::uint8_t> glass(indices.size() / 3);
    for (size_t t = 0; t < glass.size(); ++t)
    {
        const unsigned a = indices[t * 3], b = indices[t * 3 + 1], c = indices[t * 3 + 2];
        if (std::max({a, b, c}) >= uv.size())
        {
            continue;
        }
        unsigned covered = 0, samples = 0;
        // Sample the triangle interior, not its corners: frame UVs often share
        // glass boundaries, and an arch can have its centroid on the leading.
        for (unsigned y = 0; y < 7; ++y)
        {
            for (unsigned x = 0; x < 7 - y; ++x)
            {
                const float u = (x + 1.f / 3) / 7, v = (y + 1.f / 3) / 7;
                const float s = uv[a].x * (1 - u - v) + uv[b].x * u + uv[c].x * v;
                const float t = uv[a].y * (1 - u - v) + uv[b].y * u + uv[c].y * v;
                covered += std::isfinite(s) && std::isfinite(t) && contains(s, t);
                ++samples;
            }
        }
        glass[t] = covered * 10 >= samples;
    }
    return glass;
}
// A window material can contain several disconnected openings or span several
// walls. Weld UV seams, then join only edge-connected, coplanar triangles.
inline std::vector<WindowSurface> SplitWindowSurfaces(std::span<const Vec3> vertices,
                                                      std::span<const std::uint16_t> indices,
                                                      std::span<const IndexRange> ranges,
                                                      std::span<const std::uint8_t> glass = {})
{
    struct Triangle
    {
        unsigned first, parent;
        Vec3 normal;
    };
    std::vector<Triangle> triangles;
    std::vector<unsigned> welded;
    std::map<std::array<std::int64_t, 3>, unsigned> positions;
    for (const auto p : vertices)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) > 1e8f)
        {
            return {};
        }
        const std::array<std::int64_t, 3> key{std::llround(p.x * 8), std::llround(p.y * 8),
                                              std::llround(p.z * 8)};
        auto [it, inserted] = positions.emplace(key, static_cast<unsigned>(positions.size()));
        welded.push_back(it->second);
    }
    std::map<std::pair<unsigned, unsigned>, std::vector<unsigned>> edges;
    const auto root = [&](unsigned i)
    {
        while (triangles[i].parent != i)
        {
            i = triangles[i].parent;
        }
        return i;
    };
    for (const auto range : ranges)
    {
        if (range.first > indices.size() || range.count > indices.size() - range.first || range.count % 3)
        {
            return {};
        }
        for (unsigned first = range.first; first < range.first + range.count; first += 3)
        {
            if (!glass.empty() && (first / 3 >= glass.size() || !glass[first / 3]))
            {
                continue;
            }
            unsigned v[3]{indices[first], indices[first + 1], indices[first + 2]};
            if (std::max({v[0], v[1], v[2]}) >= vertices.size())
            {
                return {};
            }
            const auto normal =
                WindowUnit(WindowCross(vertices[v[1]] - vertices[v[0]], vertices[v[2]] - vertices[v[0]]));
            // Upright facade windows only. Horizontal trim/roof surfaces must
            // not become extra windows or connect openings around a corner.
            if (WindowDot(normal, normal) < .9f || std::abs(normal.z) > .02f)
            {
                continue;
            }
            const auto id = static_cast<unsigned>(triangles.size());
            triangles.push_back({first, id, normal});
            for (unsigned e = 0; e < 3; ++e)
            {
                const auto edge = std::minmax(welded[v[e]], welded[v[(e + 1) % 3]]);
                auto& neighbors = edges[{edge.first, edge.second}];
                for (const auto other : neighbors)
                {
                    if (std::abs(WindowDot(normal, triangles[other].normal)) > .999f)
                    {
                        triangles[root(id)].parent = root(other);
                    }
                }
                neighbors.push_back(id);
            }
        }
    }
    std::map<unsigned, std::vector<unsigned>> groups;
    for (unsigned i = 0; i < triangles.size(); ++i)
    {
        groups[root(i)].push_back(i);
    }
    std::vector<WindowSurface> result;
    for (const auto& [_, group] : groups)
    {
        WindowSurface surface;
        surface.normal =
            WindowUnit({triangles[group.front()].normal.x, triangles[group.front()].normal.y, 0});
        const Vec3 right{-surface.normal.y, surface.normal.x, 0};
        float low = std::numeric_limits<float>::infinity(), high = -low, bottom = low, top = -low;
        double planeSum = 0;
        for (const auto t : group)
        {
            const auto first = triangles[t].first;
            if (!surface.ranges.empty() && surface.ranges.back().first + surface.ranges.back().count == first)
            {
                surface.ranges.back().count += 3;
            }
            else
            {
                surface.ranges.push_back({first, 3});
            }
            for (unsigned v = 0; v < 3; ++v)
            {
                const auto p = vertices[indices[first + v]];
                const float horizontal = WindowDot(p, right);
                low = std::min(low, horizontal);
                high = std::max(high, horizontal);
                bottom = std::min(bottom, p.z);
                top = std::max(top, p.z);
                planeSum += WindowDot(p, surface.normal);
            }
        }
        surface.width = high - low;
        surface.height = top - bottom;
        if (surface.width < 8 || surface.height < 8)
        {
            continue;
        }
        const float middle = (low + high) * .5f;
        const float plane = static_cast<float>(planeSum / (3 * group.size()));
        surface.center = {right.x * middle + surface.normal.x * plane,
                          right.y * middle + surface.normal.y * plane, (bottom + top) * .5f};
        surface.radius = .5f * std::hypot(surface.width, surface.height);
        for (const auto t : group)
        {
            for (unsigned v = 0; v < 3; ++v)
            {
                surface.radius =
                    std::max(surface.radius,
                             std::sqrt(Distance2(surface.center, vertices[indices[triangles[t].first + v]])));
            }
        }
        result.push_back(std::move(surface));
        if (result.size() == 256)
        {
            break;
        }
    }
    return result;
}
// Door alignment estimates the correspondence; each actual pair supplies its
// own center and facade direction. Keep Z upright and preserve uniform scale.
inline Mat4 WindowPortal(const WindowSurface& inside, const WindowSurface& outside, const Mat4& doorPortal,
                         float scale)
{
    const auto expected = WindowUnit(TransformDirection(doorPortal, outside.normal));
    auto normal = inside.normal;
    if (WindowDot(expected, normal) < 0)
    {
        normal = {-normal.x, -normal.y, 0};
    }
    const float angle = std::atan2(normal.y, normal.x) - std::atan2(outside.normal.y, outside.normal.x);
    Mat4 portal = Mat4::Identity();
    portal.m[0][0] = portal.m[1][1] = std::cos(angle) * scale;
    portal.m[0][1] = -std::sin(angle) * scale;
    portal.m[1][0] = std::sin(angle) * scale;
    portal.m[2][2] = scale;
    const auto offset = inside.center - Transform(portal, outside.center);
    portal.m[0][3] = offset.x;
    portal.m[1][3] = offset.y;
    portal.m[2][3] = offset.z;
    return portal;
}
// Minimum-cost, one-to-one assignment with a private unmatched slot for each
// interior. A greedy nearest match can steal the only viable neighbor's window.
inline std::vector<int> MatchWindows(std::span<const WindowSurface> inside,
                                     std::span<const WindowSurface> outside, const Mat4& doorPortal)
{
    const size_t rows = inside.size(), columns = outside.size() + rows;
    std::vector<int> result(rows, -1);
    if (!rows || rows > 256 || outside.size() > 256)
    {
        return result;
    }
    const auto computeCost = [&](size_t i, size_t j)
    {
        if (j >= outside.size())
        {
            return 16.f;
        }
        const auto& a = inside[i];
        const auto& b = outside[j];
        const auto normal = WindowUnit(TransformDirection(doorPortal, b.normal));
        const float facing = std::abs(WindowDot(a.normal, normal));
        const float scale = std::sqrt(
            WindowDot(TransformDirection(doorPortal, {1, 0, 0}), TransformDirection(doorPortal, {1, 0, 0})));
        if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0 || !std::isfinite(scale))
        {
            return 1e6f;
        }
        const float ratio = a.width / std::max(1.f, b.width * scale);
        const float aspect = (a.width / a.height) / (b.width / b.height);
        if (facing < .866f || ratio < .25f || ratio > 4 || aspect < .333f || aspect > 3)
        {
            return 1e6f;
        }
        const auto delta = a.center - Transform(doorPortal, b.center);
        const float reach = std::max(256.f, (a.width + b.width * scale) * 2);
        const float vertical = std::max(128.f, (a.height + b.height * scale));
        const float score = (delta.x * delta.x + delta.y * delta.y) / (reach * reach) +
                            4 * delta.z * delta.z / (vertical * vertical) + 4 * (1 - facing) +
                            std::abs(std::log(ratio)) + std::abs(std::log(aspect));
        return std::isfinite(score) ? score : 1e6f;
    };
    std::vector<float> costs(rows * columns);
    for (size_t i = 0; i < rows; ++i)
    {
        for (size_t j = 0; j < columns; ++j)
        {
            costs[i * columns + j] = computeCost(i, j);
        }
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
    for (size_t j = 1; j <= outside.size(); ++j)
    {
        if (p[j] && cost(p[j] - 1, j - 1) < 16)
        {
            result[p[j] - 1] = static_cast<int>(j - 1);
        }
    }
    return result;
}
} // namespace ws
